#include <Services/CalendarService.h>

#include <Events/DisconnectedEvent.h>
#include <Events/UpdateEvent.h>
#include <Messages/ServerTimeSettings.h>
#include <World.h>

#include <Forms/TESObjectCELL.h>
#include <PlayerCharacter.h>
#include <TimeManager.h>
#include <Interface/UI.h>
#include <Messages/RequestRestTime.h>
#include <Services/TransportService.h>
#include <cmath>
#include <Services/InnRentalClient.h>
#include <Services/ScriptedTravelClient.h>
#include <Forms/TESForm.h>
#include <Interface/IMenu.h>
#include <VersionDb.h>
#include <Utils.h>
#include <RestAdmission.h>
#include <RestSleepPolicy.h>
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
    if(World::Exists()&&!World::Get().ctx().at<CalendarService>().TryConfirmRest())return;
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
void HideRestMenu()
{
    auto& db=VersionDb::Get();
    if(db.GetLoadedVersionString()!="1.6.1170.0")return;
    auto** singleton=reinterpret_cast<void**>(db.FindAddressById(400445));
    using AddMessage=void(void*,const BSFixedString&,uint32_t,void*);
    auto* add=reinterpret_cast<AddMessage*>(db.FindAddressById(13631));
    if(singleton&&*singleton&&add)add(*singleton,BSFixedString("Sleep/Wait Menu"),3,nullptr);
}
}

constexpr float kTransitionSpeed = 5.f;

bool CalendarService::s_gameClockLocked = false;
bool CalendarService::s_restMenuOpen = false;
bool CalendarService::s_restConfirmed = false;

bool CalendarService::AllowGameTick() noexcept
{
    return !s_gameClockLocked || (s_restMenuOpen&&s_restConfirmed);
}

CalendarService::CalendarService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport)
    : m_world(aWorld), m_transport(aTransport)
{
    m_timeUpdateConnection = aDispatcher.sink<ServerTimeSettings>().connect<&CalendarService::OnTimeUpdate>(this);
    m_updateConnection = aDispatcher.sink<UpdateEvent>().connect<&CalendarService::HandleUpdate>(this);
    m_disconnectedConnection = aDispatcher.sink<DisconnectedEvent>().connect<&CalendarService::OnDisconnected>(this);
    GuardRestMenu();
    if(auto* events=EventDispatcherManager::Get())
    {
        events->activateEvent.RegisterSink(this);
        events->unknownDispatcher39.RegisterSink(this);
        events->sleepStopEvent.RegisterSink(this);
    }
}
CalendarService::~CalendarService()
{
    if(auto* events=EventDispatcherManager::Get())
    {
        events->activateEvent.UnRegisterSink(this);
        events->unknownDispatcher39.UnRegisterSink(this);
        events->sleepStopEvent.UnRegisterSink(this);
    }
}
void CalendarService::ResetRestTracking() noexcept
{
    m_activatedBed=0;m_bedTick=0;m_sleepBed={0,0};m_nativeSleep=false;m_nativeSleepCompleted=false;
    m_restStartGeneration=m_generation;m_lastLocalSleepGeneration=UINT32_MAX;m_sleepGrant={};
    s_restConfirmed=false;m_restTicket=0;m_admissionSent=m_admissionUntil=m_admissionNext=0;m_restInvalidated=false;
}
void CalendarService::ReleaseRestAdmission() noexcept
{
    if(m_restTicket&&m_transport.IsOnline())
    {
        RequestRestTime release;release.Arrival=m_restStartTime;
        release.Generation=m_restStartGeneration;release.Ticket=m_restTicket;release.Admission=2;
        m_transport.Send(release);
    }
    m_restTicket=0;m_admissionSent=m_admissionUntil=m_admissionNext=0;
}
void CalendarService::RenewRestAdmission() noexcept
{
    if(!m_restTicket||m_restInvalidated||m_restStartGeneration!=m_generation||!m_transport.IsOnline())return;
    const auto now=RestAdmission::Now();
    if(now<m_admissionNext)return;
    RequestRestTime request;request.Arrival=m_restStartTime;
    request.Generation=m_restStartGeneration;request.Ticket=m_restTicket;request.Admission=1;
    m_admissionNext=now+RestAdmission::RenewInterval;
    if(m_transport.Send(request))m_admissionSent=now;
}
bool CalendarService::TryConfirmRest() noexcept
{
    // Do not change offline/rest-menu behavior outside the connected party.
    if(!m_transport.IsOnline()||!m_world.GetPartyService().IsInParty())return true;
    if(m_world.IsLoadingSave()||!s_restMenuOpen||m_restInvalidated||
        !RestAdmission::CanConfirm(RestAdmission::Now(),m_restTicket,m_admissionUntil,
            m_restStartGeneration,m_generation,s_restConfirmed))
    {
        if(!s_restConfirmed)Utils::ShowHudMessage("Сейчас отдых недоступен. Повторите после завершения отдыха напарника.");
        return false;
    }
    auto* clock=TimeData::Get();
    if(!clock||!clock->GameDaysPassed)return false;
    // The menu might have been open for a while; start from the current
    // authoritative time and elapsed-day counter, not from opening the menu.
    m_restStartTime=m_onlineTime.m_timeModel;m_restStartDays=clock->GameDaysPassed->f;
    s_restConfirmed=true;
    return true;
}

