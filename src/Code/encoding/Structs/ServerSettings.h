#pragma once

using TiltedPhoques::Buffer;

struct ServerSettings
{
    bool operator==(const ServerSettings& acRhs) const noexcept;
    bool operator!=(const ServerSettings& acRhs) const noexcept;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    bool Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;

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
    bool CanStartPairedQuick{};
    uint32_t QuickSavePeer{}; // confirmed current duo peer; 0 outside duo
    uint32_t QuickSaveChoice{}; // relative UI: 0 automatic, 1 self, 2 peer
};
