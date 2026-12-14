#include <spdlog/fmt/fmt.h>
#include <FocusTiming.h>
#include <VersionDb.h>
#include <DiagnosticSession.h>
#include <cmath>
#include <array>
#include <TiltedOnlinePCH.h>

#include "World.h"
#include <Games/NativeSave.h>

#include <Services/DiscoveryService.h>
#include <Services/InputService.h>
#include <Services/TransportService.h>
#include <Services/RunnerService.h>
#include <Services/ImguiService.h>
#include <Services/PapyrusService.h>
#include <Services/DiscordService.h>
#include <Services/ObjectService.h>
#include <Services/SavedInventoryEvidence.h>
#include <Services/QuestService.h>
#include <Services/ActorValueService.h>
#include <Services/InventoryService.h>
#include <Services/LiveDropClient.h>
#include <Services/NativeTrade.h>
#include <Services/NativeHomePurchase.h>
#include <Messages/NotifyTrade.h>
#include <Messages/NotifyPairedSave.h>
#include <Services/PairedSaveClient.h>
#include <Services/MagicService.h>
#include <Services/CommandService.h>
#include <Services/CalendarService.h>
#include <Services/StringCacheService.h>
#include <Services/PlayerService.h>
#include <Services/CombatService.h>
#include <Services/WeatherService.h>
#include <Services/MapService.h>

#include <Events/PreUpdateEvent.h>
#include <Events/UpdateEvent.h>

#include <ModCompat/BehaviorVar.h>  

namespace
{
void CheckFocusTiming(bool online,double wall) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    static FocusTiming::Monitor monitor;
    static unsigned report{};
    if (!online) {monitor={}; report=0; return;}
    auto& db=VersionDb::Get();
    // CommonLibSSE-NG RE::BSTimer and SSE Display Tweaks game.cpp, AE.
    static const bool supported=db.GetLoadedVersionString()=="1.6.1170.0";
    if (!supported) return;
    static const auto* game=static_cast<const float*>(db.FindAddressById(410199));
    static const auto* real=static_cast<const float*>(db.FindAddressById(410200));
    static const auto* scale=static_cast<const float*>(db.FindAddressById(388442));
    static const auto* target=static_cast<const float*>(db.FindAddressById(388443));
    if (!game || !real || !scale || !target) return;
    const auto event=FocusTiming::Events.load();
    if (event!=monitor.Seen) report=121;
    const bool restore=monitor.Sample(event,wall,*game,*real,*scale,*target);
    if (restore || (report && (report==121 || report==111 || report==61 || report==1)))
        RuntimeDiagnostics::RecordLazy("focus_timing",[&]{return fmt::format(
            "active={} wall={} game={} real={} scale={} target={} restore={}",
            !(event&1u),wall,*game,*real,*scale,*target,restore);});
    if (report) --report;
    if (!restore) return;
    using SetMultiplier=void(void*,float,bool);
    auto* timer=db.FindAddressById(410196);
    auto* set=reinterpret_cast<SetMultiplier*>(db.FindAddressById(68245));
    if (timer && set) set(timer,1.f,true);
#endif
}
}

namespace
{
struct DiagnosticFrameWork
{
    using Clock=std::chrono::steady_clock;
    uint64_t Capture{};
    Clock::time_point Start{},Last{};
    std::array<double,6> Phase{};
    bool Suspended{};
    DiagnosticFrameWork() noexcept
    {
        auto& recorder=RuntimeDiagnostics::Recorder();
        if(recorder.Accepting()){Capture=recorder.Id();Start=Last=Clock::now();}
    }
    void Mark(size_t index) noexcept
    {
        if(!Capture)return;
        const auto now=Clock::now();
        Phase[index]=std::chrono::duration<double,std::milli>(now-Last).count();
        Last=now;
    }
    ~DiagnosticFrameWork()
    {
        if(!Capture)return;
        auto& recorder=RuntimeDiagnostics::Recorder();
        if(!recorder.Accepting()||recorder.Id()!=Capture)return;
        const auto now=Clock::now();
        static uint64_t capture{};
        static Clock::time_point since{};
        static unsigned samples{},suspended{};
        static double totalMax{};
        static std::array<double,6> maxima{};
        if(capture!=Capture){capture=Capture;since=Start;samples=suspended=0;totalMax=0;maxima={};}
        ++samples;if(Suspended)++suspended;
        totalMax=(std::max)(totalMax,std::chrono::duration<double,std::milli>(now-Start).count());
        for(size_t i=0;i<Phase.size();++i)maxima[i]=(std::max)(maxima[i],Phase[i]);
        if(now-since>=std::chrono::seconds(2))
        {
            RuntimeDiagnostics::RecordLazy("world_update_work",[&]{return
                "samples="+std::to_string(samples)+" suspended="+std::to_string(suspended)+
                " max_total_ms="+std::to_string(totalMax)+" prepare_ms="+std::to_string(maxima[0])+
                " trade_ms="+std::to_string(maxima[1])+" pre_update_ms="+std::to_string(maxima[2])+
                " runner_ms="+std::to_string(maxima[3])+" dispatch_ms="+std::to_string(maxima[4])+
                " suspended_transport_ms="+std::to_string(maxima[5]);});
            since=now;samples=suspended=0;totalMax=0;maxima={};
        }
    }
};
}

