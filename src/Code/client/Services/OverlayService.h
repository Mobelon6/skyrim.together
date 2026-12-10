#pragma once
#include <DiagnosticPlan.h>

#include <include/internal/cef_ptr.h>
#include <Games/Primitives.h>
#include <mutex>
#include <chrono>
#include <Structs/GameId.h>
#include <Messages/NotifyPartyTravel.h>
#include <Games/Events.h>
#include <optional>
#include <atomic>

namespace TiltedPhoques
{
struct OverlayApp;
}

struct OverlayClient;
struct ActivateEvent;
struct RenderSystemD3D11;
struct D3D11RenderProvider;
struct FormIdComponent;
struct World;
struct Actor;
struct UpdateEvent;
struct ConnectedEvent;
struct DisconnectedEvent;
struct TransportService;
struct NotifyChatMessageBroadcast;
struct NotifyPlayerList;
struct NotifyPlayerJoined;
struct NotifyPlayerLeft;
struct NotifyPlayerDialogue;
struct ConnectionErrorEvent;
struct NotifyPlayerLevel;
struct NotifyPlayerCellChanged;
struct NotifyTeleport;
struct NotifyPlayerHealthUpdate;
struct NotifyDiagnosticCapture;
struct NotifyDiagnosticTransfer;
enum ChatMessageTypes;
struct PartyJoinedEvent;
struct PartyLeftEvent;

using TiltedPhoques::OverlayApp;

/**
 * @brief Controls the UI from the client.
 */
struct OverlayService : BSTEventSink<TESFastTravelEndEvent>
{
    OverlayService(World& aWorld, TransportService& transport, entt::dispatcher& aDispatcher);
    ~OverlayService() noexcept;

    TP_NOCOPYMOVE(OverlayService);

    void Create(RenderSystemD3D11* apRenderSystem) noexcept;

    void Render() noexcept;
    void Reset() const noexcept;
    void Reload() noexcept;

    void Initialize() noexcept;

    void SetActive(bool aActive) noexcept;
    [[nodiscard]] bool GetActive() const noexcept;

    void SetInGame(bool aInGame) noexcept;
    [[nodiscard]] bool GetInGame() const noexcept;

    void SetVersion(const std::string& acVersion);

    OverlayApp* GetOverlayApp() const noexcept { return m_pOverlay.get(); }

    void SendSystemMessage(const std::string& acMessage);

