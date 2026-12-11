#include <TiltedOnlinePCH.h>

#include <Services/OverlayService.h>
#include <DiagnosticSession.h>
#include <DiagnosticArchive.h>
#include <Services/DiagnosticShareClient.h>
#include <Messages/NotifyDiagnosticTransfer.h>
#include <DiagnosticPaths.h>
#include <Games/TES.h>
#include <VersionDb.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <Messages/RequestDiagnosticCapture.h>
#include <Messages/NotifyDiagnosticCapture.h>
#include <Services/NativePersonalStorage.h>
#include <Services/ImguiService.h>

#include <OverlayApp.hpp>

#include <D3D11Hook.hpp>
#include <DInputHook.hpp>
#include <OverlayRenderHandlerD3D11.hpp>

#include <Systems/RenderSystemD3D11.h>

#include <World.h>

#include <Services/OverlayClient.h>
#include <Services/TransportService.h>

#include <Messages/NotifyChatMessageBroadcast.h>
#include <Messages/NotifyPlayerList.h>
#include <Messages/NotifyPlayerLeft.h>
#include <Messages/NotifyPlayerJoined.h>
#include <Messages/NotifyPlayerDialogue.h>
#include <Messages/NotifyPlayerLevel.h>
#include <Messages/NotifyPlayerCellChanged.h>
#include <Messages/NotifyTeleport.h>
#include <Messages/RequestPlayerHealthUpdate.h>
#include <Messages/NotifyPlayerHealthUpdate.h>

#include <Structs/GridCellCoords.h>

#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/ConnectionErrorEvent.h>
#include <Events/UpdateEvent.h>
#include <Events/ActivateEvent.h>
#include <Services/PartyService.h>
#include <Events/PartyJoinedEvent.h>
#include <Events/PartyLeftEvent.h>

#include <PlayerCharacter.h>
#include <Forms/TESWorldSpace.h>
#include <Forms/TESObjectCELL.h>
#include <Games/ActorExtension.h>

using TiltedPhoques::OverlayRenderHandler;
using TiltedPhoques::OverlayRenderHandlerD3D11;

struct D3D11RenderProvider final : OverlayApp::RenderProvider, OverlayRenderHandlerD3D11::Renderer
{
    explicit D3D11RenderProvider(RenderSystemD3D11* apRenderSystem)
        : m_pRenderSystem(apRenderSystem)
    {
    }

    OverlayRenderHandler* Create() override
    {
        auto* pHandler = new OverlayRenderHandlerD3D11(this);
        pHandler->SetVisible(true);

        return pHandler;
    }

    [[nodiscard]] HWND GetWindow() override { return m_pRenderSystem->GetWindow(); }

    [[nodiscard]] IDXGISwapChain* GetSwapChain() const noexcept override { return m_pRenderSystem->GetSwapChain(); }
    [[nodiscard]] ID3D11Device* GetDevice() const noexcept override { return m_pRenderSystem->GetDevice(); }
    [[nodiscard]] ID3D11DeviceContext* GetDeviceContext() const noexcept override { return m_pRenderSystem->GetDeviceContext(); }

private:
    RenderSystemD3D11* m_pRenderSystem;
};

// Restore the stock STR 1.8.4 CEF mode. The pinned later upstream forced
// CPU rendering to avoid incomplete UI painting under GPU pressure; that
// also changes off-screen browser work before any gameplay starts.
String GetCellName(const GameId& aWorldSpaceId, const GameId& aCellId) noexcept
{
    auto& modSystem = World::Get().GetModSystem();

    String cellName = "UNKNOWN";

    if (aWorldSpaceId)
    {
        const uint32_t worldSpaceId = modSystem.GetGameId(aWorldSpaceId);
        TESWorldSpace* pWorldSpace = Cast<TESWorldSpace>(TESForm::GetById(worldSpaceId));
        if (pWorldSpace)
            cellName = pWorldSpace->GetName();
    }
    else
    {
        const uint32_t cellId = modSystem.GetGameId(aCellId);
        TESObjectCELL* pCell = Cast<TESObjectCELL>(TESForm::GetById(cellId));
        if (pCell)
            cellName = pCell->GetName();
    }

    return cellName;
}

std::optional<float> CalculateHealthPercentage(Actor* apActor) noexcept
{
    if (!apActor || apActor->IsDeleted() || apActor->IsStillLoading()) return {};
    const double maximum = static_cast<double>(apActor->GetActorPermanentValue(ActorValueInfo::kHealth)) +
        apActor->healthModifiers.temporaryModifier;
    const double health = apActor->GetActorValue(ActorValueInfo::kHealth);
    if (!std::isfinite(maximum) || maximum<=0.0 || !std::isfinite(health)) return {};
    // Presentation only; never modify a native actor value.
    return static_cast<float>(std::clamp(health/maximum*100.0,0.0,100.0));
}

