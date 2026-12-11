#include <Services/CalendarService.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <Services/TransportService.h>
#include <Services/PartyService.h>
#include <Events/DisconnectedEvent.h>
#include <Events/UpdateEvent.h>
#include <Messages/ServerTimeSettings.h>
#include <Messages/RequestRestTime.h>
#include <World.h>
#include <TimeManager.h>
#include <Interface/UI.h>
#include <Interface/IMenu.h>
#include <VersionDb.h>
#include <RestClock.h>
#include <cmath>
#include <cstring>

namespace
{
using Processor=FxDelegateHandler::CallbackProcessor;
using Callback=FxDelegateHandler::CallbackFn;
using AcceptFn=void(IMenu*,Processor*);
AcceptFn* previousRestAccept{};
Callback* previousRestConfirm{};
void** guardedRestTable{};

void ConfirmRest(const FxDelegateArgs* args)
{
    if(!previousRestConfirm)return;
    if(World::Exists())World::Get().ctx().at<CalendarService>().ConfirmRest();
    previousRestConfirm(args);
}
class RestCallbackProcessor final:public Processor
{
public:
    explicit RestCallbackProcessor(Processor& inner):inner(inner){}
    void Process(const void* method,Callback* fn) override
    {
        // Same GString layout/Accept interposition as native ContainerMenu.
        uintptr_t desc{};
        if(method)std::memcpy(&desc,method,sizeof(desc));
        const auto* name=(desc&~uintptr_t(3))?
            reinterpret_cast<const char*>((desc&~uintptr_t(3))+0xC):nullptr;
        if(name&&std::strcmp(name,"OK")==0&&fn&&fn!=&ConfirmRest)
        {
            previousRestConfirm=fn;inner.Process(method,&ConfirmRest);return;
        }
        inner.Process(method,fn);
    }
private:
    Processor& inner;
};
void RestAccept(IMenu* menu,Processor* processor)
{
    if(!processor){previousRestAccept(menu,processor);return;}
    RestCallbackProcessor wrapper(*processor);previousRestAccept(menu,&wrapper);
}
bool GuardRestMenu()
{
    auto& db=VersionDb::Get();
    if(db.GetLoadedVersionString()!="1.6.1170.0")return false;
    // CommonLibSSE-NG VTABLE_SleepWaitMenu[0] AE 215936; Accept slot 1.
    // SkyrimSoulsRE SleepWaitMenuEx confirms that "OK" starts native rest.
    auto** table=reinterpret_cast<void**>(db.FindAddressById(215936));
    if(!table)return false;
    if(guardedRestTable)return table==guardedRestTable&&table[1]==reinterpret_cast<void*>(&RestAccept);
    MEMORY_BASIC_INFORMATION info{};
    if(!table[1]||!VirtualQuery(table[1],&info,sizeof(info))||info.State!=MEM_COMMIT||
        (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
    const auto prot=info.Protect&0xff;
    if(prot!=PAGE_EXECUTE&&prot!=PAGE_EXECUTE_READ&&prot!=PAGE_EXECUTE_READWRITE&&prot!=PAGE_EXECUTE_WRITECOPY)return false;
    DWORD prior{};
    if(!VirtualProtect(table+1,sizeof(void*),PAGE_READWRITE,&prior))return false;
    previousRestAccept=reinterpret_cast<AcceptFn*>(table[1]);
    InterlockedExchangePointer(table+1,reinterpret_cast<void*>(&RestAccept));
    guardedRestTable=table;
    DWORD unused{};VirtualProtect(table+1,sizeof(void*),prior,&unused);
    return true;
}

bool ReadyClock(const TimeData* t)
{return t&&t->GameDay&&t->GameMonth&&t->GameYear&&t->GameHour&&t->GameDaysPassed&&t->TimeScale;}
bool RestMenu()
{auto* ui=UI::Get();return ui&&ui->GetMenuOpen(BSFixedString("Sleep/Wait Menu"));}

std::optional<uint32_t> RestPeer(World& world,TransportService& transport) noexcept
{
    const auto& party=world.GetPartyService();
    const auto& members=party.GetPartyMembers();
    if(!party.IsInParty()||members.size()!=2)return {};
    const auto self=transport.GetLocalPlayerId();
    if(members[0]==self&&members[1]!=self)return members[1];
    if(members[1]==self&&members[0]!=self)return members[0];
    return {};
}

// The native globals are floats, whereas TimeModel's date is unsigned.
// Validate before converting (main menu/load can expose incomplete data).
bool ReadClockModel(const TimeData* t,TimeModel& model) noexcept
{
    if(!ReadyClock(t))return false;
    const auto day=t->GameDay->f,month=t->GameMonth->f,year=t->GameYear->f;
    if(!(day>=1.f&&day<=31.f&&month>=0.f&&month<12.f&&year>=0.f&&year<=9999.f)||
        std::floor(day)!=day||std::floor(month)!=month||std::floor(year)!=year)return false;
    TimeModel next{};
    next.Day=static_cast<uint32_t>(day);
    next.Month=static_cast<uint32_t>(month);
    next.Year=static_cast<uint32_t>(year);
    next.Time=t->GameHour->f;
    next.TimeScale=t->TimeScale->f;
    if(!RestClock::Valid(next,DateTime::GetNumberOfDaysByMonthIndex)||
        !std::isfinite(next.TimeScale)||next.TimeScale<0.f)return false;
    model=next;
    return true;
}
}
constexpr float kTransitionSpeed=5.f;
bool CalendarService::s_gameClockLocked=false;
bool CalendarService::s_resting=false;

bool CalendarService::ReadPlayerClock(TimeModel& model) noexcept
{
    return ReadClockModel(TimeData::Get(),model);
}

bool CalendarService::AllowGameTick() noexcept
{return !s_gameClockLocked||s_resting;}

CalendarService::CalendarService(World& aWorld,entt::dispatcher& aDispatcher,TransportService& aTransport)
    :m_world(aWorld),m_transport(aTransport)
{
    m_timeUpdateConnection=aDispatcher.sink<ServerTimeSettings>().connect<&CalendarService::OnTimeUpdate>(this);
    m_updateConnection=aDispatcher.sink<UpdateEvent>().connect<&CalendarService::HandleUpdate>(this);
    m_disconnectedConnection=aDispatcher.sink<DisconnectedEvent>().connect<&CalendarService::OnDisconnected>(this);
    GuardRestMenu();
}

void CalendarService::ResetClock() noexcept
{
    m_dayRemainder=0;
    s_gameClockLocked=s_resting=false;
    m_deferred.reset();m_restPeer.reset();m_revision=m_restRevision=0;
    m_fadeTimer=0.f;m_lastTick=m_lastLogTick=0;
}
void CalendarService::OnDisconnected(const DisconnectedEvent&) noexcept
{ResetClock();}

void CalendarService::ConfirmRest() noexcept
{
    if(!s_gameClockLocked||s_resting||!m_world.IsGameThread()||
        m_world.IsLoadingSave()||m_world.IsWorldResetPending()||!m_transport.IsOnline()||!RestMenu())return;
    // The local native clock must run during rest even without a duo.
    // Membership determines whether the result can be shared, not whether
    // the original sleep/wait simulation may advance.
    auto* t=TimeData::Get();
    if(!ReadyClock(t))return;
    m_restStart=m_onlineTime.m_timeModel;m_restStartDays=t->GameDaysPassed->f;
    m_restRevision=m_revision;m_restPeer=RestPeer(m_world,m_transport);s_resting=true;
}

void CalendarService::FinishRest() noexcept
{
    s_resting=false;
    const auto peer=m_restPeer;m_restPeer.reset();
    auto* t=TimeData::Get();
    if(!ReadyClock(t)||m_world.IsLoadingSave()||m_world.IsWorldResetPending()||!m_transport.IsOnline())
    {m_deferred.reset();return;}
    const float hours=(t->GameDaysPassed->f-m_restStartDays)*24.f;
    const auto deferred=m_deferred;m_deferred.reset();
    const bool valid=RestClock::ActualDuration(hours);
    if(valid)
    {
        DateTime arrival(m_restStart);
        arrival.m_timeModel.Time+=hours;arrival.Update(0);
        // The original engine has already advanced personal elapsed time
        // and run any sleep effects. Do not add these hours a second time.
        m_onlineTime=arrival;
        m_localTime.m_timeModel.Time+=hours;m_localTime.Update(0);
        m_lastTick=m_world.GetTick();m_fadeTimer=kTransitionSpeed;
        if(peer&&RestPeer(m_world,m_transport)==peer&&(!deferred||deferred->Revision==m_restRevision))
        {
            RequestRestTime request;request.Start=m_restStart;request.Arrival=arrival.m_timeModel;
            request.Revision=m_restRevision;
            if(!m_transport.Send(request))spdlog::warn("STM: native rest result could not be sent");
        }
    }
    if(deferred)
    {
        // The native rest cannot be interrupted by a peer's clock message.
        // On overlapping rests keep the later actual arrival; an explicit
        // server clock revision, however, supersedes the older observation.
        if(!valid||deferred->Revision!=m_restRevision||
            RestClock::HoursBetween(m_onlineTime.m_timeModel,deferred->timeModel,DateTime::GetNumberOfDaysByMonthIndex)>0.0)
            OnTimeUpdate(*deferred);
    }
}

void CalendarService::OnTimeUpdate(const ServerTimeSettings& msg) noexcept
{
    if(m_world.IsLoadingSave()||m_world.IsWorldResetPending()||!RestClock::Valid(msg.timeModel,DateTime::GetNumberOfDaysByMonthIndex)||
        !std::isfinite(msg.timeModel.TimeScale)||msg.timeModel.TimeScale<0.f)return;
    if(s_resting){m_deferred=msg;return;}
    auto* t=TimeData::Get();
    const bool wasLocked=s_gameClockLocked;
    // Keep the latest valid server snapshot if native globals are not
    // available yet. The ordinary update consumes it when ready.
    TimeModel initial{};
    if(!ReadyClock(t)||(!wasLocked&&!ReadClockModel(t,initial)))
    {m_deferred=msg;return;}
    m_deferred.reset();
    const double hours=wasLocked&&msg.RestAdvance&&msg.Revision==m_revision?
        RestClock::HoursBetween(m_onlineTime.m_timeModel,msg.timeModel,DateTime::GetNumberOfDaysByMonthIndex):0.0;
    if(!wasLocked)
    {
        m_offlineTime=DateTime(initial);
        s_gameClockLocked=true;
        m_localTime=m_offlineTime;
    }
    if(hours>0.0&&hours<=25.0)
    {
        t->GameDaysPassed->f+=static_cast<float>(hours/24.0);
        m_localTime.m_timeModel.Time+=static_cast<float>(hours);m_localTime.Update(0);
    }
    m_onlineTime=DateTime(msg.timeModel);m_revision=msg.Revision;
    if(m_world.GetServerSettings().SyncPlayerCalendar)
        m_localTime=m_onlineTime;
    else
    {
        // Date stays local. Only actual elapsed rest advances the local date;
        // an absolute server date or a clock correction must not replace it.
        m_localTime.m_timeModel.TimeScale=msg.timeModel.TimeScale;
        m_localTime.m_timeModel.Time=msg.timeModel.Time;
    }
    m_lastTick=m_world.GetTick();
    if(msg.RestAdvance||wasLocked)m_fadeTimer=kTransitionSpeed;
    if(msg.RestAdvance||!wasLocked)RuntimeDiagnostics::RecordLazy("calendar_model_updated",[&]{return fmt::format(
        "revision={} rest={} elapsed_hours={} sync_date={} server_hour={} local_hour={} scale={}",msg.Revision,
        msg.RestAdvance,hours,m_world.GetServerSettings().SyncPlayerCalendar,msg.timeModel.Time,
        m_localTime.m_timeModel.Time,msg.timeModel.TimeScale);});
}

float CalendarService::TimeInterpolate(const TimeModel& from,TimeModel& to) const
{
    const auto t=to.Time-from.Time;
    if(t<0.f)
        return TiltedPhoques::Mod(TiltedPhoques::Lerp(0.f,t+24.f,m_fadeTimer/kTransitionSpeed)+from.Time,24.f);
    return TiltedPhoques::Lerp(from.Time,to.Time,m_fadeTimer/kTransitionSpeed);
}
void CalendarService::HandleUpdate(const UpdateEvent& event) noexcept
{
    if(m_world.IsLoadingSave()||m_world.IsWorldResetPending()){ResetClock();return;}
    if(!s_resting&&m_deferred)
    {
        const auto pending=*m_deferred;
        OnTimeUpdate(pending);
        if(m_deferred)return; // still awaiting native readiness
    }
    if(!s_gameClockLocked)return;
    auto* t=TimeData::Get();
    if(!ReadyClock(t)){m_lastTick=0;return;}
    const bool menu=RestMenu();
    if(menu&&!s_resting&&(!guardedRestTable||!previousRestConfirm))
        ConfirmRest(); // supported donor fallback; never deny native rest
    if(s_resting)
    {
        if(menu)return; // the original engine owns the time step until close
        FinishRest();
        if(!s_gameClockLocked)return;
    }
    const auto now=m_world.GetTick();
    if(!m_lastTick||now<m_lastTick)m_lastTick=now;
    const auto delta=now-m_lastTick;m_lastTick=now;
    m_onlineTime.Update(delta);
    const bool shared=m_world.GetServerSettings().SyncPlayerCalendar;
    if(shared)m_localTime=m_onlineTime;
    else m_localTime.Update(delta);
    t->TimeScale->f=m_onlineTime.m_timeModel.TimeScale;
    t->GameDay->f=m_localTime.m_timeModel.Day;
    t->GameMonth->f=m_localTime.m_timeModel.Month;
    t->GameYear->f=m_localTime.m_timeModel.Year;
    // Carry sub-ULP increments while preserving external changes and native rest.
    auto& days=t->GameDaysPassed->f;
    if(std::isfinite(days))
    {
        const double next=static_cast<double>(days)+m_dayRemainder+m_onlineTime.GetDeltaTime(delta)/24.0;
        days=static_cast<float>(next);
        m_dayRemainder=next-days;
    }
    if(m_fadeTimer<kTransitionSpeed)
    {
        t->GameHour->f=TimeInterpolate(m_offlineTime.m_timeModel,m_onlineTime.m_timeModel);
        m_fadeTimer+=static_cast<float>(event.Delta);
    }
    else t->GameHour->f=m_onlineTime.m_timeModel.Time;
}
