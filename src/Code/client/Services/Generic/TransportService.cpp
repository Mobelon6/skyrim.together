#include <DiagnosticSession.h>

#include <Services/TransportService.h>
#include <Services/CalendarService.h>

#include <Events/ConnectedEvent.h>
#include <Events/ConnectionErrorEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/UpdateEvent.h>

#include <Games/References.h>
#include <Games/TES.h>
#include <Forms/TESWorldSpace.h>
#include <Forms/TESObjectCELL.h>

#include <TimeManager.h>

#include <Forms/TESNPC.h>
#include <TiltedOnlinePCH.h>
#include <World.h>
#include <Services/OverlayService.h>
#include <OverlayApp.hpp>
#include <Games/Skyrim/Interface/UI.h>
#include <PlayerCharacter.h>

#include <Messages/AuthenticationRequest.h>
#include <Messages/ServerMessageFactory.h>
#include <Messages/NotifySettingsChange.h>
#include <Messages/RequestWorldReload.h>
#include <Messages/NotifyWorldReload.h>
#include <Utils.h>
#include <Services/McmGameplaySettings.h>
#include <Packet.hpp>
#include <steam/isteamnetworkingutils.h>

#include <ScriptExtender.h>
#include <Services/DiscordService.h>

// #include <imgui_internal.h>

static constexpr wchar_t kMO2DllName[] = L"usvfs_x64.dll";

using TiltedPhoques::Packet;

TransportService::TransportService(World& aWorld, entt::dispatcher& aDispatcher) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
{
    m_updateConnection = m_dispatcher.sink<UpdateEvent>().connect<&TransportService::HandleUpdate>(this);
    m_settingsChangeConnection = m_dispatcher.sink<NotifySettingsChange>().connect<&TransportService::HandleNotifySettingsChange>(this);
    m_connectedConnection = m_dispatcher.sink<ConnectedEvent>().connect<&TransportService::HandleConnected>(this);
    m_disconnectedConnection = m_dispatcher.sink<DisconnectedEvent>().connect<&TransportService::HandleDisconnected>(this);

    m_connected = false;

    auto handlerGenerator = [this](auto& x)
    {
        using T = typename std::remove_reference_t<decltype(x)>::Type;

        m_messageHandlers[T::Opcode] = [this](UniquePtr<ServerMessage>& apMessage)
        {
            const auto pRealMessage = TiltedPhoques::CastUnique<T>(std::move(apMessage));
            m_dispatcher.trigger(*pRealMessage);
        };

        return false;
    };

    ServerMessageFactory::Visit(handlerGenerator);

    // Override authentication response
    m_messageHandlers[AuthenticationResponse::Opcode] = [this](UniquePtr<ServerMessage>& apMessage)
    {
        const auto pRealMessage = TiltedPhoques::CastUnique<AuthenticationResponse>(std::move(apMessage));
        HandleAuthenticationResponse(*pRealMessage);
    };
}

namespace
{
bool TitleOpen()
{
    auto* ui=UI::Get();
    static const BSFixedString title("Main Menu");
    return ui && ui->GetMenuOpen(title);
}
bool ReadyToConnect()
{
    auto* ui=UI::Get();
    static const BSFixedString loading("Loading Menu");
    if (!ui || TitleOpen() || ui->GetMenuOpen(loading)) return false;
    auto* player=PlayerCharacter::Get();
    return player && player->parentCell && player->GetNiNode();
}
}

bool TransportService::ConnectWorld(const std::string& endpoint,const std::string& password) noexcept
{
    if (m_connectionRequested || Client::IsConnected()) return false;
    if (AtTitle() || !ReadyToConnect())
    {
        if (auto* overlay=m_world.GetOverlayService().GetOverlayApp()) overlay->ExecuteAsync("disconnect");
        return false;
    }
    SetServerPassword(password);
    m_connectionRequested=true;
    if (Client::Connect(endpoint)) return true;
    OnDisconnected(kLocalProblem);
    return false;
}
void TransportService::CloseWorld(bool aWorldReplaced) noexcept
{
    m_worldReplaced=aWorldReplaced;
    m_connectionRequested=false;
    m_serverPassword.clear();
    Client::Close(); // cancels pending DNS as well as an established socket
    m_worldReplaced=false;
    m_reloadPending.store(false,std::memory_order_release);
    m_reloadSent=false;
}
void TransportService::SuspendForSaveLoad() noexcept
{
    m_title.store(true,std::memory_order_release);
    m_world.GetRunner().SuspendWorld();
    m_reloadPending.store(m_connected.load(std::memory_order_acquire),std::memory_order_release);
}

