#pragma once

#include <Events/PacketEvent.h>
#include <LiveDropRegistry.h>

struct World;
struct Player;
struct UpdateEvent;
struct RequestObjectInventoryChanges;
struct RequestInventoryChanges;
struct RequestInventorySnapshot;
struct RequestEquipmentChanges;
struct DrawWeaponRequest;
struct PlayerLeaveCellEvent;

/**
 * @brief Relays inventory/equipment changes and updates the server side state.
 */
class InventoryService
{
public:
    InventoryService(World& aWorld, entt::dispatcher& aDispatcher);
    static std::vector<LiveDropRegistry::Status> ReconcileLiveDrops(World& world, Player& player,
        const std::vector<uint64_t>& tokens, const std::vector<uint64_t>& originals);
    static void SendLiveDrops(World& world, Player& player) noexcept;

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
    void OnUpdate(const UpdateEvent&) noexcept;

    World& m_world;
    std::chrono::steady_clock::time_point m_nextDropWrite{};

    entt::scoped_connection m_inventoryChangeConnection;
    entt::scoped_connection m_inventorySnapshotConnection;
    entt::scoped_connection m_equipmentChangeConnection;
    entt::scoped_connection m_drawWeaponConnection;
    entt::scoped_connection m_updateConnection;
};
