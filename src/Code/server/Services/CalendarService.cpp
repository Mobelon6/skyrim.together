#include <Services/CalendarService.h>

#include <GameServer.h>
#include <World.h>

#include <Events/PlayerJoinEvent.h>
#include <Events/UpdateEvent.h>

#include <Messages/ServerTimeSettings.h>
#include <Messages/RequestRestTime.h>
#include <RestClock.h>

#include "Game/Player.h"

CalendarService::CalendarService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_updateConnection = aDispatcher.sink<UpdateEvent>().connect<&CalendarService::OnUpdate>(this);
    m_joinConnection = aDispatcher.sink<PlayerJoinEvent>().connect<&CalendarService::OnPlayerJoin>(this);
    m_restConnection=aDispatcher.sink<PacketEvent<RequestRestTime>>().connect<&CalendarService::OnRest>(this);
}

void CalendarService::OnRest(const PacketEvent<RequestRestTime>& event) noexcept
{
    auto* player=event.pPlayer;
    auto* party=player?m_world.GetPartyService().GetPlayerParty(player):nullptr;
    if(!party||party->Members.size()!=2||!player->GetCharacter())return;
    const auto& request=event.Packet;
    const auto days=DateTime::GetNumberOfDaysByMonthIndex;
    // Keep the existing server clock, not a second rest clock. Concurrent
    // reports from the same clock revision converge to the latest arrival,
    // never add both durations. A stale report cannot rewind time.
    if(request.Revision==m_revision&&RestClock::Accept(request.Start,request.Arrival,m_dateTime.m_timeModel,days))
    {
        const auto scale=m_dateTime.m_timeModel.TimeScale;
        m_dateTime.m_timeModel=request.Arrival;
        m_dateTime.m_timeModel.TimeScale=scale;
        SendTimeResync(true);
    }
    else
    {
        ServerTimeSettings reply;
        reply.timeModel=m_dateTime.m_timeModel;reply.Revision=m_revision;
        // An already accepted overlapping rest also returns actual time.
        reply.RestAdvance=request.Revision==m_revision;
        player->Send(reply);
    }
}

void CalendarService::OnUpdate(const UpdateEvent&) noexcept
{
    if (!m_lastTick)
        m_lastTick = GameServer::Get()->GetTick();

    auto now = GameServer::Get()->GetTick();

    // client got ahead, we wait
    if (now < m_lastTick)
        return;

    auto delta = now - m_lastTick;
    m_lastTick = now;
    m_dateTime.Update(delta);
}

void CalendarService::OnPlayerJoin(const PlayerJoinEvent& acEvent) noexcept
{
    ServerTimeSettings timeMsg;
    // the player with the furthest date is used
    const auto& incoming=acEvent.PlayerTime.m_timeModel;
    // GetTimeInDays loops over Month. Validate the received model first
    // and never poison the server clock with an incomplete native date.
    const bool playerHasFurthestTime=RestClock::Valid(incoming,DateTime::GetNumberOfDaysByMonthIndex)&&
        RestClock::HoursBetween(m_dateTime.m_timeModel,incoming,DateTime::GetNumberOfDaysByMonthIndex)>0.0;

    if (playerHasFurthestTime)
    {
        ++m_revision;
        // Note that this doesn't set timescale because the server config should set that.
        if (!m_timeSetFromFirstPlayer)
        {
            m_dateTime.m_timeModel.Time = acEvent.PlayerTime.m_timeModel.Time;
            m_timeSetFromFirstPlayer = true;
        }
        m_dateTime.m_timeModel.Day = acEvent.PlayerTime.m_timeModel.Day;
        m_dateTime.m_timeModel.Month = acEvent.PlayerTime.m_timeModel.Month;
        m_dateTime.m_timeModel.Year = acEvent.PlayerTime.m_timeModel.Year;
    }
    timeMsg.timeModel.TimeScale = m_dateTime.m_timeModel.TimeScale;
    timeMsg.timeModel.Time = m_dateTime.m_timeModel.Time;
    timeMsg.timeModel.Day = m_dateTime.m_timeModel.Day;
    timeMsg.timeModel.Month = m_dateTime.m_timeModel.Month;
    timeMsg.timeModel.Year = m_dateTime.m_timeModel.Year;

    timeMsg.Revision=m_revision;
    if (playerHasFurthestTime)
        GameServer::Get()->SendToPlayers(timeMsg);
    else
        acEvent.pPlayer->Send(timeMsg);
}