OverlayService::OverlayService(World& aWorld, TransportService& transport, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
    , m_transport(transport)
{
    m_updateConnection = aDispatcher.sink<UpdateEvent>().connect<&OverlayService::OnUpdate>(this);
    m_diagnosticConnection=aDispatcher.sink<NotifyDiagnosticCapture>().connect<&OverlayService::OnDiagnosticCapture>(this);
    m_diagnosticTransferConnection=aDispatcher.sink<NotifyDiagnosticTransfer>().connect<&OverlayService::OnDiagnosticTransfer>(this);
    m_boardConnection=aDispatcher.sink<ActivateEvent>().connect<&OverlayService::OnBoardCarriage>(this);
    m_noticeConnection=aDispatcher.sink<NotifyPartyTravel>().connect<&OverlayService::OnTravelNotice>(this);
    EventDispatcherManager::Get()->fastTravelEndEvent.RegisterSink(this);
    m_peerHudDrawConnection=aWorld.ctx().at<ImguiService>().OnDraw.connect<&OverlayService::DrawPeerHud>(this);
    m_connectedConnection = aDispatcher.sink<ConnectedEvent>().connect<&OverlayService::OnConnectedEvent>(this);
    m_disconnectedConnection = aDispatcher.sink<DisconnectedEvent>().connect<&OverlayService::OnDisconnectedEvent>(this);
    m_connectionErrorConnection = aDispatcher.sink<ConnectionErrorEvent>().connect<&OverlayService::OnConnectionError>(this);
    m_chatMessageConnection = aDispatcher.sink<NotifyChatMessageBroadcast>().connect<&OverlayService::OnChatMessageReceived>(this);
    m_playerJoinedConnection = aDispatcher.sink<NotifyPlayerJoined>().connect<&OverlayService::OnPlayerJoined>(this);
    m_playerLeftConnection = aDispatcher.sink<NotifyPlayerLeft>().connect<&OverlayService::OnPlayerLeft>(this);
    m_playerDialogueConnection = aDispatcher.sink<NotifyPlayerDialogue>().connect<&OverlayService::OnPlayerDialogue>(this);
    m_playerAddedConnection = m_world.on_destroy<WaitingFor3D>().connect<&OverlayService::OnWaitingFor3DRemoved>(this);
    m_playerRemovedConnection = m_world.on_destroy<PlayerComponent>().connect<&OverlayService::OnPlayerComponentRemoved>(this);
    m_playerLevelConnection = aDispatcher.sink<NotifyPlayerLevel>().connect<&OverlayService::OnPlayerLevel>(this);
    m_cellChangedConnection = aDispatcher.sink<NotifyPlayerCellChanged>().connect<&OverlayService::OnPlayerCellChanged>(this);
    m_teleportConnection = aDispatcher.sink<NotifyTeleport>().connect<&OverlayService::OnNotifyTeleport>(this);
    m_playerHealthConnection = aDispatcher.sink<NotifyPlayerHealthUpdate>().connect<&OverlayService::OnNotifyPlayerHealthUpdate>(this);
    m_partyJoinedConnection = aDispatcher.sink<PartyJoinedEvent>().connect<&OverlayService::OnPartyJoinedEvent>(this);
    m_partyLeftConnection = aDispatcher.sink<PartyLeftEvent>().connect<&OverlayService::OnPartyLeftEvent>(this);
}

OverlayService::~OverlayService() noexcept
{
    EventDispatcherManager::Get()->fastTravelEndEvent.UnRegisterSink(this);
}

void OverlayService::Create(RenderSystemD3D11* apRenderSystem) noexcept
{
    m_pProvider = TiltedPhoques::MakeUnique<D3D11RenderProvider>(apRenderSystem);
    m_gameOverlayClient=new ::OverlayClient(m_transport,m_pProvider->Create());
    m_pOverlay = new OverlayApp(m_pProvider.get(),m_gameOverlayClient);

    if (!m_pOverlay->Initialize())
    {
        spdlog::error("Overlay could not be initialized");
        if (int32_t exitCode = CefGetExitCode())
        {
            spdlog::critical("CEF failed to initialize, exit code {}. See 'cef_types.h' for description", exitCode);
        }
    }

    m_pOverlay->GetClient()->Create();
}

void OverlayService::Render() noexcept
{
    auto pPlayer = PlayerCharacter::Get();
    bool inGame = !m_transport.AtTitle() && pPlayer && pPlayer->GetNiNode();
    if (inGame && !m_inGame)
        SetInGame(true);
    else if (!inGame && m_inGame)
        SetInGame(false);

    // No interactive or party UI is displayed before a native world exists.
    // Keep the browser alive; only omit the unused draw on the render thread.
    if (inGame) m_pOverlay->GetClient()->Render();
}

void OverlayService::Reset() const noexcept
{
    m_pOverlay->GetClient()->Reset();
}

void OverlayService::Reload() noexcept
{
    SetInGame(false);
    SetActive(false);
    GetOverlayApp()->GetClient()->GetBrowser()->Reload();
    Initialize();
    SetInGame(true);
    m_pOverlay->ExecuteAsync("enterGame");
    SetActive(true);
}

void OverlayService::Initialize() noexcept
{
    m_pOverlay->ExecuteAsync("init");
}

void OverlayService::SetActive(bool aActive) noexcept
{
    if (aActive && !m_inGame) aActive=false;
    if (m_active == aActive)
    {
        // DirectInput arms on key-down, before the overlay key-up. A
        // cancelled or lost key-up may leave capture active while the UI
        // is already inactive. Deactivation must still release that capture.
        if(!aActive)
        {
            if(TiltedPhoques::DInputHook::Get().IsEnabled())
                TiltedPhoques::DInputHook::Get().SetEnabled(false);
            if (m_pOverlay&&m_pOverlay->GetClient())
                if (auto renderer=m_pOverlay->GetClient()->GetOverlayRenderHandler()) renderer->SetCursorVisible(false);
        }
        return;
    }

    m_active = aActive;

    if (m_pOverlay) m_pOverlay->ExecuteAsync(m_active ? "activate" : "deactivate");
    if (!m_active)
    {
        TiltedPhoques::DInputHook::Get().SetEnabled(false);
        if (m_pOverlay && m_pOverlay->GetClient())
            if (auto renderer=m_pOverlay->GetClient()->GetOverlayRenderHandler()) renderer->SetCursorVisible(false);
    }
}

bool OverlayService::GetActive() const noexcept
{
    return m_active;
}

void OverlayService::SetInGame(bool aInGame) noexcept
{
    if (m_inGame == aInGame)
        return;
    m_inGame = aInGame;

    if (m_inGame)
    {
        SetVersion(BUILD_COMMIT);
        m_pOverlay->ExecuteAsync("enterGame");
    }
    else
    {
        m_pOverlay->ExecuteAsync("exitGame");
        SetActive(false);
    }
}

bool OverlayService::GetInGame() const noexcept
{
    return m_inGame;
}

void OverlayService::SetVersion(const std::string& acVersion)
{
    if (!m_pOverlay)
        return;

    auto pArguments = CefListValue::Create();

    pArguments->SetString(0, acVersion);
    m_pOverlay->ExecuteAsync("setVersion", pArguments);
}

void OverlayService::SendSystemMessage(const std::string& acMessage)
{
    if (!m_pOverlay)
        return;

    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, kSystemMessage);
    pArguments->SetString(1, acMessage);

    m_pOverlay->ExecuteAsync("message", pArguments);
}