BSTEventResult CalendarService::OnEvent(const TESActivateEvent* event,const EventDispatcher<TESActivateEvent>*)
{
    if(event&&event->actor==PlayerCharacter::Get()&&!m_world.IsLoadingSave())
    {
        m_activatedBed=InnRentalClient::CanSleepAt(event->object)?event->object->formID:0;
        m_bedTick=m_world.GetTick();
    }
    return BSTEventResult::kOk;
}
BSTEventResult CalendarService::OnEvent(const TESSleepStartEvent*,const EventDispatcher<TESSleepStartEvent>*)
{
    if(!s_restMenuOpen||m_world.IsLoadingSave()||!m_world.GetPartyService().IsInParty())return BSTEventResult::kOk;
    m_nativeSleep=true;m_nativeSleepCompleted=false;m_lastLocalSleepGeneration=m_restStartGeneration;
    m_sleepGrant={};
    const auto now=m_world.GetTick();
    if(!m_activatedBed||now<m_bedTick||now-m_bedTick>600000)return BSTEventResult::kOk;
    auto* bed=Cast<TESObjectREFR>(TESForm::GetById(m_activatedBed));
    if(!InnRentalClient::CanSleepAt(bed)||!m_world.GetModSystem().GetServerModId(m_activatedBed,m_sleepBed))return BSTEventResult::kOk;
    RequestRestTime start;
    start.Arrival=m_restStartTime;start.Generation=m_restStartGeneration;
    start.Bed=m_sleepBed;start.StartSleep=true;start.Ticket=m_restTicket;
    m_transport.Send(start);
    return BSTEventResult::kOk;
}
BSTEventResult CalendarService::OnEvent(const TESSleepStopEvent* event,const EventDispatcher<TESSleepStopEvent>*)
{
    if(event&&m_nativeSleep&&!m_world.IsLoadingSave())m_nativeSleepCompleted=!event->interrupted;
    return BSTEventResult::kOk;
}

