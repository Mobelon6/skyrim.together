#pragma once

#include <Messages/WorldEncounterMessages.h>
#include <chrono>
#include <map>
#include <mutex>

struct ConnectedEvent;
struct DisconnectedEvent;
struct PartyJoinedEvent;
struct PartyLeftEvent;
struct UpdateEvent;
struct World;
struct TransportService;

struct WorldEncounterService
{
    WorldEncounterService(World&, TransportService&, entt::dispatcher&) noexcept;
    bool Gate(uint32_t form, int operation, int permit) noexcept;
    bool Started(uint32_t form) const noexcept;
    void Reset() noexcept;

private:
    using Clock = std::chrono::steady_clock;
    enum class State { Waiting, Granted, Entered, Denied };
    struct Attempt
    {
        RequestWorldEncounter Wire;
        uint64_t LoadEpoch{};
        Clock::time_point Deadline{};
        State Status{State::Waiting};
    };

    void OnConnected(const ConnectedEvent&) noexcept;
    void OnDisconnected(const DisconnectedEvent&) noexcept;
    void OnPartyJoined(const PartyJoinedEvent&) noexcept;
    void OnPartyLeft(const PartyLeftEvent&) noexcept;
    void OnNotify(const NotifyWorldEncounter&) noexcept;
    void OnUpdate(const UpdateEvent&) noexcept;
    void SendStart(uint32_t form, uint64_t loadEpoch) noexcept;
    void SendResult(uint32_t form, uint64_t nonce, WorldEncounter::Request kind) noexcept;

    World& m_world;
    TransportService& m_transport;
    mutable std::mutex m_gateMutex;
    std::map<uint32_t, Attempt> m_attempts;
    uint64_t m_nextNonce{};
    bool m_connected{}, m_packageMatches{}, m_inParty{}, m_enabled{};
    entt::scoped_connection m_connect, m_disconnect, m_partyJoin, m_partyLeft, m_notify, m_update;
};

namespace EncounterPapyrus
{
bool Dispatch(uint32_t form, int permit) noexcept;
}