void OverlayService::SetPlayerHealthPercentage(uint32_t aFormId) const noexcept
{
    Actor* pActor = Cast<Actor>(TESForm::GetById(aFormId));
    if (!pActor)
    {
        spdlog::error("{}: cannot find actor for form id {:X}", __FUNCTION__, aFormId);
        return;
    }

    const auto percentage = CalculateHealthPercentage(pActor);
    if (!percentage || !m_pOverlay) return;

    auto view = m_world.view<FormIdComponent, PlayerComponent>();
    auto entityIt = std::find_if(view.begin(), view.end(), [view, aFormId](auto aEntity) { return view.get<FormIdComponent>(aEntity).Id == aFormId; });

    if (entityIt == view.end())
    {
        spdlog::error("{}: cannot find player entity for form id {:X}", __FUNCTION__, aFormId);
        return;
    }

    const auto& playerComponent = view.get<PlayerComponent>(*entityIt);

    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, playerComponent.Id);
    pArguments->SetDouble(1, static_cast<double>(*percentage));
    m_pOverlay->ExecuteAsync("setHealth", pArguments);
}

void OverlayService::DiagnosticPlugins(const char* stage) noexcept
{
    auto& recorder=RuntimeDiagnostics::Recorder();
    if(!recorder.Accepting())return;
    try
    {
        if(!m_inGame||m_world.IsLoadingSave())
        {recorder.Record(stage,"UNKNOWN: native world not ready");return;}
        auto* manager=ModManager::Get();
        if(!manager){recorder.Record(stage,"UNKNOWN: mod manager unavailable");return;}
        unsigned count=0;
        for(const auto* mod:manager->mods)
        {
            if(!mod||!mod->IsLoaded())continue;
            const auto* end=std::find(mod->filename,mod->filename+sizeof(mod->filename),'\0');
            if(end==mod->filename+sizeof(mod->filename))continue;
            std::string name(mod->filename,end);
            const auto separator=name.find_last_of("/\\");
            if(separator!=std::string::npos)name.erase(0,separator+1);
            if(name.empty())continue;
            recorder.Record(stage,fmt::format("{} {} {}",mod->IsLite()?"light":"full",mod->GetId(),name));
            ++count;
        }
        recorder.Record("plugin_snapshot",fmt::format("stage={} count={}",stage,count));
    }catch(...){recorder.Record(stage,"UNKNOWN: snapshot failed");}
}
void OverlayService::JoinDiagnosticCapture(uint32_t player) noexcept
{
    auto& recorder=RuntimeDiagnostics::Recorder();
    if(!m_transport.IsOnline())return;
    if(!recorder.Accepting()){LeaveDiagnosticCapture();return;}
    // An acknowledged capture survives the reliable same-session F9 barrier.
    if(m_diagnosticRequest==recorder.Id()&&m_diagnosticServer)return;
    RequestDiagnosticCapture request{};
    request.Local=recorder.Id();request.Enabled=true;
    const bool sent=m_transport.Send(request);
    if(sent)m_diagnosticRequest=request.Local;
    RuntimeDiagnostics::RecordLazy("server_join_request",[&]{
        return fmt::format("player={} client_capture={} sent={}",player,request.Local,sent);});
}
void OverlayService::LeaveDiagnosticCapture() noexcept
{
    m_diagnosticServer=0;
    if(!m_diagnosticRequest)return;
    if(!m_transport.HasWorldSession()){m_diagnosticRequest=0;return;}
    if(!m_transport.IsOnline())return; // retry on the existing connected/reload event
    RequestDiagnosticCapture request{};
    request.Local=m_diagnosticRequest;
    const bool sent=m_transport.Send(request);
    RuntimeDiagnostics::RecordLazy("server_leave_request",[&]{
        return fmt::format("client_capture={} sent={}",request.Local,sent);});
    if(sent)m_diagnosticRequest=0;
}
void OverlayService::OnDiagnosticCapture(const NotifyDiagnosticCapture& reply) noexcept
{
    auto& recorder=RuntimeDiagnostics::Recorder();
    if(!recorder.Accepting()||reply.Local!=recorder.Id()||reply.Local!=m_diagnosticRequest)return;
    m_diagnosticServer=reply.Server;
    RuntimeDiagnostics::RecordLazy("server_link",[&]{
        return fmt::format("player={} client_capture={} server_capture={}",reply.Player,reply.Local,reply.Server);});
    PublishDiagnosticsStatus();
}
void OverlayService::OnDiagnosticTransfer(const NotifyDiagnosticTransfer& msg) noexcept
{
    DiagnosticShareClient::OnMessage(m_world,msg);
}
void OverlayService::DiagnosticsAction(int action,const std::string& note) noexcept
{
    auto& recorder=RuntimeDiagnostics::Recorder();
    try
    {
        if(action==1&&!recorder.Accepting()&&recorder.GetState()!=RuntimeDiagnostics::State::Stopping&&
            !m_diagnosticAutoExport&&RuntimeDiagnostics::LocalExporter().GetState()!=RuntimeDiagnostics::ExportState::Working)
        {
            DiagnosticShareClient::Cancel(m_world);
            LeaveDiagnosticCapture();
            const auto id=recorder.Start(RuntimeDiagnostics::ReportRoot(TiltedPhoques::GetPath()/"logs"),"client",BUILD_COMMIT,
                TiltedPhoques::GetPath()/"BUILD-REVISION.txt");
            if(id)
            {
                m_diagnosticPlan.Reset();
                recorder.Record("preflight",std::string("runtime=")+VersionDb::Get().GetLoadedVersionString());
                recorder.Record("preflight",GetModuleHandleW(L"skse64_1_6_1170.dll")?"skse_module=present":"skse_module=not_observed");
                DiagnosticPlugins("plugin_before");
                JoinDiagnosticCapture(m_transport.GetLocalPlayerId());
            }
        }
        else if(action==2&&recorder.Accepting())
        {
            m_diagnosticPlan.Finish(recorder,"INCOMPLETE");
            DiagnosticPlugins("plugin_after");
            LeaveDiagnosticCapture();
            m_diagnosticAutoExport=recorder.Id();
            recorder.Stop();
        }
        else if(action==3)
            m_diagnosticPlan.Problem(recorder,note);
        else if(action==4)
            m_diagnosticPlan.Begin(recorder,note);
        else if(action==5)
            m_diagnosticPlan.Finish(recorder,"USER_OBSERVED");
        else if(action==6)
            m_diagnosticPlan.Finish(recorder,"USER_REPORTED_FAIL");
        else if(action==7)
            m_diagnosticPlan.Finish(recorder,"NOT_RUN");
        else if(action==8)
            m_diagnosticPlan.Finish(recorder,"INCOMPLETE");
        else if(action==9&&!recorder.Accepting()&&recorder.GetState()!=RuntimeDiagnostics::State::Stopping&&recorder.Id())
            RuntimeDiagnostics::LocalExporter().Start(RuntimeDiagnostics::ReportRoot(TiltedPhoques::GetPath()/"logs"),"client",recorder.Id());
        else if(action==10&&!recorder.Accepting()&&recorder.GetState()!=RuntimeDiagnostics::State::Stopping)
            RuntimeDiagnostics::LocalExporter().Start(RuntimeDiagnostics::ReportRoot(TiltedPhoques::GetPath()/"logs"),"client",0,recorder.Id());
        else if(action==11&&!recorder.Accepting()&&recorder.GetState()!=RuntimeDiagnostics::State::Stopping&&recorder.Id())
            RuntimeDiagnostics::LocalExporter().Start(RuntimeDiagnostics::ReportRoot(TiltedPhoques::GetPath()/"logs"),"client",recorder.Id(),0,true);
        else if(action==12&&!recorder.Accepting()&&recorder.GetState()!=RuntimeDiagnostics::State::Stopping)
            RuntimeDiagnostics::LocalExporter().Start(RuntimeDiagnostics::ReportRoot(TiltedPhoques::GetPath()/"logs"),"client",0,recorder.Id(),true);
        else if(action==13)DiagnosticShareClient::Start(m_world,true);
        else if(action==14)DiagnosticShareClient::Start(m_world,false);
        else if(action==15)DiagnosticShareClient::Cancel(m_world);
    }
    catch(...){recorder.Record("diagnostic_error","control action failed");}
    PublishDiagnosticsStatus();
}
void OverlayService::PublishDiagnosticsStatus() noexcept
{
    try
    {
        auto& recorder=RuntimeDiagnostics::Recorder();
        const auto state=recorder.GetState();
        if(state==RuntimeDiagnostics::State::Failed)LeaveDiagnosticCapture();
        m_diagnosticState=static_cast<int>(state);
        if(!m_pOverlay)return;
        std::string status;
        switch(state)
        {
        case RuntimeDiagnostics::State::Idle:status="Диагностика выключена.";break;
        case RuntimeDiagnostics::State::Starting:status="Подготовка локального отчёта.";break;
        case RuntimeDiagnostics::State::Recording:status="Запись активна. Можно играть.";break;
        case RuntimeDiagnostics::State::Stopping:status="Сохранение записанных событий.";break;
        case RuntimeDiagnostics::State::Complete:status="Локальный отчёт сохранён.";break;
        case RuntimeDiagnostics::State::Incomplete:status="Отчёт сохранён, но часть событий потеряна.";break;
        case RuntimeDiagnostics::State::Failed:status="Ошибка записи. Сохранившиеся данные не удалены.";break;
        }
        if(recorder.Accepting())
            status+=m_diagnosticServer?" Сервер принял запрос записи.":m_diagnosticRequest?
                " Серверный отчёт не подтверждён.":" Локальная запись.";
        else if(m_diagnosticRequest)status+=" Запрос остановки сервера ожидает подключения.";
        const auto path=recorder.Path().u8string();
        auto args=CefListValue::Create();
        args->SetInt(0,m_diagnosticState);args->SetString(1,status);
        args->SetString(2,std::string(path.begin(),path.end()));
        args->SetString(3,recorder.Accepting()?std::string(m_diagnosticPlan.Active()):std::string{});
        auto& exporter=RuntimeDiagnostics::LocalExporter();
        const auto exportState=exporter.GetState();
        m_diagnosticExportState=static_cast<int>(exportState);
        const auto exported=exporter.Path().u8string();
        args->SetInt(4,m_diagnosticExportState);
        args->SetString(5,std::string(exported.begin(),exported.end()));
        args->SetBool(6,recorder.Id()!=0);
        m_diagnosticShareState=static_cast<int>(DiagnosticShareClient::GetState());
        args->SetInt(7,m_diagnosticShareState);
        const auto shared=DiagnosticShareClient::Path().u8string();
        args->SetString(8,std::string(shared.begin(),shared.end()));
        m_pOverlay->ExecuteAsync("diagnosticsStatus",args);
    }catch(...){}
}
void OverlayService::UpdateDiagnostics() noexcept
{
    DiagnosticShareClient::Update(m_world);
    auto& recorder=RuntimeDiagnostics::Recorder();
    const auto state=recorder.GetState();
    if(m_diagnosticAutoExport&&!RuntimeDiagnostics::Accepts(state)&&state!=RuntimeDiagnostics::State::Stopping&&
        RuntimeDiagnostics::LocalExporter().GetState()!=RuntimeDiagnostics::ExportState::Working)
    {
        const auto capture=m_diagnosticAutoExport;
        m_diagnosticAutoExport=0;
        if(capture==recorder.Id())
            RuntimeDiagnostics::LocalExporter().Start(RuntimeDiagnostics::ReportRoot(TiltedPhoques::GetPath()/"logs"),
                "client",capture,0,true,false,true);
    }
    if(static_cast<int>(state)==m_diagnosticState&&
        static_cast<int>(RuntimeDiagnostics::LocalExporter().GetState())==m_diagnosticExportState&&
        static_cast<int>(DiagnosticShareClient::GetState())==m_diagnosticShareState)return;
    if(!RuntimeDiagnostics::Accepts(state))LeaveDiagnosticCapture();
    PublishDiagnosticsStatus();
}