void CalendarService::OnTimeUpdate(const ServerTimeSettings& acMessage) noexcept
{
    if(m_world.IsLoadingSave())return;
    if(acMessage.SleepPhase==3)
    {
        if(m_restTicket&&acMessage.Ticket==m_restTicket&&acMessage.Source==m_transport.GetLocalPlayerId()&&
            acMessage.Generation==m_restStartGeneration&&m_generation==m_restStartGeneration&&!m_restInvalidated)
            m_admissionUntil=acMessage.AdmissionGranted?m_admissionSent+RestAdmission::ClientLifetime:0;
        return;
    }
    if(acMessage.SleepPhase==1)
    {
        if(acMessage.Generation!=m_generation||m_lastLocalSleepGeneration==m_generation||
            !RestSleepPolicy::Valid(acMessage.timeModel,DateTime::GetNumberOfDaysByMonthIndex))return;
        auto* bed=Cast<TESObjectREFR>(TESForm::GetById(m_world.GetModSystem().GetGameId(acMessage.Bed)));
        const auto* player=PlayerCharacter::Get();
        auto* cell=player?player->GetParentCellEx():nullptr;
        if(!cell||cell->worldspace||!InnRentalClient::CanSleepAt(bed))return;
        m_sleepGrant={acMessage.Generation,acMessage.Source,cell->formID,acMessage.Bed,true,false};
        m_sleepGrant.Start=acMessage.timeModel;
        return;
    }
    if(acMessage.SleepPhase==2)
    {
        // The targeted arrival must be processed before the general phase-0
        // broadcast so Survival can mark the native sleep flag before advancing time.
        if(!acMessage.RestCompleted||acMessage.Generation!=m_generation)return;
        if(m_sleepGrant.Eligible&&!m_sleepGrant.Ready&&m_sleepGrant.Generation==acMessage.Generation&&
            m_sleepGrant.Source==acMessage.Source&&m_sleepGrant.Bed==acMessage.Bed&&
            m_lastLocalSleepGeneration!=acMessage.Generation)
        {
            m_sleepGrant.Hours=RestSleepPolicy::Duration(m_sleepGrant.Start,acMessage.timeModel,
                DateTime::GetNumberOfDaysByMonthIndex);
            m_sleepGrant.Ready=m_sleepGrant.Hours!=0;
        }
        ServerTimeSettings arrival;
        arrival.timeModel=acMessage.timeModel;arrival.Generation=acMessage.Generation+1;
        arrival.RestCompleted=true;
        OnTimeUpdate(arrival);
        return;
    }
    if(acMessage.SleepPhase!=0)return;
    const auto previous=m_generation;
    m_generation=acMessage.Generation;
    if(m_generation!=previous&&s_restMenuOpen&&!s_restConfirmed)
    {
        // A peer completed rest while our chooser was still open. Close only
        // this chooser; do not treat its clock adjustment as a second sleep.
        m_restInvalidated=true;ReleaseRestAdmission();HideRestMenu();
    }
    PersonalSleepEffect effect;
    if (acMessage.RestCompleted&&m_generation!=previous)
    {
        // Advance elapsed days only by the part the local engine has not already applied.
        auto* clock = TimeData::Get();
        if (clock && clock->GameDaysPassed && clock->GameHour && clock->GameDay &&
            clock->GameMonth && clock->GameYear && !(s_restMenuOpen&&s_restConfirmed))
        {
            auto local = acMessage.timeModel;
            local.Day = static_cast<uint32_t>(clock->GameDay->f);
            local.Month = static_cast<uint32_t>(clock->GameMonth->f);
            local.Year = static_cast<uint32_t>(clock->GameYear->f);
            local.Time = clock->GameHour->f;
            if (local.Month < 12 && local.Day && local.Day <= 31)
            {
                const float days = DateTime(acMessage.timeModel).GetTimeInDays() - DateTime(local).GetTimeInDays();
                const auto grant=m_sleepGrant;
                if(grant.Ready&&grant.Generation==previous&&m_generation==grant.Generation+1&&
                    m_lastLocalSleepGeneration!=grant.Generation&&m_world.GetPartyService().IsInParty()&&
                    days>=-0.01f&&days<=1.01f)
                {
                    auto* player=PlayerCharacter::Get();
                    auto* cell=player?player->GetParentCellEx():nullptr;
                    auto* bed=Cast<TESObjectREFR>(TESForm::GetById(m_world.GetModSystem().GetGameId(grant.Bed)));
                    if(cell&&!cell->worldspace&&cell->formID==grant.Cell&&InnRentalClient::CanSleepAt(bed))
                    {
                        effect=PreparePersonalSleepBonus(grant.Hours);
                        if(effect.Kind==RestSleepPolicy::Mode::Unavailable)
                            spdlog::warn("STM: eligible shared sleep has no verified local bonus handler");
                    }
                }
                if (days > 0 && days <= 1.01f)
                    clock->GameDaysPassed->f += days;
            }
        }
        m_fadeTimer = kTransitionSpeed;
        m_lastTick = m_world.GetTick();
    }
    if(m_generation!=previous)m_sleepGrant={};
    // disable the game clock
    ToggleGameClock(false);
    m_onlineTime.m_timeModel.TimeScale = acMessage.timeModel.TimeScale;
    m_onlineTime.m_timeModel.Time = acMessage.timeModel.Time;

    if (m_world.GetServerSettings().SyncPlayerCalendar || m_world.GetPartyService().IsInParty())
    {
        m_onlineTime.m_timeModel.Day = acMessage.timeModel.Day;
        m_onlineTime.m_timeModel.Month = acMessage.timeModel.Month;
        m_onlineTime.m_timeModel.Year = acMessage.timeModel.Year;
    }
    else
    {
        m_onlineTime.m_timeModel.Day = m_offlineTime.m_timeModel.Day;
        m_onlineTime.m_timeModel.Month = m_offlineTime.m_timeModel.Month;
        m_onlineTime.m_timeModel.Year = m_offlineTime.m_timeModel.Year;
    }
    if(effect.Kind!=RestSleepPolicy::Mode::Unavailable&&!DispatchPersonalSleepBonus(effect))
        spdlog::warn("STM: local sleep-effect dispatch failed");
}

