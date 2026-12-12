#pragma once

#include <optional>
#include <Messages/ShiftGridCellRequest.h>
#include <Events/CellChangeEvent.h>

struct World;
struct PlayerCharacter;
struct TransportService;

struct UpdateEvent;
struct ConnectedEvent;
struct DisconnectedEvent;
struct ServerSettings;
struct GridCellChangeEvent;
struct CellChangeEvent;
struct PlayerDialogueEvent;
struct PlayerLevelEvent;
struct PartyJoinedEvent;
struct PartyLeftEvent;

struct NotifyPlayerRespawn;

/**
 * @brief Handles logic related to the local player.
 */
struct PlayerService
{
    PlayerService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept;
    ~PlayerService() noexcept = default;

    TP_NOCOPYMOVE(PlayerService);
    // Invoked only after a real native health effect via the game-thread runner.
    void ObserveNativeRescueHeal() noexcept;
    void RequestRescueReturn() noexcept;

protected:
    void OnUpdate(const UpdateEvent& acEvent) noexcept;
    void OnConnected(const ConnectedEvent& acEvent) noexcept;
    void OnDisconnected(const DisconnectedEvent& acEvent) noexcept;
    void OnServerSettingsReceived(const ServerSettings& acSettings) noexcept;
    void OnNotifyPlayerRespawn(const NotifyPlayerRespawn& acMessage) const noexcept;
    void OnGridCellChangeEvent(const GridCellChangeEvent& acEvent) noexcept;
    void OnCellChangeEvent(const CellChangeEvent& acEvent) noexcept;
    void OnPlayerDialogueEvent(const PlayerDialogueEvent& acEvent) const noexcept;
    void OnPlayerLevelEvent(const PlayerLevelEvent& acEvent) noexcept;
    void OnPartyJoinedEvent(const PartyJoinedEvent& acEvent) noexcept;
    void OnPartyLeftEvent(const PartyLeftEvent& acEvent) noexcept;

private:
    /**
     * @brief Run the respawn timer, and if it hits 0, respawn the player.
     */
    void RunRespawnUpdates() noexcept;
    mutable uint32_t m_rescueBlocker{};
    bool InRescueCombat(PlayerCharacter&) const noexcept;
    bool RiseFromBleedout(PlayerCharacter&,float health) noexcept;
    bool InPlaceRescue(PlayerCharacter&) noexcept;
    void FinishRescue() noexcept;
    void ShowRescueReturn(bool visible) noexcept;
    bool CanReturnToEntrance(PlayerCharacter&) const noexcept;
    static float RescueMaxHealth(const PlayerCharacter&) noexcept;
    void RunPostDeathUpdates() noexcept;
    /**
     * @brief Make sure difficulty doesn't get changed while connected
     */
    void RunDifficultyUpdates() noexcept;
    void RunLevelUpdates() noexcept;
    void RunBeastFormDetection() noexcept;
    bool SendCell(const CellChangeEvent& cell) noexcept;
    void RetryLocation() noexcept;
    std::optional<ShiftGridCellRequest> m_pendingGrid;
    std::optional<CellChangeEvent> m_pendingCell;
    std::chrono::steady_clock::time_point m_locationRetry{};
    void ReportLevel() noexcept;
    void ResetPlayerObservations() noexcept;

    void ToggleDeathSystem(bool aSet) noexcept;

    World& m_world;
    entt::dispatcher& m_dispatcher;
    TransportService& m_transport;

    std::chrono::steady_clock::time_point m_respawnDeadline;
    int32_t m_serverDifficulty = 6;
    int32_t m_previousDifficulty = 6;
    std::optional<float> m_previousGreetDistance;

    bool m_isDeathSystemEnabled = false;
    std::optional<bool> m_pendingDeathMode;
    bool m_respawnTimerStarted=false;
    bool m_rescueActive{},m_rescueHeal{},m_rescueReturn{},m_returnNotified{},m_nativeBrawl{};
    std::chrono::steady_clock::time_point m_peaceSince{};
    uint32_t m_entryCell{};
    float m_entryX{},m_entryY{},m_entryZ{};

    bool m_knockdownStart = false;
    std::chrono::steady_clock::time_point m_knockdownDeadline;

    bool m_godmodeStart = false;
    std::chrono::steady_clock::time_point m_godmodeDeadline;

    std::optional<uint16_t> m_reportedLevel;
    uint32_t m_lastRaceFormId{};
    std::chrono::steady_clock::time_point m_levelPoll{},m_racePoll{};

    uint32_t m_cachedMainSpellId = 0;
    uint32_t m_cachedSecondarySpellId = 0;
    uint32_t m_cachedPowerId = 0;

    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_connectedConnection;
    entt::scoped_connection m_disconnectedConnection;
    entt::scoped_connection m_settingsConnection;
    entt::scoped_connection m_notifyRespawnConnection;
    entt::scoped_connection m_gridCellChangeConnection;
    entt::scoped_connection m_cellChangeConnection;
    entt::scoped_connection m_playerDialogueConnection;
    entt::scoped_connection m_playerLevelConnection;
    entt::scoped_connection m_partyJoinedConnection;
    entt::scoped_connection m_partyLeftConnection;
};
