#pragma once

#include <Events/EventDispatcher.h>
#include <Games/Events.h>
#include <Structs/ObjectData.h>
#include <unordered_map>
#include <unordered_set>
#include <chrono>

struct ServerTimeSettings;
struct DisconnectedEvent;
struct World;
struct ActivateEvent;
struct TransportService;
struct NotifyActivate;
struct NotifyInventoryChanges;
struct NotifyInventorySnapshot;
struct LockChangeEvent;
struct NotifyLockChange;
struct CellChangeEvent;
struct ScriptAnimationEvent;
struct AssignObjectsResponse;
struct AssignObjectsRequest;
struct TESObjectREFR;
struct TESObjectCELL;
struct Actor;
struct NativeContainerObservedEvent;
struct UpdateEvent;
struct NotifyScriptAnimation;

/**
 * @brief Handles objects in the environment.
 */
class ObjectService final : public BSTEventSink<TESActivateEvent>
{
public:
    ObjectService(World&, entt::dispatcher&, TransportService&);
    void ObserveNativeReset(uint32_t formId) noexcept;
    void ObserveLocalCell(TESObjectCELL*) noexcept;
    void FlushNativeResets() noexcept;
    void ResetWorldTracking() noexcept;
    GameId SharedContainerId(TESObjectREFR* ref,bool observedVendor=false) noexcept;
    static bool IsNativeVendorStock(TESObjectREFR*) noexcept;
    void ObserveVendorMutation(uint32_t form) noexcept;
    void OnSharedInventoryDelta(const NotifyInventoryChanges&) noexcept;
    bool ApplySharedCorpseInventory(Actor* actor,const Inventory& desired) noexcept;
    bool RestorePendingCorpse(Actor*,const Inventory* confirmed=nullptr) noexcept;
    void PreparePendingActivation(TESObjectREFR*) noexcept;
    void OnSharedCorpseSnapshot(const NotifyInventorySnapshot&) noexcept;
    bool TryBeginWorkbench(TESObjectREFR* ref,uint8_t unk,bool processing) noexcept;
    bool CanAssignPersonalStorage(TESObjectREFR* ref,const char** reason=nullptr) noexcept;
    bool IsRentedStorage(TESObjectREFR* ref) noexcept;
    TESObjectREFR* FindRentalBed(TESObjectREFR* ref) noexcept;
    bool HasRentalBedAccess(TESObjectREFR* bed) noexcept;

private:
    void OnDisconnected(const DisconnectedEvent&) noexcept;
    void OnNativeContainerObserved(const NativeContainerObservedEvent&) noexcept;
    void OnUpdate(const UpdateEvent&) noexcept;
    void UpdateWorkbench() noexcept;
    void ReleaseWorkbench() noexcept;
    void StartWorkbench(bool coordinated) noexcept;
    void OnWorkbenchReply(const NotifyActivate&) noexcept;
    void OnCellChange(const CellChangeEvent&) noexcept;
    void OnAssignObjectsResponse(const AssignObjectsResponse&) noexcept;
    bool MakeObjectData(TESObjectREFR* ref,ObjectData& data,bool observedVendor=false) noexcept;
    bool ApplySharedInventory(TESObjectREFR* ref,const ObjectData& data) noexcept;
    bool RestorePendingInventory(TESObjectREFR* ref,const ObjectData* confirmed=nullptr) noexcept;
    void KeepPendingInventory(uint32_t form,const ObjectData& data) noexcept;
    void SendAssignment(AssignObjectsRequest& request) noexcept;
    void RequestSharedSnapshot(const GameId& id) noexcept;
    void OnActivate(const ActivateEvent&) noexcept;
    void OnActivateNotify(const NotifyActivate&) noexcept;
    void OnLockChange(const LockChangeEvent&) noexcept;
    void OnLockChangeNotify(const NotifyLockChange&) noexcept;
    void OnScriptAnimationEvent(const ScriptAnimationEvent&) noexcept;
    void OnNotifyScriptAnimation(const NotifyScriptAnimation&) noexcept;

    BSTEventResult OnEvent(const TESActivateEvent*, const EventDispatcher<TESActivateEvent>*) override;

    entt::entity CreateObjectEntity(const uint32_t acFormId, const uint32_t acServerId) noexcept;

    struct WorkbenchUse
    {
        GameId Id{},Cell{};
        uint32_t Form{},PlayerCell{},Nonce{},Peer{};
        uint8_t Unk{};
        bool Processing{},Started{},Observed{},Construction{},Releasing{};
        std::chrono::steady_clock::time_point Deadline{};
    };
    WorkbenchUse m_workbench{};
    uint32_t m_pendingLocalCell{};
    uint32_t m_vendorForm{}; // actual native BarterMenu stock observed this frame
    bool m_vendorReady{}; // one observation once the native stock exists
    GameId m_advertisedVendor{};
    struct VendorEvidence {uint32_t Faction{},LastDayReset{};bool Generated{};};
    std::unordered_map<uint32_t,VendorEvidence> m_vendorEvidence;
    std::unordered_set<uint32_t> m_vendorMutations;
    uint32_t m_nextWorkbenchNonce{};
    struct NativeReset {uint32_t Generation{};bool Sent{},Conflicted{};};
    std::unordered_map<uint32_t,uint32_t> m_observedGenerations;
    std::unordered_map<uint32_t,NativeReset> m_nativeResets;
    std::unordered_map<GameId,ObjectData> m_pendingInventories;
    std::unordered_set<GameId> m_snapshotRequests;
    std::unordered_map<uint32_t,bool> m_nativeObservations; // form -> cell assignment required
    World& m_world;
    TransportService& m_transport;

    entt::scoped_connection m_disconnectedConnection;
    entt::scoped_connection m_nativeObservationConnection;
    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_cellChangeConnection;
    entt::scoped_connection m_onActivateConnection;
    entt::scoped_connection m_activateConnection;
    entt::scoped_connection m_lockChangeConnection;
    entt::scoped_connection m_lockChangeNotifyConnection;
    entt::scoped_connection m_assignObjectConnection;
    entt::scoped_connection m_scriptAnimationConnection;
    entt::scoped_connection m_scriptAnimationNotifyConnection;
};