World::World()
    : m_runner(m_dispatcher)
    , m_transport(*this, m_dispatcher)
    , m_modSystem(m_dispatcher)
    , m_lastFrameTime{std::chrono::high_resolution_clock::now()}
{
    m_runner.SuspendWorld();
    ctx().emplace<ImguiService>();
    ctx().emplace<DiscoveryService>(*this, m_dispatcher);
    ctx().emplace<OverlayService>(*this, m_transport, m_dispatcher);
    ctx().emplace<InputService>(ctx().at<OverlayService>());
    ctx().emplace<CharacterService>(*this, m_dispatcher, m_transport);
    ctx().emplace<DebugService>(m_dispatcher, *this, m_transport, ctx().at<ImguiService>());
    ctx().emplace<PapyrusService>(m_dispatcher);
    ctx().emplace<DiscordService>(m_dispatcher);
    ctx().emplace<ObjectService>(*this, m_dispatcher, m_transport);
    ctx().emplace<CalendarService>(*this, m_dispatcher, m_transport);
    ctx().emplace<QuestService>(*this, m_dispatcher);
    ctx().emplace<PartyService>(*this, m_dispatcher, m_transport);
    ctx().emplace<ActorValueService>(*this, m_dispatcher, m_transport);
    ctx().emplace<InventoryService>(*this, m_dispatcher, m_transport);
    m_dispatcher.sink<NotifyTrade>().connect<&NativeTrade::OnMessage>();
    m_dispatcher.sink<NotifyPairedSave>().connect<&PairedSaveClient::OnMessage>();
    ctx().emplace<MagicService>(*this, m_dispatcher, m_transport);
    ctx().emplace<CommandService>(*this, m_transport, m_dispatcher);
    ctx().emplace<PlayerService>(*this, m_dispatcher, m_transport);
    ctx().emplace<StringCacheService>(m_dispatcher);
    ctx().emplace<CombatService>(*this, m_transport, m_dispatcher);
    ctx().emplace<WeatherService>(*this, m_transport, m_dispatcher);
    ctx().emplace<MapService>(*this, m_dispatcher, m_transport);

    BehaviorVar::Get()->Init();
}

World::~World() = default;

bool World::Exists() noexcept
{
    return entt::locator<World>::has_value();
}

void World::BeginSaveLoad() noexcept
{
    if (m_loadDepth.fetch_add(1,std::memory_order_acq_rel)!=0)
        return; // inner native loader uses the same boundary
    SavedInventoryEvidence::Clear();
    NativeHomePurchase::ClearWorld();
    m_transport.SuspendForSaveLoad();
    std::unique_lock lock(m_frameMutex,std::try_to_lock);
    // Never block a native load on a game frame or invoke engine teardown on
    // a loader worker. If the old world is no longer safe, discard tracking
    // after the load instead of resolving old FormIDs against the new ESS.
    if (!lock.owns_lock() || m_inWorldFrame || GetCurrentThreadId()!=m_gameThreadId)
    {
        m_lateReset.store(true,std::memory_order_release);
        return;
    }
    m_transport.ResetForSaveLoad(false);
    ResetWorldTracking();
}

void World::EndSaveLoad() noexcept
{
    m_loadDepth.fetch_sub(1,std::memory_order_acq_rel);
}

void World::NoteWorldLoaded() noexcept
{
    // Fallback for loads not entering through the supported early hook.
    // The engine event can run on a worker; no registry or actor operations here.
    if (IsLoadingSave() || m_transport.AtTitle()) return;
    SavedInventoryEvidence::Clear(); // fallback: provenance not established
    NativeHomePurchase::ClearWorld();
    // Close the native/network gate before advertising a pending reset.
    m_transport.SuspendForSaveLoad();
    m_lateReset.store(true,std::memory_order_release);
}

