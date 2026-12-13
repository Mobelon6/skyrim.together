#pragma once

#include <Events/PacketEvent.h>
#include <chrono>
#include <LumberSync.h>
#include <PairedSave.h>

struct World;
struct UpdateEvent;
struct PlayerJoinEvent;
struct PlayerLeaveEvent;
struct PartyInviteRequest;
struct PartyAcceptInviteRequest;
struct PartyLeaveRequest;
struct NotifyPartyInfo;
struct PartyCreateRequest;
struct PartyChangeLeaderRequest;
struct PartyKickRequest;
struct RequestPairedSave;

/**
 * @brief Manages every party in the server.
 */
struct PartyService
{
    struct Party
    {
        uint32_t LeaderPlayerId;
        Vector<Player*> Members;
        GameId CachedWeather{};
        GameId CachedWeatherCell{},CachedWeatherWorld{};
        // Actual ordinary stages observed in the current two-player pair.
        // Clear on membership change, retain across same-session ESS reload.
        Map<GameId, TiltedPhoques::Set<uint16_t>> QuestStages{};
        // Only actual native repeat runs registered in the current pair.
        // Empty targets mean not eligible; later events may resolve them.
        // Instance IDs are never compared across clients or saved to disk.
        struct NativeQuestRun
        {
            GameId Quest{};
            uint32_t PlayerId{};
            uint32_t Instance{};
            String Targets{};
        };
        Vector<NativeQuestRun> NativeQuestRuns{};
        struct RewardStage
        {
            GameId Quest{},Item{};
            uint16_t Stage{};
            uint32_t Token{},Source{},Peer{},Recipient{};
            uint8_t Ready{};
            std::chrono::steady_clock::time_point Deadline{};
        };
        Vector<RewardStage> RewardStages{};
        uint32_t NextRewardToken{};
        LumberSync::Pool Lumber{};
        PairedSave::Round Save{};
        uint64_t NextSave{},LastSaveToken{};
        uint32_t SaveMinutes{};
        bool SaveRetried{};
        uint32_t SelectedQuickInitiator{}; // current duo only, zero = unique local host
    };

    PartyService(World& aWorld, entt::dispatcher& aDispatcher) noexcept;
    ~PartyService() noexcept = default;

    TP_NOCOPYMOVE(PartyService);

    const Party* GetById(uint32_t aId) const noexcept;
    bool IsPlayerInParty(Player* const apPlayer) const noexcept;
    bool IsPlayerLeader(const Player* const apPlayer) const noexcept;
    Party* GetPlayerParty(Player* const apPlayer) noexcept;
    void ResetPlayerWorld(Player& player) noexcept;
    void RefreshPlayer(Player& player) noexcept;

protected:
    void OnUpdate(const UpdateEvent& acEvent) noexcept;
    void OnPlayerJoin(const PlayerJoinEvent& acEvent) noexcept;
    void OnPlayerLeave(const PlayerLeaveEvent& acEvent) noexcept;
    void OnPartyInvite(const PacketEvent<PartyInviteRequest>& acPacket) noexcept;
    void OnPartyAcceptInvite(const PacketEvent<PartyAcceptInviteRequest>& acPacket) noexcept;
    void OnPartyLeave(const PacketEvent<PartyLeaveRequest>& acPacket) noexcept;
    void OnPartyCreate(const PacketEvent<PartyCreateRequest>& acPacket) noexcept;
    void OnPartyChangeLeader(const PacketEvent<PartyChangeLeaderRequest>& acPacket) noexcept;
    void OnPartyKick(const PacketEvent<PartyKickRequest>& acPacket) noexcept;
    void OnPairedSave(const PacketEvent<RequestPairedSave>&) noexcept;
    void UpdatePairedSave(Party&,uint64_t now) noexcept;
    void SendPairedSave(Party&,PairedSave::Phase) noexcept;
    void RemovePlayerFromParty(Player* apPlayer) noexcept;

    void BroadcastPlayerList(Player* apPlayer = nullptr) const noexcept;
    void BroadcastPartyInfo(uint32_t aPartyId) const noexcept;

private:
    World& m_world;

    TiltedPhoques::Map<uint32_t, Party> m_parties;
    uint32_t m_nextId{0};
    uint64_t m_nextInvitationExpire{0};
    uint64_t m_nextLocatorUpdate{};

    entt::scoped_connection m_updateEvent;
    entt::scoped_connection m_playerJoinConnection;
    entt::scoped_connection m_playerLeaveConnection;
    entt::scoped_connection m_partyInviteConnection;
    entt::scoped_connection m_partyAcceptInviteConnection;
    entt::scoped_connection m_partyLeaveConnection;
    entt::scoped_connection m_partyCreateConnection;
    entt::scoped_connection m_partyChangeLeaderConnection;
    entt::scoped_connection m_partyKickConnection,m_pairedSaveConnection;

    void SendPartyJoinedEvent(Party& aParty, Player* aPlayer) noexcept;
};