    void SetPlayerHealthPercentage(uint32_t aFormId) const noexcept;
    void AnswerCarriage(uint32_t rider,uint32_t trip,bool yes) noexcept;
    void ConfirmMarkerTravel() noexcept;
    void ClearCarriage() noexcept;
    void DiagnosticsAction(int action,const std::string& note={}) noexcept;

protected:
    void OnUpdate(const UpdateEvent&) noexcept;
    void OnConnectedEvent(const ConnectedEvent&) noexcept;
    void OnDisconnectedEvent(const DisconnectedEvent&) noexcept;
    void OnWaitingFor3DRemoved(entt::registry& aRegistry, entt::entity aEntity) const noexcept;
    void OnPlayerComponentRemoved(entt::registry& aRegistry, entt::entity aEntity) const noexcept;
    void OnConnectionError(const ConnectionErrorEvent& acConnectedEvent) const noexcept;
    void OnChatMessageReceived(const NotifyChatMessageBroadcast&) noexcept;
    void OnPlayerDialogue(const NotifyPlayerDialogue&) noexcept;
    void OnPlayerJoined(const NotifyPlayerJoined&) noexcept;
    void OnPlayerLeft(const NotifyPlayerLeft&) noexcept;
    void OnPlayerLevel(const NotifyPlayerLevel&) noexcept;
    void OnPlayerCellChanged(const NotifyPlayerCellChanged& acMessage) noexcept;
    void OnNotifyTeleport(const NotifyTeleport& acMessage) noexcept;
    void OnNotifyPlayerHealthUpdate(const NotifyPlayerHealthUpdate& acMessage) noexcept;
    void OnPartyJoinedEvent(const PartyJoinedEvent& acEvent) noexcept;
    void OnPartyLeftEvent(const PartyLeftEvent& acEvent) noexcept;

private:
    BSTEventResult OnEvent(const TESFastTravelEndEvent*,const EventDispatcher<TESFastTravelEndEvent>*) override;
    void OnBoardCarriage(const ActivateEvent&) noexcept;
    void OnTravelNotice(const NotifyPartyTravel&) noexcept;
    void UpdateCarriage() noexcept;
    void UpdateMapTravel() noexcept;
    void CloseTravelPrompt() noexcept;
    uint32_t m_tripCounter{}, m_boardedTrip{};
    std::atomic<uint32_t> m_mapTrip{}; // native fast-travel callback snapshots only this identity
    bool m_shareNpc{true}, m_shareMap{true}, m_mapConfirmed{}, m_mapWasOpen{};
    std::chrono::steady_clock::time_point m_mapExpires{}, m_mapRefresh{};
    glm::vec3 m_mapOrigin{};
    glm::vec3 m_departure{};
    std::chrono::steady_clock::time_point m_boardDeadline{}, m_offerDeadline{};
    std::optional<NotifyPartyTravel> m_offer;
    ::OverlayClient* m_gameOverlayClient{}; // owned by m_pOverlay
    bool m_promptOpen{}, m_ownsTravelOverlay{}, m_acceptedRide{};
    entt::scoped_connection m_boardConnection, m_noticeConnection;
    void RunDebugDataUpdates() noexcept;
    void UpdateDiagnostics() noexcept;
    void PublishDiagnosticsStatus() noexcept;
    void JoinDiagnosticCapture(uint32_t player) noexcept;
    void LeaveDiagnosticCapture() noexcept;
    void OnDiagnosticCapture(const NotifyDiagnosticCapture&) noexcept;
    void DiagnosticPlugins(const char* stage) noexcept;
    entt::scoped_connection m_diagnosticConnection,m_diagnosticTransferConnection;
    void OnDiagnosticTransfer(const NotifyDiagnosticTransfer&) noexcept;
    uint64_t m_diagnosticRequest{},m_diagnosticServer{},m_diagnosticAutoExport{};
    int m_diagnosticState{-1},m_diagnosticExportState{-1},m_diagnosticShareState{-1};
    RuntimeDiagnostics::GuidedPlan m_diagnosticPlan;
    void RunPlayerHealthUpdates() noexcept;
    std::optional<float> m_reportedHealth;
    Vector<uint32_t> m_healthParty;
    void UpdatePeerHud() noexcept;
    void DrawPeerHud() noexcept;
    void ClearPeerHud() noexcept;

    CefRefPtr<OverlayApp> m_pOverlay{nullptr};
    TiltedPhoques::UniquePtr<D3D11RenderProvider> m_pProvider;

    World& m_world;
    TransportService& m_transport;

    struct PeerHudFrame
    {
        bool Visible{};
        bool MarkerEnabled{true};
        NiPoint3 Head{};
        float DialogueAlpha{};
        String Reply{};
        String Location{}; // name-only fallback; not a projected marker
    };
    std::mutex m_peerHudMutex;
    PeerHudFrame m_peerHud{};
    struct PeerLocation {uint32_t Player{};GameId Cell{},World{};NiPoint3 Position{};std::chrono::steady_clock::time_point Received{};};
    PeerLocation m_peerLocation{}; // game thread only
    struct PeerRoute
    {
        uint32_t Player{},LocalCell{},LocalWorld{},TargetCell{},TargetWorld{},Door{};
        std::chrono::steady_clock::time_point Refresh{};
        String Location{};
    };
    PeerRoute m_peerRoute{}; // only the current resolved first doorway, no world graph
    entt::scoped_connection m_peerHudDrawConnection;
    bool m_active = false;
    bool m_inGame = false;

    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_connectedConnection;
    entt::scoped_connection m_disconnectedConnection;
    entt::scoped_connection m_connectionErrorConnection;
    entt::scoped_connection m_cellChangeEventConnection;
    entt::scoped_connection m_chatMessageConnection;
    entt::scoped_connection m_playerDialogueConnection;
    entt::scoped_connection m_playerJoinedConnection;
    entt::scoped_connection m_playerLeftConnection;
    entt::scoped_connection m_playerAddedConnection;
    entt::scoped_connection m_playerRemovedConnection;
    entt::scoped_connection m_playerLevelConnection;
    entt::scoped_connection m_cellChangedConnection;
    entt::scoped_connection m_teleportConnection;
    entt::scoped_connection m_playerHealthConnection;
    entt::scoped_connection m_partyJoinedConnection;
    entt::scoped_connection m_partyLeftConnection;
};
