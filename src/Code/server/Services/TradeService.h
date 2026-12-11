#pragma once
#include <Events/PacketEvent.h>
#include <Messages/RequestTrade.h>
#include <array>
#include <map>
#include <vector>
#include <chrono>
struct World;
struct PlayerLeaveEvent;
struct UpdateEvent;
struct Player;

class TradeService
{
public:
    TradeService(World&,entt::dispatcher&);
    void ResetPlayerWorld(uint32_t player) noexcept {Finish(Find(player));}
private:
    struct Part {uint32_t Owner{};Inventory::Entry Item{};};
    struct Session
    {
        std::array<uint32_t,2> Players{};
        std::array<Inventory,2> Contributions{};
        std::array<uint32_t,2> LastRequest{};
        bool Open{},Healing{},Closing{};
        uint32_t Recipient{},Grant{},TakeRequest{};
        std::vector<Part> Pending; // only the current requested take, at most two inventories
        std::chrono::steady_clock::time_point Deadline{};
    };
    void OnRequest(const PacketEvent<RequestTrade>&) noexcept;
    void OnLeave(const PlayerLeaveEvent&) noexcept;
    void OnUpdate(const UpdateEvent&) noexcept;
    bool Near(Player*,Player*) noexcept;
    uint32_t Find(uint32_t player) const noexcept;
    bool Send(uint32_t player,TradeWire::Event event) noexcept;
    void Publish(uint32_t id,Session&,uint32_t ackPlayer=0,uint32_t ack=0) noexcept;
    void NextGrant(uint32_t id,Session&) noexcept;
    void Finish(uint32_t id) noexcept;
    World& m_world;
    uint32_t m_nextSession{},m_nextGrant{};
    std::map<uint32_t,Session> m_sessions;
    entt::scoped_connection m_request,m_leave,m_update;
};
