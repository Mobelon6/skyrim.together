#pragma once
#include "Structs/Inventory.h"
#include "Structs/ActorData.h"
#include <Messages/CharacterSpawnRequest.h>
#include <Messages/NotifyOwnershipTransfer.h>
#include <Messages/RequestOwnershipTransfer.h>
#include <map>
#include <set>
#include <mutex>
#include <Messages/NotifyFollowerState.h>
#include <chrono>
#include <PeerHudLayout.h>

struct ActorAddedEvent;
struct ActorRemovedEvent;
struct UpdateEvent;
struct ConnectedEvent;
struct DisconnectedEvent;
struct EquipmentChangeEvent;
struct FormIdComponent;
struct ActionEvent;
struct AssignCharacterResponse;
struct CharacterSpawnRequest;
struct ServerReferencesMoveRequest;
struct NotifyActionEvents;
struct NotifyInventoryChanges;
struct NotifyFactionsChanges;
struct NotifyRemoveCharacter;
struct NotifyOwnershipTransfer;
struct NotifyActorValueChanges;
struct NotifyActorMaxValueChanges;
struct NotifyDeathStateChange;
struct SpellCastEvent;
struct NotifySpellCast;
struct InterruptCastEvent;
struct NotifyInterruptCast;
struct AddTargetEvent;
struct NotifyAddTarget;
struct ProjectileLaunchedEvent;
struct NotifyProjectileLaunch;
struct MountEvent;
struct NotifyMount;
struct InitPackageEvent;
struct NotifyNewPackage;
struct NotifyRespawn;
struct BeastFormChangeEvent;
struct AddExperienceEvent;
struct NotifySyncExperience;
struct DialogueEvent;
struct NotifyDialogue;
struct SubtitleEvent;
struct NotifySubtitle;
struct NotifyActorTeleport;
struct PartyJoinedEvent;

struct Actor;
struct World;
struct TransportService;

/**
 * @brief Handles actors and players.
 */
struct CharacterService
{
    CharacterService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept;
    ~CharacterService() noexcept = default;

    TP_NOCOPYMOVE(CharacterService);

    static void DeleteTempActor(const uint32_t aFormId) noexcept;
    static bool IsNativeBrawlOpponent(uint32_t formId) noexcept;

    bool RequestOwnership(uint32_t aFormId, uint32_t aServerId, entt::entity aEntity) const noexcept;

    void OnActorAdded(const ActorAddedEvent& acEvent) noexcept;
    void OnActorRemoved(const ActorRemovedEvent& acEvent) noexcept;
    void OnUpdate(const UpdateEvent& acUpdateEvent) noexcept;
    void OnConnected(const ConnectedEvent& acConnectedEvent) const noexcept;
    void OnDisconnected(const DisconnectedEvent& acDisconnectedEvent) noexcept;
    void OnAssignCharacter(const AssignCharacterResponse& acMessage) noexcept;
    void OnCharacterSpawn(const CharacterSpawnRequest& acMessage) const noexcept;
    void OnReferencesMoveRequest(const ServerReferencesMoveRequest& acMessage) const noexcept;
    void TryClaimNativeGuardReaction(entt::entity) const noexcept;
    void OnNotifyActionEvents(const NotifyActionEvents& acMessage) const noexcept;
    void OnActionEvent(const ActionEvent& acActionEvent) const noexcept;
    void OnFactionsChanges(const NotifyFactionsChanges& acEvent) const noexcept;
    void OnOwnershipTransfer(const NotifyOwnershipTransfer& acMessage) noexcept;
    void OnRemoveCharacter(const NotifyRemoveCharacter& acMessage) const noexcept;
    void OnMountEvent(const MountEvent& acEvent) const noexcept;
    void OnNotifyMount(const NotifyMount& acMessage) const noexcept;
    void OnInitPackageEvent(const InitPackageEvent& acEvent) const noexcept;
    void OnNotifyNewPackage(const NotifyNewPackage& acMessage) const noexcept;
    void OnNotifyRespawn(const NotifyRespawn& acMessage) const noexcept;
    void OnBeastFormChange(const BeastFormChangeEvent& acEvent) const noexcept;
    void OnAddExperienceEvent(const AddExperienceEvent& acEvent) noexcept;
    void OnNotifySyncExperience(const NotifySyncExperience& acMessage) noexcept;
    void OnDialogueEvent(const DialogueEvent& acEvent) noexcept;
    uint32_t BeginDialogueOutcome(uint32_t form,uint32_t topic,uint32_t quest) noexcept;
    void CancelDialogueOutcome(uint32_t token) noexcept;
    void ObserveNativeDialogue() noexcept;
    void PublishAcceptedDialogue(const String& text) noexcept;
    // Game-thread HUD snapshot. Hold latest reply while the menu is open;
    // after close hold 4 seconds, then fade over 1.5 seconds.
    float GetPeerDialogue(uint32_t player,String& text) const noexcept
    {
        if (!m_peerDialogue.Token||m_peerDialogue.Player!=player) return 0.f;
        text=m_peerDialogue.Text;
        if (m_peerDialogue.Active) return 1.f;
        if (text.empty()) return 0.f;
        const float elapsed=std::chrono::duration<float>(std::chrono::steady_clock::now()-m_peerDialogue.Closed).count();
        return PeerHudLayout::ReplyAlpha(elapsed);
    }
    bool IsForeignFollower(uint32_t form) const noexcept;
    bool BeginNativeHire(uint32_t form,uint32_t topic) noexcept;
    void CancelNativeHire() noexcept;
    void OnFollowerState(const NotifyFollowerState&) noexcept;
    void OnNotifyDialogue(const NotifyDialogue& acMessage) noexcept;
    void OnSubtitleEvent(const SubtitleEvent& acEvent) noexcept;
    void OnNotifySubtitle(const NotifySubtitle& acMessage) noexcept;
    void OnNotifyActorTeleport(const NotifyActorTeleport& acMessage) noexcept;
    void OnPartyJoinedEvent(const PartyJoinedEvent& acEvent) noexcept;