void OverlayService::OnUpdate(const UpdateEvent&) noexcept
{
    UpdateDiagnostics();
    RunDebugDataUpdates();
    RunPlayerHealthUpdates();
    UpdatePeerHud();
    NativePersonalStorage::UpdateHud();
    UpdateMapTravel();
    UpdateCarriage();
}

void OverlayService::OnConnectedEvent(const ConnectedEvent& acEvent) noexcept
{
    RuntimeDiagnostics::RecordLazy("connected",[&]{return fmt::format("player={} reload={}",acEvent.PlayerId,acEvent.WorldReload);});
    JoinDiagnosticCapture(acEvent.PlayerId);
    if(acEvent.WorldReload)return;
    m_pOverlay->ExecuteAsync("connect");

    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, acEvent.PlayerId);
    m_pOverlay->ExecuteAsync("setLocalPlayerId", pArguments);
}

void OverlayService::OnDisconnectedEvent(const DisconnectedEvent& event) noexcept
{
    m_reportedHealth.reset();
    m_healthParty.clear();
    DiagnosticShareClient::Cancel(m_world);
    RuntimeDiagnostics::RecordLazy("disconnected",[&]{return fmt::format("keep_session={} world_replaced={}",event.KeepSession,event.WorldReplaced);});
    if(!event.KeepSession){m_diagnosticRequest=m_diagnosticServer=0;if(RuntimeDiagnostics::Recorder().Accepting())PublishDiagnosticsStatus();}
    ClearCarriage();
    m_peerLocation={};m_peerRoute={};
    ClearPeerHud();
    SetActive(false);
    if (!event.KeepSession&&m_pOverlay) m_pOverlay->ExecuteAsync("disconnect");
}