void TransportService::ResetForSaveLoad(bool worldReplaced) noexcept
{
    if(!m_connected)
    {
        if(HasWorldSession()||Client::IsConnected())CloseWorld(worldReplaced);
        return;
    }
    // Main-thread teardown of old local tracking; no socket close, no
    // authentication, no resetting party or server session identity.
    if(++m_reloadToken==0)++m_reloadToken;
    m_reloadSent=false;
    McmGameplaySettings::Reset(); // local world is suspended; fresh values follow reload acknowledgement
    m_dispatcher.trigger(DisconnectedEvent(worldReplaced,true));
}

bool TransportService::PrepareWorldFrame() noexcept
{
    if(m_world.IsWorldResetPending()) return false;
    const bool title=TitleOpen();
    if (title)
    {
        const bool wasTitle=m_title.exchange(true,std::memory_order_acq_rel);
        if (!wasTitle || m_reloadPending.load(std::memory_order_acquire))
        {
            m_world.GetRunner().SuspendWorld();
            spdlog::info("STM world boundary: entering main menu, invalidating queued work");
            CloseWorld(true); // old form IDs may already belong to another world
        }
        return false;
    }
    if (AtTitle())
    {
        // Do not resume queued work during the new game's initial loading.
        if (!ReadyToConnect()) return false;
        if(m_reloadPending.load(std::memory_order_acquire))
        {
            // The native load is already complete. Ordinary Skyrim gameplay
            // is not blocked; only stale network events are held off until
            // the server releases the old character and acknowledges.
            const auto now=std::chrono::steady_clock::now();
            if(!m_reloadSent)
            {
                RequestWorldReload request;request.Token=m_reloadToken;
                m_reloadSent=Send(request);
                RuntimeDiagnostics::RecordLazy("world_reload_request",[&]{return "player="+std::to_string(m_localPlayerId)+" token="+std::to_string(request.Token)+" sent="+std::to_string(m_reloadSent);});
                m_reloadDeadline=now+std::chrono::seconds(10);
                if(!m_reloadSent)
                {
                    Utils::ShowHudMessage("Не удалось восстановить сетевую привязку после загрузки.");
                    CloseWorld(true); // the old native world is no longer safe
                }
            }
            else if(now>=m_reloadDeadline)
            {
                RuntimeDiagnostics::RecordLazy("world_reload_timeout",[&]{return "player="+std::to_string(m_localPlayerId)+" token="+std::to_string(m_reloadToken);});
                Utils::ShowHudMessage("Сервер не подтвердил загрузку мира. Соединение завершено.");
                CloseWorld(true); // discard old bindings, not new-world actors
            }
            return false;
        }
        m_world.GetRunner().ResumeWorld();
        m_title.store(false,std::memory_order_release);
        spdlog::info("STM world boundary: gameplay world ready");
    }
    return true;
}

bool TransportService::Send(const ClientMessage& acMessage, const TiltedPhoques::EPacketFlags aPacketFlags) const noexcept
{
    static thread_local ScratchAllocator s_allocator(1 << 18);

    struct ScopedReset
    {
        ~ScopedReset() { s_allocator.Reset(); }
    } allocatorGuard;

    const bool reload=m_reloadPending.load(std::memory_order_acquire)&&acMessage.GetOpcode()==RequestWorldReload::Opcode;
    if ((!AtTitle()||reload) && Client::IsConnected() && (m_connected || acMessage.GetOpcode()==AuthenticationRequest::Opcode))
    {
        ScopedAllocator _{s_allocator};

        Buffer buffer(1 << 16);
        Buffer::Writer writer(&buffer);
        writer.WriteBits(0, 8); // Write first byte as packet needs it

        acMessage.Serialize(writer);
        TiltedPhoques::PacketView packet(reinterpret_cast<char*>(buffer.GetWriteData()), writer.Size());

        return Client::Send(&packet, aPacketFlags);
    }

    return false;
}

void TransportService::OnConsume(const void* apData, uint32_t aSize)
{
    if (!m_connectionRequested) return;
    const auto ticket=m_world.GetRunner().WorldTicket();
    ServerMessageFactory factory;
    TiltedPhoques::ViewBuffer buf((uint8_t*)apData, aSize);
    Buffer::Reader reader(&buf);

    auto pMessage = factory.Extract(reader);
    if (!pMessage)
    {
        spdlog::error("Couldn't parse packet from server");
        return;
    }

    const auto opcode=pMessage->GetOpcode();
    if (!m_connectionRequested || (!m_connected && opcode!=AuthenticationResponse::Opcode)) return;

    // Dictionary messages are scoped to the authenticated connection, not
    // the loaded ESS. Do not lose one while the load gate is being closed.
    if(opcode==StringCacheUpdate::Opcode)
    {
        m_messageHandlers[opcode](pMessage);
        return;
    }

    // A loader may suspend the world while a packet is being decoded.
    // Recheck the live gate, not a pre-decode snapshot of reloadPending.
    if(m_world.IsWorldResetPending() || ticket!=m_world.GetRunner().WorldTicket()) return;
    if(opcode==NotifyWorldReload::Opcode)
    {
        auto message=TiltedPhoques::CastUnique<NotifyWorldReload>(std::move(pMessage));
        HandleWorldReload(*message);
        return;
    }
    if(AtTitle() || m_reloadPending.load(std::memory_order_acquire) ||
        !m_world.GetRunner().AllowsWorldTicket(ticket)) return;
    m_messageHandlers[opcode](pMessage);
}