void CalendarService::OnDisconnected(const DisconnectedEvent&) noexcept
{
    // Never read old world globals while the engine is tearing them down.
    s_gameClockLocked = false;
    s_restMenuOpen = false;
    m_fadeTimer = 0.f;
    m_lastTick = 0;
    m_lastLogTick = 0;
    m_generation=0;ResetRestTracking();
}

float CalendarService::TimeInterpolate(const TimeModel& aFrom, TimeModel& aTo) const
{
    const auto t = aTo.Time - aFrom.Time;
    if (t < 0.f)
    {
        const auto v = t + 24.f;
        // interpolate on the time difference, not the time
        const auto x = TiltedPhoques::Lerp(0.f, v, m_fadeTimer / kTransitionSpeed) + aFrom.Time;

        return TiltedPhoques::Mod(x, 24.f);
    }

    return TiltedPhoques::Lerp(aFrom.Time, aTo.Time, m_fadeTimer / kTransitionSpeed);
}

void CalendarService::ToggleGameClock(bool aEnable)
{
    auto* pGameTime = TimeData::Get();
    if (!pGameTime || !pGameTime->GameDay || !pGameTime->GameMonth ||
        !pGameTime->GameYear || !pGameTime->GameHour || !pGameTime->TimeScale)
    {
        s_gameClockLocked = false;
        return;
    }
    m_offlineTime.m_timeModel.Day = pGameTime->GameDay->f;
    m_offlineTime.m_timeModel.Month = pGameTime->GameMonth->f;
    m_offlineTime.m_timeModel.Year = pGameTime->GameYear->f;
    m_offlineTime.m_timeModel.Time = pGameTime->GameHour->f;
    m_offlineTime.m_timeModel.TimeScale = pGameTime->TimeScale->f;

    s_gameClockLocked = !aEnable;
}