    void ProcessNewEntity(entt::entity aEntity) const noexcept;
    void ObserveNativeReset(uint32_t formId) noexcept;
    bool CanRecoverCorpse(uint32_t form,uint32_t generation=0) const noexcept;
    bool KnownCorpseCycle(uint32_t form,uint32_t generation) const noexcept;
    void UpdatePendingActorValues(const NotifyActorValueChanges&) noexcept;
    void UpdatePendingActorMaxValues(const NotifyActorMaxValueChanges&) noexcept;
    void ApplyPendingReplicaDeath(entt::entity,Actor*) noexcept;
    void UpdatePendingDeathState(const NotifyDeathStateChange&) noexcept;

private:
    void MoveActor(const Actor* apActor, const GameId& acWorldSpaceId, const GameId& acCellId, const Vector3_NetQuantize& acPosition) const noexcept;

    enum class AssignmentAttempt { Ignored, Deferred, Sent };
    AssignmentAttempt RequestServerAssignment(entt::entity aEntity,bool initial=false) const noexcept;
    void RunDeferredAssignments() const noexcept;
    void CancelServerAssignment(entt::entity aEntity, uint32_t aFormId) const noexcept;
    void DeleteRemoteEntityComponents(entt::entity aEntity) const noexcept;
    void SendRelease(const RequestOwnershipTransfer&) const noexcept;
    void RetryReleases() const noexcept;
    mutable std::map<uint32_t,RequestOwnershipTransfer> m_pendingReleases;
    mutable std::chrono::steady_clock::time_point m_releaseRetry{};
    void DeclineOwnership(uint32_t aServerId, uint32_t aOwnershipEpoch) const noexcept;
    void ReconcileActorData(entt::entity aEntity, Actor* apActor, uint32_t aOwnershipEpoch, const ActorData& acActorData, bool aApplyInventory, bool aIsLocalOwner) noexcept;

    void CreateCharacterForEntity(entt::entity aEntity) const noexcept;
    ActorData BuildActorData(Actor* apActor) const noexcept;
    void ApplyLeveledNpcPick(Actor* apActor, const GameId& acPickId) const noexcept;
    void ProcessLeveledConforms() noexcept;
    void FinishLeveledConform(uint32_t formId, bool failed) const noexcept;
    void RememberLeveledGeneration(uint32_t formId,uint32_t generation) const noexcept;
    bool KeepLocalQuestActor(Actor*,uint32_t serverId,bool remoteDead) const noexcept;

    void RunLocalUpdates() const noexcept;
    void RunNativeBrawlUpdates() noexcept;
    void RunDialogueOutcomeUpdates() noexcept;
    void RunNativeFollowerUpdates() noexcept;
    // Use the already registered native Actor.EvaluatePackage after handoff.
    static bool EvaluateNativeFollowerPackage(Actor*) noexcept;
    void RunRemoteUpdates() noexcept;
    void RunFactionsUpdates() const noexcept;
    void RunSpawnUpdates() const noexcept;
    void RunPendingCellSpawns() const noexcept;
    void RunPendingOwnershipGrants() noexcept;
    bool TryAdoptOwnership(const NotifyOwnershipTransfer&) noexcept;
    void ApplyFactionSnapshot(entt::entity, Actor*, const Factions&) const noexcept;
    void RunExperienceUpdates() noexcept;
    void ApplyCachedWeaponDraws(const UpdateEvent& acUpdateEvent) noexcept;

    World& m_world;
    entt::dispatcher& m_dispatcher;
    TransportService& m_transport;