void TransportService::OnConnected()
{
    if (!m_connectionRequested || AtTitle() || !ReadyToConnect())
    {
        CloseWorld();
        return;
    }
    AuthenticationRequest request{};
    request.Version = BUILD_COMMIT;
    request.SKSEActive = IsScriptExtenderLoaded();
    request.MO2Active = GetModuleHandleW(kMO2DllName);

    request.Token = m_serverPassword;
    m_serverPassword = "";

    PlayerCharacter* pPlayer = PlayerCharacter::Get();

    if (!pPlayer || !pPlayer->parentCell) { CloseWorld(); return; }
    // null if discord is not active
    // TODO: think about user opt out
    request.DiscordId = m_world.ctx().at<DiscordService>().GetUser().id;
    auto* pNpc = Cast<TESNPC>(pPlayer->baseForm);
    const char* name = pNpc ? pNpc->fullName.value.AsAscii() : nullptr;
    request.Username = name && *name ? name : "Some dragon boi";

    auto* const cpModManager = ModManager::Get();

    if (!cpModManager) { CloseWorld(); return; }
    for (auto* pMod : cpModManager->mods)
    {
        if (!pMod || !pMod->IsLoaded())
            continue;

        auto& entry = request.UserMods.ModList.emplace_back();
        entry.Id = pMod->GetId();
        entry.IsLite = pMod->IsLite();
        entry.Filename = pMod->filename;
    }

    auto& modSystem = m_world.GetModSystem();
    if (pPlayer->GetWorldSpace())
        modSystem.GetServerModId(pPlayer->GetWorldSpace()->formID, request.WorldSpaceId);

    modSystem.GetServerModId(pPlayer->parentCell->formID, request.CellId);

    request.Level = pPlayer->GetLevel();

    // Day zero is an unavailable sample. The server already ignores invalid
    // dates on join and returns its current clock without blocking play.
    if (!CalendarService::ReadPlayerClock(request.PlayerTime)) request.PlayerTime.Day=0;
    if (!Send(request))
    {
        spdlog::warn("STM: authentication request was not queued");
        CloseWorld();
    }
}

void TransportService::OnDisconnected(EDisconnectReason aReason)
{
    const bool authenticated=m_connected;
    const bool requested=m_connectionRequested;
    const bool reloading=m_reloadPending.exchange(false,std::memory_order_acq_rel);
    m_reloadSent=false;
    m_connected = false;
    m_connectionRequested=false;
    m_serverPassword.clear();
    m_world.GetRunner().InvalidateWorld();
    McmGameplaySettings::Reset();

    spdlog::warn("Disconnected from server {} (authenticated={})", aReason, authenticated);

    if (authenticated)
    {
        m_dispatcher.trigger(DisconnectedEvent(m_worldReplaced||reloading));
        m_world.MarkTrackingReset();
        return;
    }

    // No game session was established. Do not restore player settings, delete
    // actors, or apply party/quest cleanup for a failed connection attempt.
    m_localPlayerId=0;
    if (auto* overlay=m_world.GetOverlayService().GetOverlayApp())
    {
        overlay->ExecuteAsync("disconnect");
        if (requested && aReason!=kAborted && !AtTitle())
        {
            ConnectionErrorEvent error{};
            error.ErrorDetail="{\"error\": \"no_reason\"}";
            m_dispatcher.trigger(error);
        }
    }
}

void TransportService::OnUpdate()
{
}

double TransportService::GetMessageReceiveTime() const noexcept
{
    return static_cast<double>(GetCurrentMessageReceiveTime()) / 1000.0;
}

void TransportService::HandleUpdate(const UpdateEvent& acEvent) noexcept
{
    // Taken before polling, so that every message that arrived before this time gets handled by this update
    m_lastPollTime = static_cast<double>(SteamNetworkingUtils()->GetLocalTimestamp()) / 1000.0;

    if (!AtTitle()) Update();
}

void TransportService::HandleConnected(const ConnectedEvent& acEvent) noexcept
{
    m_localPlayerId = acEvent.PlayerId;
}

