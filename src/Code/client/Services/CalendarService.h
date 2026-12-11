#pragma once

#include <DateTime.h>
#include <Messages/ServerTimeSettings.h>
#include <optional>
#include <Events/EventDispatcher.h>
#include <Games/Events.h>

struct ServerTimeSettings;
struct DisconnectedEvent;
struct World;
struct UpdateEvent;
struct TransportService;

/**
 * @brief Handles time sync.
 */
class CalendarService final : public BSTEventSink<TESActivateEvent>
{
public:
    CalendarService(World&, entt::dispatcher&, TransportService&);

    static bool ReadPlayerClock(TimeModel& model) noexcept;
    static bool AllowGameTick() noexcept;
    void ConfirmRest() noexcept; // observation only, never blocks the original callback
    void ResetClock() noexcept;

private:
    void OnTimeUpdate(const ServerTimeSettings&) noexcept;
    void HandleUpdate(const UpdateEvent&) noexcept;
    void OnDisconnected(const DisconnectedEvent&) noexcept;

    float TimeInterpolate(const TimeModel& aFrom, TimeModel& aTo) const;

    entt::scoped_connection m_timeUpdateConnection;
    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_disconnectedConnection;

    DateTime m_onlineTime;
    DateTime m_localTime; // local date when calendar synchronization is disabled, including in a party
    TimeModel m_restStart{};
    float m_restStartDays{};
    uint32_t m_revision{},m_restRevision{};
    std::optional<uint32_t> m_restPeer;
    std::optional<ServerTimeSettings> m_deferred;
    static bool s_resting;
    void FinishRest() noexcept;
    DateTime m_offlineTime;
    float m_fadeTimer = 0.f;
    static bool s_gameClockLocked;

    double m_dayRemainder{};
    uint64_t m_lastTick = 0;
    uint64_t m_lastLogTick = 0;
    World& m_world;
    TransportService& m_transport;
};
