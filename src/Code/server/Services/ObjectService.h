#pragma once

#include <Events/PacketEvent.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <string>

struct World;
struct Player;
struct PlayerLeaveCellEvent;
struct ActivateRequest;
struct LockChangeRequest;
struct AssignObjectsRequest;
struct ScriptAnimationRequest;
struct UpdateEvent;

/**
 * @brief Manages (interactive) objects and relays interactions with said objects.
 */
class ObjectService
{
public:
    ObjectService(World& aWorld, entt::dispatcher& aDispatcher);
    void SendEstateDoors(Player&) noexcept;

private:
    void OnPlayerLeaveCellEvent(const PlayerLeaveCellEvent& acEvent) noexcept;
    void OnAssignObjectsRequest(const PacketEvent<AssignObjectsRequest>&) noexcept;
    void OnActivate(const PacketEvent<ActivateRequest>&) noexcept;
    void OnUpdate(const UpdateEvent&) noexcept;
    void UseEstateDoorCampaign(uint64_t campaign) noexcept;
    void OnLockChange(const PacketEvent<LockChangeRequest>&) const noexcept;
    void OnScriptAnimationRequest(const PacketEvent<ScriptAnimationRequest>&) noexcept;

    World& m_world;
    uint64_t m_estateDoorCampaign{};
    std::map<std::string,uint8_t> m_pendingEstateDoors;
    std::chrono::steady_clock::time_point m_nextEstateDoorWrite{};

    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_leaveCellConnection;
    entt::scoped_connection m_assignObjectConnection;
    entt::scoped_connection m_activateConnection;
    entt::scoped_connection m_lockChangeConnection;
    entt::scoped_connection m_scriptAnimationConnection;
};