void CalendarService::HandleUpdate(const UpdateEvent& aEvent) noexcept
{
    if (m_world.IsLoadingSave())
    {
        s_restMenuOpen = false;
        m_lastTick = 0;
        ReleaseRestAdmission();ResetRestTracking();
        return;
    }
    if(!guardedRestTable)GuardRestMenu();
    if (s_gameClockLocked)
    {
        const auto updateDelta = static_cast<float>(aEvent.Delta);
        auto* pGameTime = TimeData::Get();
        if (!pGameTime || !pGameTime->GameDay || !pGameTime->GameMonth ||
            !pGameTime->GameYear || !pGameTime->GameHour || !pGameTime->GameDaysPassed ||
            !pGameTime->TimeScale)
        {
            m_lastTick=0;
            return;
        }

        auto* ui = UI::Get();
        const bool resting = ui && ui->GetMenuOpen("Sleep/Wait Menu") &&
            !m_world.IsLoadingSave() && m_world.GetPartyService().IsInParty();
        if (resting && !s_restMenuOpen)
        {
            m_restStartTime = m_onlineTime.m_timeModel;
            m_restStartDays = pGameTime->GameDaysPassed->f;
            m_restStartGeneration=m_generation;
            m_sleepBed={0,0};m_nativeSleep=false;m_nativeSleepCompleted=false;
            m_restInvalidated=false;
            // Do not defer a UI callback using a borrowed GFx argument pointer.
            // Reserve while the ordinary chooser is open; confirmation is
            // allowed once the authenticated response has arrived.
            s_restConfirmed=!(GuardRestMenu()&&previousRestConfirm);
            if(!s_restConfirmed)
            {
                if(!++m_nextRestTicket)++m_nextRestTicket;
                m_restTicket=m_nextRestTicket;
                m_admissionSent=m_admissionUntil=m_admissionNext=0;
            }
            else spdlog::warn("STM rest admission unavailable; keeping native menu path");
        }
        if (resting)
        {
            s_restMenuOpen = true;
            RenewRestAdmission();
            if(s_restConfirmed)return;
        }
        if (!resting&&s_restMenuOpen)
        {
            s_restMenuOpen = false;
            bool submitted=false;
            const float hours = (pGameTime->GameDaysPassed->f - m_restStartDays) * 24.f;
            if (s_restConfirmed&&!m_world.IsLoadingSave() && m_world.GetPartyService().IsInParty() &&
                std::isfinite(hours) && hours >= 0.5f && hours <= 24.5f)
            {
                DateTime arrival(m_restStartTime);
                arrival.m_timeModel.Time += std::round(hours);
                arrival.Update(0);
                RequestRestTime request;
                if(m_restStartGeneration==m_generation)m_onlineTime=arrival;
                m_lastTick = m_world.GetTick();
                m_fadeTimer = kTransitionSpeed;
                request.Arrival = arrival.m_timeModel;
                request.Generation=m_restStartGeneration;
                request.Bed=m_sleepBed;
                request.Slept=m_nativeSleep&&m_nativeSleepCompleted;
                request.Ticket=m_restTicket;
                submitted=m_transport.Send(request);
            }
            if(!submitted)ReleaseRestAdmission();
            else {m_restTicket=0;m_admissionSent=m_admissionUntil=m_admissionNext=0;}
            s_restConfirmed=false;m_restInvalidated=false;
            m_activatedBed=0;m_sleepBed={0,0};m_nativeSleep=false;m_nativeSleepCompleted=false;
        }

        if (!m_lastTick)
            m_lastTick = m_world.GetTick();

        const auto now = m_world.GetTick();

        // we got disconnected or the client got ahead of us
        if (now < m_lastTick)
        {
            m_lastTick=now;
            return;
        }

        const auto delta = now - m_lastTick;
        m_lastTick = now;

        m_onlineTime.Update(delta);
        pGameTime->TimeScale->f = m_onlineTime.m_timeModel.TimeScale;
        pGameTime->GameDay->f = m_onlineTime.m_timeModel.Day;
        pGameTime->GameMonth->f = m_onlineTime.m_timeModel.Month;
        pGameTime->GameYear->f = m_onlineTime.m_timeModel.Year;
        pGameTime->GameDaysPassed->f += m_onlineTime.GetDeltaTime(delta) * (1.f / 24.f);

        // time transition in
        if (m_fadeTimer < kTransitionSpeed)
        {
            pGameTime->GameHour->f = TimeInterpolate(m_offlineTime.m_timeModel, m_onlineTime.m_timeModel);
            m_fadeTimer += updateDelta;
        }
        else
            pGameTime->GameHour->f = m_onlineTime.m_timeModel.Time;
    }
}
