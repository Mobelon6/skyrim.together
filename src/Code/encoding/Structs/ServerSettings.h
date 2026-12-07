#pragma once

using TiltedPhoques::Buffer;

struct ServerSettings
{
    bool operator==(const ServerSettings& acRhs) const noexcept;
    bool operator!=(const ServerSettings& acRhs) const noexcept;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    void Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;

    uint32_t Difficulty{};
    bool GreetingsEnabled{};
    bool PvpEnabled{};
    bool SyncPlayerHomes{};
    bool DeathSystemEnabled{};
    bool SyncPlayerCalendar{};
    bool AutoPartyJoin{};
    bool ConsoleCommandsAllowed{true};
    uint32_t TimeScale{20};
    uint32_t PeriodicSaveMinutes{};
    bool CanEditGameplay{};
    bool PairQuickSaves{};
    bool CanStartPairedQuick{}; // actual loopback connection, not party leader/admin
};