void World::ResetWorldTracking() noexcept
{
    m_trackingReset.store(false,std::memory_order_release);
    m_dispatcher.clear();
    clear<LocalComponent>();
    clear(); // ECS only, not a request to delete native objects
    ctx().at<DiscoveryService>().ResetWorldTracking();
    ctx().at<ObjectService>().ResetWorldTracking();
    ctx().at<OverlayService>().ClearCarriage();
    ctx().at<CalendarService>().ResetClock();
    ctx().at<WeatherService>().ResetWeather();
    LiveDropClient::Clear();
    NativeTrade::RequestIdleRecovery();
    PairedSaveClient::Reset();
    m_dispatcher.clear();
}

void World::Update() noexcept
{
    std::unique_lock lock(m_frameMutex,std::try_to_lock);
    if (!lock.owns_lock() || m_inWorldFrame || IsLoadingSave()) return;
    // BeginMain constructs World before the first Skyrim VM frame.
    // Bind once under the frame lock, never from an input callback.
    if(!m_gameThreadId.load(std::memory_order_relaxed))
        m_gameThreadId.store(GetCurrentThreadId(),std::memory_order_release);
    m_inWorldFrame=true;
    struct FrameGuard { bool& Active; ~FrameGuard(){ Active=false; } } frame{m_inWorldFrame};

    struct SaveFrameGuard
    {
        const World*& Slot;
        ~SaveFrameGuard(){Slot=nullptr;}
    } saveFrame{s_saveFrame};
    s_saveFrame=this;
    DiagnosticFrameWork work;
    if (m_lateReset.exchange(false,std::memory_order_acq_rel))
    {
        m_transport.SuspendForSaveLoad();
        m_transport.ResetForSaveLoad(true);
        ResetWorldTracking();
    }
    const bool wasSuspended=m_transport.AtTitle();
    const bool ready=m_transport.PrepareWorldFrame();
    if (!wasSuspended && m_transport.AtTitle())
    {
        SavedInventoryEvidence::Clear();
        NativeHomePurchase::ClearWorld();
    }
    if (m_trackingReset.load(std::memory_order_acquire) || (!wasSuspended && m_transport.AtTitle()))
        ResetWorldTracking();
    work.Suspended=!ready;
    work.Mark(0);
    const auto cNow = std::chrono::high_resolution_clock::now();
    const auto cDelta = cNow - m_lastFrameTime;
    m_lastFrameTime = cNow;

    const auto cDeltaSeconds = std::chrono::duration_cast<std::chrono::duration<double>>(cDelta).count();
    CheckFocusTiming(ready && m_transport.IsOnline() && !IsWorldResetPending(),cDeltaSeconds);

    // Aggregate the existing World::Update interval, not GPU frame rate.
    // No extra clock reads or per-frame events while diagnostics are off.
    if(auto& recorder=RuntimeDiagnostics::Recorder();recorder.Accepting())
    {
        static uint64_t capture{};
        static unsigned samples{};
        static double total{},maximum{};
        if(capture!=recorder.Id()){capture=recorder.Id();samples=0;total=maximum=0;}
        if(std::isfinite(cDeltaSeconds)&&cDeltaSeconds>=0)
        {
            ++samples;total+=cDeltaSeconds;
            maximum=(std::max)(maximum,cDeltaSeconds);
            if(total>=2.0||samples>=240)
            {
                RuntimeDiagnostics::RecordLazy("world_update_interval",[&]{return
                    "samples="+std::to_string(samples)+" mean_ms="+std::to_string(total*1000/samples)+
                    " max_ms="+std::to_string(maximum*1000);});
                samples=0;total=maximum=0;
            }
        }
    }

    if (!ready)
    {
        m_runner.OnUpdate(UpdateEvent(cDeltaSeconds)); // invalidated tasks are discarded
        work.Mark(3);
        m_transport.Update(); // drain cancelled DNS without dispatching gameplay packets
        work.Mark(5);
        return;
    }
    NativeSave::Poll();
    NativeTrade::Update(*this);
    work.Mark(1);
    m_dispatcher.trigger(PreUpdateEvent(cDeltaSeconds));
    work.Mark(2);

    // Force run this before so we get the tasks scheduled to run
    m_runner.OnUpdate(UpdateEvent(cDeltaSeconds));
    work.Mark(3);
    if (!m_transport.AtTitle() && !IsLoadingSave())
        m_dispatcher.trigger(UpdateEvent(cDeltaSeconds));
    work.Mark(4);
}

RunnerService& World::GetRunner() noexcept
{
    return m_runner;
}

TransportService& World::GetTransport() noexcept
{
    return m_transport;
}

ModSystem& World::GetModSystem() noexcept
{
    return m_modSystem;
}

uint64_t World::GetTick() const noexcept
{
    return m_transport.GetClock().GetCurrentTick();
}

void World::Create() noexcept
{
    if (!entt::locator<World>::has_value())
    {
        entt::locator<World>::emplace();
    }
}

World& World::Get() noexcept
{
    return entt::locator<World>::value();
}
