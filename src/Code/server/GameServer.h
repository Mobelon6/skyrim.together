#pragma once

#include <Messages/AuthenticationRequest.h>
#include <Messages/Message.h>
#include <World.h>
#include <map>
#include <DiagnosticTransfer.h>
#include <memory>
struct RequestDiagnosticCapture;
struct RequestDiagnosticTransfer;
namespace RuntimeDiagnostics {struct TransferReadJob;}

using TiltedPhoques::ConnectionId_t;
using TiltedPhoques::Server;
using TiltedPhoques::String;

struct AuthenticationRequest;
struct Player;
struct PartyComponent;
struct ServerSettings;

namespace Resources
{
struct ResourceCollection;
}

namespace Console
{
class ConsoleRegistry;
}

struct GameServer final : Server
{
    // TODO: eventually refactor this.
    struct Info
    {
        String name;
        String desc;
        String icon_url;
        String tagList;
        uint16_t tick_rate;
    };

    GameServer(Console::ConsoleRegistry& aConsole) noexcept;
    virtual ~GameServer();

    TP_NOCOPYMOVE(GameServer);

    static GameServer* Get() noexcept;

    void Initialize();
    void Kill();

    bool CheckMoPo();
    void BindMessageHandlers();
    void BindServerCommands();

    void UpdateInfo();
    void UpdateTimeScale();
    void UpdateSettings();
    uint32_t GetPeriodicSaveMinutes() const noexcept;
    bool PairQuickSavesEnabled() const noexcept;
    bool IsLocalSaveHost(ConnectionId_t connection) const noexcept;
    void FillQuickSaveSettings(ServerSettings& settings,ConnectionId_t connection) const noexcept;
    void SendGameplaySettings(ConnectionId_t connection) const;
    void ResetPlayerWorld(Player& player,uint64_t token);
    void ReleasePlayerActors(Player& player);

    // Packet dispatching
    bool Send(ConnectionId_t aConnectionId, const ServerMessage& acServerMessage, TiltedPhoques::EPacketFlags aPacketFlags = TiltedPhoques::kReliable) const;
    void SendToLoaded(const ServerMessage& acServerMessage) const;
    void SendToPlayers(const ServerMessage& acServerMessage, const Player* apExcludeSender = nullptr) const;
    bool SendToPlayersInRange(const ServerMessage& acServerMessage, const entt::entity acOrigin, const Player* apExcludeSender = nullptr) const;
    void SendToParty(const ServerMessage& acServerMessage, const PartyComponent& acPartyComponent, const Player* apExcludeSender = nullptr) const;
    void SendToPartyInRange(const ServerMessage& acServerMessage, const PartyComponent& acPartyComponent, const entt::entity acOrigin, const Player* apExcludeSender = nullptr) const;

    const Info& GetInfo() const noexcept { return m_info; }

    bool IsRunning() const noexcept { return !m_requestStop; }
    bool IsPasswordProtected() const noexcept { return m_isPasswordProtected; }
    [[nodiscard]] bool IsPublicServer() const noexcept;
    [[nodiscard]] bool AllowsAutoPartyJoin() const noexcept;

    struct Uptime
    {
        int weeks;
        int days;
        int hours;
        int minutes;
    };
    Uptime GetUptime() const noexcept;

    World& GetWorld() const noexcept { return *m_pWorld; }

    [[nodiscard]] const TiltedPhoques::Set<ConnectionId_t>& GetAdminSessions() const noexcept { return m_adminSessions; }

    void AddAdminSession(ConnectionId_t acSession) noexcept { m_adminSessions.insert(acSession); SendGameplaySettings(acSession); }

    void RemoveAdminSession(ConnectionId_t acSession) noexcept { m_adminSessions.erase(acSession); SendGameplaySettings(acSession); }

    Player* GetAdminByUsername(const String& acUsername) const noexcept;
    Player const* GetAdminByUsername(const String& acUsername) noexcept;

protected:
    bool ValidateAuthParams(ConnectionId_t aConnectionId, const UniquePtr<AuthenticationRequest>& acRequest);
    void HandleAuthenticationRequest(ConnectionId_t aConnectionId, const UniquePtr<AuthenticationRequest>& acRequest);

    // Implement TiltedPhoques::Server
    void OnUpdate() override;
    void OnConsume(const void* apData, uint32_t aSize, ConnectionId_t aConnectionId) override;
    void OnConnection(ConnectionId_t aHandle) override;
    void OnDisconnection(ConnectionId_t aConnectionId, EDisconnectReason aReason) override;

private:
    void UpdateTitle() const;
    void HandleDiagnosticCapture(const RequestDiagnosticCapture&,ConnectionId_t);
    void LeaveDiagnosticCapture(ConnectionId_t) noexcept;
    struct DiagnosticParticipant {uint64_t Local{};uint32_t Player{};};
    std::map<ConnectionId_t,DiagnosticParticipant> m_diagnosticClients;
    DiagnosticTransfer::Cohort<ConnectionId_t> m_diagnosticCohort;
    DiagnosticTransfer::Flow m_diagnosticFlow;
    uint64_t m_diagnosticArchived{};
    std::shared_ptr<RuntimeDiagnostics::TransferReadJob> m_diagnosticRead;
    std::chrono::steady_clock::time_point m_diagnosticDeadline{};
    bool m_diagnosticReady{};
    void HandleDiagnosticTransfer(const RequestDiagnosticTransfer&,ConnectionId_t);
    void UpdateDiagnosticTransfer() noexcept;
    void EndDiagnosticTransfer(bool success) noexcept;
    bool DiagnosticPairConnected() const noexcept;
    String SanitizeUsername(const String& acUsername) const noexcept;

private:
    std::chrono::high_resolution_clock::time_point m_startTime;
    std::chrono::high_resolution_clock::time_point m_lastFrameTime;
    std::function<void(UniquePtr<ClientMessage>&, ConnectionId_t)> m_messageHandlers[kClientOpcodeMax];

    bool m_isPasswordProtected{};

    Info m_info{};
    UniquePtr<Resources::ResourceCollection> m_pResources;
    Console::ConsoleRegistry& m_commands;

    TiltedPhoques::Set<ConnectionId_t> m_adminSessions;
    TiltedPhoques::Map<ConnectionId_t, entt::entity> m_connectionToEntity;

    UniquePtr<World> m_pWorld;

    bool m_requestStop;

    static inline GameServer* s_pInstance = nullptr;
};
