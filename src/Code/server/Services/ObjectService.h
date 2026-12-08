#pragma once

#include <Events/PacketEvent.h>
#include <Structs/ObjectData.h>
#include <unordered_map>

struct World;
struct PlayerLeaveCellEvent;
struct PlayerLeaveEvent;
struct PlayerJoinEvent;
struct Player;
struct ActivateRequest;
struct LockChangeRequest;
struct AssignObjectsRequest;
struct ScriptAnimationRequest;

/**
 * @brief Manages (interactive) objects and relays interactions with said objects.
 */
class ObjectService
{
public:
    ObjectService(World& aWorld, entt::dispatcher& aDispatcher);
    void PublishInventory(entt::entity entity, Player* origin, bool allPeers=false) noexcept;
    void ResetPlayerWorld(Player& player) noexcept;
    void RefreshPlayer(Player& player) noexcept;
    void ApplyRetiredInventoryDelta(const GameId& id,const Inventory::Entry& item,Player* origin) noexcept;

private:
    void OnPlayerLeaveCellEvent(const PlayerLeaveCellEvent& acEvent) noexcept;
    void OnPlayerLeave(const PlayerLeaveEvent&) noexcept;
    void OnPlayerJoin(const PlayerJoinEvent&) noexcept;
    ObjectData Snapshot(entt::entity entity) noexcept;
    void OnAssignObjectsRequest(const PacketEvent<AssignObjectsRequest>&) noexcept;
    void OnActivate(const PacketEvent<ActivateRequest>&) const noexcept;
    void OnLockChange(const PacketEvent<LockChangeRequest>&) const noexcept;
    void OnScriptAnimationRequest(const PacketEvent<ScriptAnimationRequest>&) noexcept;

    World& m_world;

    struct WorkbenchReservation {uint32_t PlayerId{},PartyId{},Nonce{};GameId Cell{};bool Construction{};};
    mutable std::unordered_map<GameId,WorkbenchReservation> m_workbenches;
    // Current session designations only; no personal contents or saved history.
    mutable std::unordered_map<GameId,uint32_t> m_personalPoints;
    void PublishPersonalOwner(const GameId&,uint32_t owner,Player* only=nullptr) const noexcept;
    void ReleasePersonalPoints(uint32_t owner) const noexcept;

    // Only current state of a placed container; removed when its ECS entity returns.
    std::unordered_map<GameId,ObjectData> m_retiredInventories;
    std::unordered_map<uint32_t,GameId> m_vendorViews; // current native view only; no saved history
    entt::scoped_connection m_leaveConnection;
    entt::scoped_connection m_joinConnection;
    entt::scoped_connection m_leaveCellConnection;
    entt::scoped_connection m_assignObjectConnection;
    entt::scoped_connection m_activateConnection;
    entt::scoped_connection m_lockChangeConnection;
    entt::scoped_connection m_scriptAnimationConnection;
};