void OverlayService::OnWaitingFor3DRemoved(entt::registry& aRegistry, entt::entity aEntity) const noexcept
{
    if (!m_transport.IsOnline() || !m_pOverlay) return;
    const auto* pPlayerComponent = m_world.try_get<PlayerComponent>(aEntity);
    if (!pPlayerComponent) return;
    const auto* formIdComponent = m_world.try_get<FormIdComponent>(aEntity);
    if (!formIdComponent) return;
    Actor* pActor = Cast<Actor>(TESForm::GetById(formIdComponent->Id));
    if (!pActor) return;

    const auto percentage = CalculateHealthPercentage(pActor);
    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, pPlayerComponent->Id);
    // 3D readiness is independent of whether health could be read.
    // The existing UI event accepts an absent optional health sample.
    if (percentage) pArguments->SetDouble(1, static_cast<double>(*percentage));
    m_pOverlay->ExecuteAsync("setPlayer3dLoaded", pArguments);
}

void OverlayService::OnPlayerComponentRemoved(entt::registry& aRegistry, entt::entity aEntity) const noexcept
{
    if (!m_transport.IsOnline() || !m_pOverlay) return;
    const auto& playerComponent = m_world.get<PlayerComponent>(aEntity);

    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, playerComponent.Id);

    m_pOverlay->ExecuteAsync("setPlayer3dUnloaded", pArguments);
}