    struct PendingCellSpawn { CharacterSpawnRequest Request; uint64_t Expires{}; };
    struct PendingGrant { NotifyOwnershipTransfer Message; uint64_t Expires{}; };
    mutable std::map<uint32_t, PendingCellSpawn> m_pendingCellSpawns;
    mutable std::map<uint32_t, PendingGrant> m_pendingOwnershipGrants;
    mutable std::map<uint32_t,uint64_t> m_replicaRequests;
    // Only initial assignments that encountered a transient failure.
    // ECS entity generation is retained; no borrowed native pointers.
    mutable std::set<entt::entity> m_deferredAssignments;
    // Only actually observed incompatible initial life states of quest actors.
    // Local placed form -> current rejected server id (0 after removal).
    mutable std::map<uint32_t,uint32_t> m_localQuestActors;
    float m_cachedExperience = 0.f;
    uint32_t m_brawlClaimId{},m_brawlClaimEpoch{};
    struct TeammateClaim { uint32_t Entity{},Epoch{}; };
    std::map<uint32_t,TeammateClaim> m_modTeammates;
    void ObserveModTeammates(uint32_t aliasForm) noexcept;
    uint32_t m_nativeFollower{},m_followerClaimId{},m_followerClaimEpoch{};
    std::chrono::steady_clock::time_point m_followerPoll{};
    bool m_followerReportKnown{};
    GameId m_reportedFollower{};
    mutable std::mutex m_followerMutex;
    std::set<uint32_t> m_foreignFollowers; // local form ids, read by native condition evaluation
    struct PendingHire { GameId Npc{}; uint32_t Form{},Topic{},Token{}; std::chrono::steady_clock::time_point Deadline{}; };
    PendingHire m_hire{};
    uint32_t m_hireSequence{};
    entt::scoped_connection m_followerConnection;
    struct DialogueOutcomeWatch
    {
        uint32_t Form{},Server{},Choice{};
        GameId Quest{},Topic{};
        int32_t Baseline{};
        std::chrono::steady_clock::time_point ObserveUntil{},Expires{},Poll{};
    };
    DialogueOutcomeWatch m_outcome{};
    uint32_t m_choiceSequence{};
    struct LiveDialogue { uint32_t Token{},Player{}; bool Active{}; String Text{}; std::chrono::steady_clock::time_point Deadline{},Closed{}; };
    LiveDialogue m_dialogueSession{},m_peerDialogue{};
    uint32_t m_dialogueSequence{};

    // TODO: revamp this, read the local anim var like vampire lord?
    struct WeaponDrawData
    {
        WeaponDrawData() = default;
        WeaponDrawData(bool aDrawWeapon)
            : m_drawWeapon(aDrawWeapon)
        {
        }

        double m_timer = 0.0;
        bool m_drawWeapon = false;
        bool m_isFirstPass = true;
    };

    Map<uint32_t, WeaponDrawData> m_weaponDrawUpdates{};

    // Only the existing native rebuild operation; one fixed deadline per attempt.
    struct PendingLeveledConform { uint32_t Pick{}; std::chrono::steady_clock::time_point Deadline{}; bool Cancelling{}; };
    mutable std::map<uint32_t, PendingLeveledConform> m_pendingLeveledConforms{};
    // Native reset evidence for previously seen placed encounters, scoped to this connection.
    struct SeenLeveled { uint32_t Generation{}; bool Reset{},AttemptedWhileLocal{}; };
    mutable std::map<uint32_t,SeenLeveled> m_seenLeveled;

    entt::scoped_connection m_referenceAddedConnection;
    entt::scoped_connection m_referenceRemovedConnection;
    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_actionConnection;
    entt::scoped_connection m_factionsConnection;
    entt::scoped_connection m_ownershipTransferConnection;
    entt::scoped_connection m_removeCharacterConnection;
    entt::scoped_connection m_connectedConnection;
    entt::scoped_connection m_disconnectedConnection;
    entt::scoped_connection m_assignCharacterConnection;
    entt::scoped_connection m_characterSpawnConnection;
    entt::scoped_connection m_referenceMovementSnapshotConnection;
    entt::scoped_connection m_actionEventsConnection;
    entt::scoped_connection m_mountConnection;
    entt::scoped_connection m_notifyMountConnection;
    entt::scoped_connection m_initPackageConnection;
    entt::scoped_connection m_newPackageConnection;
    entt::scoped_connection m_notifyRespawnConnection;
    entt::scoped_connection m_beastFormChangeConnection;
    entt::scoped_connection m_addExperienceEventConnection;
    entt::scoped_connection m_syncExperienceConnection;
    entt::scoped_connection m_dialogueEventConnection;
    entt::scoped_connection m_dialogueSyncConnection;
    entt::scoped_connection m_subtitleEventConnection;
    entt::scoped_connection m_subtitleSyncConnection;
    entt::scoped_connection m_actorTeleportConnection;
    entt::scoped_connection m_partyJoinedConnection;
};
