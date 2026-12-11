#pragma once
#include <chrono>

struct World;
struct TransportService;
struct UpdateEvent;
struct DisconnectedEvent;
struct PartyJoinedEvent;
struct PartyLeftEvent;
struct NotifyWeatherChange;

// Native local weather remains active outside actual party proximity.
struct WeatherService
{
    WeatherService(World& aWorld, TransportService& aTransport, entt::dispatcher& aDispatcher);
    ~WeatherService() noexcept = default;
    TP_NOCOPYMOVE(WeatherService);

    void ResetWeather() noexcept;

private:
    void OnUpdate(const UpdateEvent& acEvent) noexcept;
    void OnDisconnected(const DisconnectedEvent&) noexcept;
    void OnPartyJoinedEvent(const PartyJoinedEvent&) noexcept;
    void OnPartyLeftEvent(const PartyLeftEvent&) noexcept;
    void OnWeatherChange(const NotifyWeatherChange& acMessage) noexcept;
    void RefreshScope() noexcept;
    void ReleaseOverride() noexcept;
    void SetCachedWeather() noexcept;

    World& m_world;
    TransportService& m_transport;
    uint32_t m_cachedWeatherId{};
    uint32_t m_followingLeader{};
    uint32_t m_scopeCell{};
    uint32_t m_scopeWorld{};
    bool m_publishing{};
    bool m_nearbyPeer{};
    bool m_weatherOverride{};
    std::chrono::steady_clock::time_point m_retry{};

    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_disconnectConnection;
    entt::scoped_connection m_partyJoinedConnection;
    entt::scoped_connection m_partyLeftConnection;
    entt::scoped_connection m_weatherChangeConnection;
};