void OverlayService::OnChatMessageReceived(const NotifyChatMessageBroadcast& acMessage) noexcept
{
    if (!m_pOverlay)
        return;

    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, (int)acMessage.MessageType);
    pArguments->SetString(1, acMessage.ChatMessage.c_str());
    pArguments->SetString(2, acMessage.PlayerName.c_str());

    m_pOverlay->ExecuteAsync("message", pArguments);
}

void OverlayService::OnPlayerDialogue(const NotifyPlayerDialogue& acMessage) noexcept
{
    if (!m_pOverlay)
        return;

    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, kPlayerDialogue);
    pArguments->SetString(1, acMessage.Text.c_str());
    pArguments->SetString(2, acMessage.Name.c_str());

    m_pOverlay->ExecuteAsync("message", pArguments);
}

void OverlayService::OnConnectionError(const ConnectionErrorEvent& acConnectedEvent) const noexcept
{
    if (!m_pOverlay) return;
    auto pArgs = CefListValue::Create();
    pArgs->SetString(0, acConnectedEvent.ErrorDetail.c_str());
    m_pOverlay->ExecuteAsync("triggerError", pArgs);
}

void OverlayService::OnPlayerJoined(const NotifyPlayerJoined& acMessage) noexcept
{
    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, acMessage.PlayerId);
    pArguments->SetString(1, acMessage.Username.c_str());
    pArguments->SetInt(2, acMessage.Level);

    String cellName = GetCellName(acMessage.WorldSpaceId, acMessage.CellId);
    pArguments->SetString(3, cellName.c_str());

    m_pOverlay->ExecuteAsync("playerConnected", pArguments);
}

