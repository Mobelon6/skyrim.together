#pragma once

#include <Events/PacketEvent.h>
#include <Structs/ActorData.h>
#include <Structs/GameId.h>
#include <map>
#include <set>
#include <chrono>
#include <optional>
#include <Messages/RequestFollowerState.h>

struct UpdateEvent;
struct CharacterInteriorCellChangeEvent;
struct CharacterSpawnedEvent;
struct World;
struct AssignCharacterRequest;
struct AssignCharacterResponse;
struct CharacterSpawnRequest;
struct ClientReferencesMoveRequest;
struct RequestActionEvents;
struct RequestFactionsChanges;
struct GridCellCoords;
struct RequestOwnershipTransfer;
struct CharacterRemoveEvent;
struct CharacterExteriorCellChangeEvent;
struct RequestOwnershipClaim;
struct OwnershipTransferEvent;
struct MountRequest;
struct NewPackageRequest;
struct RequestRespawn;
struct SyncExperienceRequest;
struct DialogueRequest;
struct SubtitleRequest;
struct Player;
struct OwnerComponent;

/**
 * @brief Manages player and actor state.
 */
struct CharacterService
{
    CharacterService(World& aWorld, entt::dispatcher& aDispatcher) noexcept;
    ~CharacterService() noexcept = default;

    TP_NOCOPYMOVE(CharacterService);

    static void Serialize(World& aRegistry, entt::entity aEntity, CharacterSpawnRequest* apSpawnRequest) noexcept;
    bool PublishCorpseInventory(entt::entity,Player* origin=nullptr,Player* only=nullptr) const noexcept;
    void ForgetCharacterMessages(uint32_t player) const noexcept;
    void RefreshCorpseInventories(Player&) const noexcept;

protected:
    enum class OwnershipTransferReason : uint8_t
    {
        LeaderAssignment,
        LeaderClaim,
        NativeBrawl,
        NativeFollower,
        NativeGuard,
        Mount,
        Relinquish,
        OwnerUnavailable
    };

    void OnUpdate(const UpdateEvent& acEvent) const noexcept;
    void OnCharacterExteriorCellChange(const CharacterExteriorCellChangeEvent& acEvent) const noexcept;
    void OnCharacterInteriorCellChange(const CharacterInteriorCellChangeEvent& acEvent) const noexcept;
    void OnAssignCharacterRequest(const PacketEvent<AssignCharacterRequest>& acMessage) const noexcept;
    void OnOwnershipTransferRequest(const PacketEvent<RequestOwnershipTransfer>& acMessage) const noexcept;
    void OnOwnershipTransferEvent(const OwnershipTransferEvent& acEvent) const noexcept;
    void OnOwnershipClaimRequest(const PacketEvent<RequestOwnershipClaim>& acMessage) const noexcept;
    void OnCharacterRemoveEvent(const CharacterRemoveEvent& acEvent) const noexcept;
    void OnCharacterSpawned(const CharacterSpawnedEvent& acEvent) const noexcept;
    void OnReferencesMoveRequest(const PacketEvent<ClientReferencesMoveRequest>& acMessage) const noexcept;
    void OnActionEventsRequest(const PacketEvent<RequestActionEvents>& acMessage) const noexcept;
    void OnFactionsChanges(const PacketEvent<RequestFactionsChanges>& acMessage) const noexcept;
    void OnMountRequest(const PacketEvent<MountRequest>& acMessage) const noexcept;
    void OnNewPackageRequest(const PacketEvent<NewPackageRequest>& acMessage) const noexcept;
    void OnRequestRespawn(const PacketEvent<RequestRespawn>& acMessage) const noexcept;
    void OnSyncExperienceRequest(const PacketEvent<SyncExperienceRequest>& acMessage) const noexcept;
    void OnDialogueRequest(const PacketEvent<DialogueRequest>& acMessage) const noexcept;
    void OnFollowerState(const PacketEvent<RequestFollowerState>&) const noexcept;
    void BroadcastFollower(const GameId&,uint32_t owner,bool occupied) const noexcept;
    void UpdateFollowerRights() const noexcept;
    void OnSubtitleRequest(const PacketEvent<SubtitleRequest>& acMessage) const noexcept;

