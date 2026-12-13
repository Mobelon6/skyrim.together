#pragma once

#include <Events/PacketEvent.h>
#include <Structs/LiveDropWire.h>
#include <map>

struct World;
struct UpdateEvent;
struct RequestObjectInventoryChanges;
struct RequestInventoryChanges;
struct RequestInventorySnapshot;
struct RequestEquipmentChanges;
struct DrawWeaponRequest;
struct PlayerLeaveCellEvent;
struct PlayerLeaveEvent;

/**
 * @brief Relays inventory/equipment changes and updates the server side state.
 */
class InventoryService
{
public:
    InventoryService(World& aWorld, entt::dispatcher& aDispatcher);
    void ResetPlayerWorld(uint32_t player) noexcept;

    /**
     * @brief Relays inventory changes to other clients and updates server side inventories.
     */
    void OnInventoryChanges(const PacketEvent<RequestInventoryChanges>& acMessage) noexcept;
    /**
     * @brief Replaces an actor's server side inventory with its owner's and relays it to other clients.
     */
    void OnInventorySnapshot(const PacketEvent<RequestInventorySnapshot>& acMessage) noexcept;
    /**
     * @brief Relays equipment changes to other clients and updates server side equipment.
     */
    void OnEquipmentChanges(const PacketEvent<RequestEquipmentChanges>& acMessage) noexcept;
    /**
     * @brief Relays weapon draw changes to other clients and updates server side weapon draw state.
     */
    void OnWeaponDrawnRequest(const PacketEvent<DrawWeaponRequest>& acMessage) noexcept;

private:
    World& m_world;
    struct LiveStack { GameId Base{}; LiveDropWire Ground{}; uint32_t Mover{}; uint64_t MotionUntil{}; uint32_t PickupBaseline{}; bool Ambiguous{}; };
    std::map<uint64_t,LiveStack> m_liveDrops;
    std::map<uint64_t,LiveStack> m_placedMotion;
    void OnPlayerLeave(const PlayerLeaveEvent&) noexcept;
    entt::scoped_connection m_leaveConnection;

    entt::scoped_connection m_inventoryChangeConnection;
    entt::scoped_connection m_inventorySnapshotConnection;
    entt::scoped_connection m_equipmentChangeConnection;
    entt::scoped_connection m_drawWeaponConnection;
};