void OverlayService::OnPlayerLeft(const NotifyPlayerLeft& acMessage) noexcept
{
    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, acMessage.PlayerId);
    pArguments->SetString(1, acMessage.Username.c_str());
    m_pOverlay->ExecuteAsync("playerDisconnected", pArguments);
}

void OverlayService::OnPlayerLevel(const NotifyPlayerLevel& acMessage) noexcept
{
    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, acMessage.PlayerId);
    pArguments->SetInt(1, acMessage.NewLevel);
    m_pOverlay->ExecuteAsync("setLevel", pArguments);
}

void OverlayService::OnPlayerCellChanged(const NotifyPlayerCellChanged& acMessage) noexcept
{
    if (acMessage.HasPosition)
    {
        const auto& party=m_world.GetPartyService();
        const auto& members=party.GetPartyMembers();
        if (!m_transport.IsOnline()||m_world.IsLoadingSave()||!party.IsInParty()||members.size()!=2||
            acMessage.PlayerId==m_transport.GetLocalPlayerId()||
            std::find(members.begin(),members.end(),acMessage.PlayerId)==members.end()) return;
        m_peerLocation={acMessage.PlayerId,acMessage.CellId,acMessage.WorldSpaceId,
            NiPoint3(static_cast<const glm::vec3&>(acMessage.Position)),std::chrono::steady_clock::now()};
        return; // periodic location is HUD-only, no repeated cell menu update
    }
    if (m_peerLocation.Player==acMessage.PlayerId&&
        (m_peerLocation.Cell!=acMessage.CellId||m_peerLocation.World!=acMessage.WorldSpaceId)) m_peerLocation={};
    if (!m_pOverlay) return;
    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, acMessage.PlayerId);
    String cellName = GetCellName(acMessage.WorldSpaceId, acMessage.CellId);
    pArguments->SetString(1, cellName.c_str());
    m_pOverlay->ExecuteAsync("setCell", pArguments);
}