    void CreateCharacter(const PacketEvent<AssignCharacterRequest>& acMessage) const noexcept;
    struct TransientBinding { entt::entity Entity; uint32_t Cookie; };
    mutable std::map<std::pair<uint32_t,uint32_t>,TransientBinding> m_transientActors;
    struct PendingAssignment { uint32_t ServerId{}; bool Restored{}; std::optional<Inventory> InventoryFallback; };
    mutable std::map<std::pair<uint32_t,uint32_t>,PendingAssignment> m_pendingAssignments;
    mutable std::map<std::pair<uint32_t,uint32_t>,uint32_t> m_pendingOwnershipNotices;
    mutable std::chrono::steady_clock::time_point m_retryCharacters{};
    bool SendAssignment(Player&,const AssignCharacterResponse&,bool preserve) const noexcept;
    bool SendOwnerCorrection(Player&,entt::entity,const OwnerComponent&) const noexcept;
    void RetryCharacterMessages() const noexcept;
    void PopulateAssignmentResponse(entt::entity aEntity, AssignCharacterResponse& aResponse) const noexcept;
    static const char* GetOwnershipTransferReasonName(OwnershipTransferReason aReason) noexcept;
    bool CanClaimOwnership(Player* apPlayer, entt::entity aEntity, uint32_t aExpectedOwnershipEpoch, OwnershipTransferReason aReason) const noexcept;
    bool TransferOwnership(Player* apPlayer, entt::entity aEntity, OwnershipTransferReason aReason, bool aResetInvalidOwners = true) const noexcept;
    void TransferToNextOwner(entt::entity aEntity, OwnershipTransferReason aReason) const noexcept;
    ActorData BuildActorData(const entt::entity acEntity) const noexcept;

    void ProcessFactionsChanges() const noexcept;

private:
    World& m_world;
    // Only encountered placed actors with no live network entity.
    // Reuse the native lifetime/pick cache, retaining an inventory only
    // for a confirmed corpse. No NPC simulation or persistent history.
    struct RetiredPlacedActor
    {
        GameId Pick{};
        uint32_t Generation{};
        std::optional<Inventory> CorpseInventory;
        uint8_t InventoryBasis{};
        GameId Cell{};
    };
    mutable std::map<uint64_t,RetiredPlacedActor> m_retiredPlacedActors;
    struct DialogueChoice { uint32_t Actor{},Nonce{},Party{}; GameId Quest{},Topic{}; std::chrono::steady_clock::time_point Expires{}; uint8_t Rank{}; };
    mutable std::map<uint32_t,DialogueChoice> m_dialogueChoices;
    // Session only. Owner zero on a confirmed record means detached, not free.
    struct FollowerRight { GameId Npc{}; uint32_t Owner{},Token{}; bool Confirmed{}; std::chrono::steady_clock::time_point Deadline{}; bool Extra{}; };
    mutable std::map<uint64_t,FollowerRight> m_followerRights;
    entt::scoped_connection m_followerConnection;

    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_exteriorCellChangeEventConnection;
    entt::scoped_connection m_interiorCellChangeEventConnection;
    entt::scoped_connection m_characterAssignRequestConnection;
    entt::scoped_connection m_transferOwnershipConnection;
    entt::scoped_connection m_ownershipTransferEventConnection;
    entt::scoped_connection m_claimOwnershipConnection;
    entt::scoped_connection m_removeCharacterConnection;
    entt::scoped_connection m_characterSpawnedConnection;
    entt::scoped_connection m_referenceMovementSnapshotConnection;
    entt::scoped_connection m_actionEventsConnection;
    entt::scoped_connection m_factionsChangesConnection;
    entt::scoped_connection m_mountConnection;
    entt::scoped_connection m_newPackageConnection;
    entt::scoped_connection m_requestRespawnConnection;
    entt::scoped_connection m_syncExperienceConnection;
    entt::scoped_connection m_dialogueConnection;
    entt::scoped_connection m_subtitleConnection;
};