bool CalendarService::SetTime(int aHours, int aMinutes, float aScale) noexcept
{
    // Skyrim stores a fractional hour. Reject invalid input before mutating
    // either time or scale, and do not send a 24:00 model to the clients.
    if (!(aScale >= 0.f && aScale <= 1000.f) ||
        !RestClock::SetTimeOfDay(m_dateTime.m_timeModel.Time,aHours,aMinutes))
        return false;
    m_dateTime.m_timeModel.TimeScale = aScale;
    ++m_revision;
    SendTimeResync();

    GameServer::Get()->GetWorld().GetScriptService().HandleSetTime(aHours, aMinutes, aScale);
    return true;
}

bool CalendarService::SetDate(int aDay, int aMonth, float aYear) noexcept
{
    if (!(aYear >= 0 && aYear <= 999) ||
        !RestClock::ValidDate(static_cast<uint32_t>(aDay),static_cast<uint32_t>(aMonth),
            DateTime::GetNumberOfDaysByMonthIndex))
        return false;
    m_dateTime.m_timeModel.Day = aDay;
    m_dateTime.m_timeModel.Month = aMonth;
    m_dateTime.m_timeModel.Year = aYear;
    ++m_revision;
    SendTimeResync();
    return true;
}

void CalendarService::SendTimeResync(bool rest) noexcept
{
    ServerTimeSettings timeMsg;
    timeMsg.Revision=m_revision;timeMsg.RestAdvance=rest;
    timeMsg.timeModel.TimeScale = m_dateTime.m_timeModel.TimeScale;
    timeMsg.timeModel.Time = m_dateTime.m_timeModel.Time;
    timeMsg.timeModel.Day = m_dateTime.m_timeModel.Day;
    timeMsg.timeModel.Month = m_dateTime.m_timeModel.Month;
    timeMsg.timeModel.Year = m_dateTime.m_timeModel.Year;
    GameServer::Get()->SendToLoaded(timeMsg);
}

CalendarService::TTime CalendarService::GetTime() const noexcept
{
    const auto minutes=RestClock::MinuteOfDay(m_dateTime.m_timeModel.Time);
    return {minutes/60,minutes%60};
}

CalendarService::TTime CalendarService::GetRealTime() noexcept
{
    const auto t = std::time(nullptr);
    int h = (t / 3600) % 24;
    int m = (t / 60) % 60;
    return {h, m};
}

CalendarService::TDate CalendarService::GetDate() const noexcept
{
    return {m_dateTime.m_timeModel.Day, m_dateTime.m_timeModel.Month, m_dateTime.m_timeModel.Year};
}

bool CalendarService::SetTimeScale(float aScale) noexcept
{
    if (aScale >= 0.f && aScale <= 1000.f)
    {
        m_dateTime.m_timeModel.TimeScale = aScale;
        ++m_revision;

        ServerTimeSettings timeMsg;
        timeMsg.Revision=m_revision;
        timeMsg.timeModel.TimeScale = m_dateTime.m_timeModel.TimeScale;
        timeMsg.timeModel.Time = m_dateTime.m_timeModel.Time;
        timeMsg.timeModel.Day = m_dateTime.m_timeModel.Day;
        timeMsg.timeModel.Month = m_dateTime.m_timeModel.Month;
        timeMsg.timeModel.Year = m_dateTime.m_timeModel.Year;
        GameServer::Get()->SendToPlayers(timeMsg);
        return true;
    }

    return false;
}

void CalendarService::SendCurrentTime(Player& player) const noexcept
{
    ServerTimeSettings message;
    message.timeModel=m_dateTime.m_timeModel;message.Revision=m_revision;
    player.Send(message);
}