void OverlayService::OnNotifyTeleport(const NotifyTeleport& acMessage) noexcept
{
    auto* player=PlayerCharacter::Get();
    if (!player||m_world.IsLoadingSave()||m_world.IsWorldResetPending())
        return;
    const auto& position=acMessage.Position;
    if ((!acMessage.CellId&&!acMessage.WorldSpaceId)||
        !std::isfinite(position.x)||!std::isfinite(position.y)||!std::isfinite(position.z))
    {
        SendSystemMessage("Не удалось переместиться к напарнику.");
        return;
    }
    auto& modSystem = m_world.GetModSystem();

    const uint32_t cellId = acMessage.CellId ? modSystem.GetGameId(acMessage.CellId) : 0;
    TESObjectCELL* pCell = cellId ? Cast<TESObjectCELL>(TESForm::GetById(cellId)) : nullptr;
    if (!pCell)
    {
        const uint32_t worldSpaceId = acMessage.WorldSpaceId ? modSystem.GetGameId(acMessage.WorldSpaceId) : 0;
        TESWorldSpace* pWorldSpace = worldSpaceId ? Cast<TESWorldSpace>(TESForm::GetById(worldSpaceId)) : nullptr;
        // The pinned GridCellCoords helper casts floor(x/4096) to int32_t.
        // Do not invoke it or the native cell loader on unrepresentable values.
        const auto gridFits=[](float value) {
            const double grid=std::floor(static_cast<double>(value)/4096.0);
            return grid>=std::numeric_limits<int32_t>::min()&&grid<=std::numeric_limits<int32_t>::max();
        };
        if (pWorldSpace&&gridFits(position.x)&&gridFits(position.y))
        {
            GridCellCoords coordinates = GridCellCoords::CalculateGridCellCoords(position);
            pCell = pWorldSpace->LoadCell(coordinates.X, coordinates.Y);
        }

        if (!pCell)
        {
            spdlog::error("Failed to fetch cell to teleport to.");
            m_world.GetOverlayService().SendSystemMessage("Не удалось переместиться к напарнику.");
            return;
        }
    }

    RuntimeDiagnostics::RecordLazy("travel_native_move_requested",[&]{return fmt::format(
        "player={} cell={} cell_mod={} world={} world_mod={} resolved_form={}",m_transport.GetLocalPlayerId(),
        acMessage.CellId.BaseId,acMessage.CellId.ModId,acMessage.WorldSpaceId.BaseId,acMessage.WorldSpaceId.ModId,pCell->formID);});
    player->MoveTo(pCell, position);
}

void OverlayService::OnNotifyPlayerHealthUpdate(const NotifyPlayerHealthUpdate& acMessage) noexcept
{
    if (!std::isfinite(acMessage.Percentage) || !m_pOverlay) return;
    const float percentage = std::clamp(acMessage.Percentage,0.f,100.f);

    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, acMessage.PlayerId);
    pArguments->SetDouble(1, static_cast<double>(percentage));
    m_pOverlay->ExecuteAsync("setHealth", pArguments);
}

void OverlayService::OnPartyJoinedEvent(const PartyJoinedEvent& acEvent) noexcept
{
    m_reportedHealth.reset();
    m_healthParty.clear();
    if (acEvent.IsLeader)
        m_world.GetOverlayService().GetOverlayApp()->ExecuteAsync("partyCreated");
}

void OverlayService::OnPartyLeftEvent(const PartyLeftEvent& acEvent) noexcept
{
    m_reportedHealth.reset();
    m_healthParty.clear();
    ClearCarriage();
    m_peerLocation={};m_peerRoute={};
    ClearPeerHud();
    m_world.GetOverlayService().GetOverlayApp()->ExecuteAsync("partyLeft");
}

void OverlayService::RunDebugDataUpdates() noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenUpdates = 1000ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenUpdates)
        return;

    lastSendTimePoint = now;

    auto internalStats = m_transport.GetStatistics();
    auto steamStats = m_transport.GetConnectionStatus();

    auto pArguments = CefListValue::Create();
    pArguments->SetInt(0, steamStats.m_flOutPacketsPerSec);
    pArguments->SetInt(1, steamStats.m_flInPacketsPerSec);
    pArguments->SetInt(2, steamStats.m_nPing);
    pArguments->SetInt(3, 0);
    pArguments->SetInt(4, internalStats.SentBytes);
    pArguments->SetInt(5, internalStats.RecvBytes);

    m_pOverlay->ExecuteAsync("debugData", pArguments);
}

// TODO(cosideci): this whole thing is a really hacky solution to
// health sync code being somewhat broken for players.
void OverlayService::RunPlayerHealthUpdates() noexcept
{
    const auto& party=m_world.GetPartyService();
    if (!m_transport.IsConnected() || m_world.IsLoadingSave() || !party.IsInParty())
    {
        m_reportedHealth.reset();
        m_healthParty.clear();
        return;
    }

    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenUpdates = 500ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenUpdates)
        return;

    lastSendTimePoint = now;

    const auto& members=party.GetPartyMembers();
    if (members.size()<2)
    {
        m_reportedHealth.reset();
        m_healthParty.clear();
        return;
    }
    const auto percentage=CalculateHealthPercentage(PlayerCharacter::Get());
    if (!percentage) return;
    if (percentage==m_reportedHealth && members==m_healthParty) return;

    RequestPlayerHealthUpdate request{};
    request.Percentage = *percentage;

    if (m_transport.Send(request))
    {
        m_reportedHealth=percentage;
        m_healthParty=members;
    }
}