void TransportService::HandleDisconnected(const DisconnectedEvent& acEvent) noexcept
{
    if(!acEvent.KeepSession)m_localPlayerId = NULL;
}

void TransportService::HandleAuthenticationResponse(const AuthenticationResponse& acMessage) noexcept
{
    using AR = AuthenticationResponse::ResponseType;
    if (acMessage.Type == AR::kAccepted)
    {
        if (m_connected) return; // ignore duplicate authentication replies
        if (!m_connectionRequested || AtTitle() || !ReadyToConnect())
        { CloseWorld(); return; }
        m_connected = true;

        m_world.SetServerSettings(acMessage.Settings);

        m_dispatcher.trigger(acMessage.UserMods);
        m_dispatcher.trigger(acMessage.Settings);
        m_dispatcher.trigger(ConnectedEvent(acMessage.PlayerId));
        McmGameplaySettings::Publish(acMessage.Settings);
        return; // quit the function here.
    }

    // error finding

    TiltedPhoques::String ErrorInfo;

    ErrorInfo = "{";

    switch (acMessage.Type)
    {
    case AR::kWrongVersion:
        ErrorInfo += "\"error\": \"wrong_version\", \"data\": {";
        ErrorInfo += fmt::format("\"expectedVersion\": \"{}\", \"version\": \"{}\"", acMessage.Version, BUILD_COMMIT);
        ErrorInfo += "}";
        break;
    case AR::kModsMismatch:
    {
        ErrorInfo += "\"error\": \"mods_mismatch\", \"data\": {\"mods\": [";
        bool first = true;
        for (const auto& m : acMessage.UserMods.ModList)
        {
            if (!first)
                ErrorInfo += ",";
            ErrorInfo += fmt::format("[\"{}\",\"{}\"]", m.Filename.c_str(), m.Id);
            first = false;
        }
        ErrorInfo += "]}";
        break;
    }
    case AR::kClientModsDisallowed:
    {
        ErrorInfo += "\"error\": \"client_mods_disallowed\", \"data\": { \"mods\": [";
        if (acMessage.SKSEActive)
            ErrorInfo += "\"SKSE\"";
        if (acMessage.MO2Active)
            if (acMessage.SKSEActive)
                ErrorInfo += ",";
        ErrorInfo += "\"MO2\"";
        ErrorInfo += "]}";
        break;
    }
    case AR::kWrongPassword:
    {
        ErrorInfo += "\"error\": \"wrong_password\"";
        break;
    }
    case AR::kServerFull:
    {
        ErrorInfo += "\"error\": \"server_full\"";
        break;
    }
    default: ErrorInfo += "\"error\": \"no_reason\""; break;
    }

    ErrorInfo += "}";

    ConnectionErrorEvent errorEvent;
    if (!ErrorInfo.empty())
    {
        spdlog::error(ErrorInfo.c_str());
        errorEvent.ErrorDetail = std::move(ErrorInfo);
    }

    m_dispatcher.trigger(errorEvent);
    CloseWorld();
}

void TransportService::HandleNotifySettingsChange(const NotifySettingsChange& acMessage) noexcept
{
    m_world.SetServerSettings(acMessage.Settings);
    m_dispatcher.trigger(acMessage.Settings);
    McmGameplaySettings::Publish(acMessage.Settings);
}

void TransportService::HandleWorldReload(const NotifyWorldReload& message) noexcept
{
    if(!m_connected||!m_reloadPending.load(std::memory_order_acquire)||!m_reloadSent||
        !message.Token||message.Token!=m_reloadToken||m_world.IsWorldResetPending())return;
    RuntimeDiagnostics::RecordLazy("world_reload_ack",[&]{return "player="+std::to_string(m_localPlayerId)+" token="+std::to_string(message.Token);});
    if(!ReadyToConnect())
    {
        // A cell transition can begin between request and reply. The
        // server has already consumed this token and will send refreshed
        // world data immediately after the reply. Keep the barrier closed;
        // request fresh state when the native world is ready again.
        if(++m_reloadToken==0)++m_reloadToken;
        m_reloadSent=false;
        return;
    }
    m_reloadSent=false;
    m_reloadPending.store(false,std::memory_order_release);
    m_world.GetRunner().ResumeWorld();
    m_title.store(false,std::memory_order_release);
    // Reuse the native discovery/registration path, not authentication.
    m_dispatcher.trigger(ConnectedEvent(m_localPlayerId,true));
    RuntimeDiagnostics::RecordLazy("world_reload_ready",[&]{return "player="+std::to_string(m_localPlayerId)+" token="+std::to_string(message.Token);});
    spdlog::info("STM world reloaded on existing server session {}",m_localPlayerId);
}
