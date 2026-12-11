#include "ServerSettings.h"
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

using TiltedPhoques::Serialization;

bool ServerSettings::operator==(const ServerSettings& acRhs) const noexcept
{
    return Difficulty == acRhs.Difficulty && GreetingsEnabled == acRhs.GreetingsEnabled && PvpEnabled == acRhs.PvpEnabled && SyncPlayerHomes == acRhs.SyncPlayerHomes && DeathSystemEnabled == acRhs.DeathSystemEnabled && SyncPlayerCalendar == acRhs.SyncPlayerCalendar && AutoPartyJoin == acRhs.AutoPartyJoin && ConsoleCommandsAllowed == acRhs.ConsoleCommandsAllowed && TimeScale == acRhs.TimeScale && PeriodicSaveMinutes == acRhs.PeriodicSaveMinutes && CanEditGameplay == acRhs.CanEditGameplay && PairQuickSaves == acRhs.PairQuickSaves && CanStartPairedQuick == acRhs.CanStartPairedQuick && QuickSavePeer == acRhs.QuickSavePeer && QuickSaveChoice == acRhs.QuickSaveChoice;
}

bool ServerSettings::operator!=(const ServerSettings& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void ServerSettings::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Difficulty);
    Serialization::WriteBool(aWriter, GreetingsEnabled);
    Serialization::WriteBool(aWriter, PvpEnabled);
    Serialization::WriteBool(aWriter, SyncPlayerHomes);
    Serialization::WriteBool(aWriter, DeathSystemEnabled);
    Serialization::WriteBool(aWriter, SyncPlayerCalendar);
    Serialization::WriteBool(aWriter, AutoPartyJoin);
    Serialization::WriteBool(aWriter, ConsoleCommandsAllowed);
    Serialization::WriteVarInt(aWriter, TimeScale);
    Serialization::WriteVarInt(aWriter, PeriodicSaveMinutes);
    Serialization::WriteBool(aWriter, CanEditGameplay);
    Serialization::WriteBool(aWriter, PairQuickSaves);
    Serialization::WriteBool(aWriter, CanStartPairedQuick);
    Serialization::WriteVarInt(aWriter, QuickSavePeer);
    Serialization::WriteVarInt(aWriter, QuickSaveChoice);
}

bool ServerSettings::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    ServerSettings decoded{};
    if (!UInt32(aReader,decoded.Difficulty)||
        !Bits(aReader,decoded.GreetingsEnabled,1)||!Bits(aReader,decoded.PvpEnabled,1)||
        !Bits(aReader,decoded.SyncPlayerHomes,1)||!Bits(aReader,decoded.DeathSystemEnabled,1)||
        !Bits(aReader,decoded.SyncPlayerCalendar,1)||!Bits(aReader,decoded.AutoPartyJoin,1)||
        !Bits(aReader,decoded.ConsoleCommandsAllowed,1)||!UInt32(aReader,decoded.TimeScale)||
        !UInt32(aReader,decoded.PeriodicSaveMinutes)||!Bits(aReader,decoded.CanEditGameplay,1)||
        !Bits(aReader,decoded.PairQuickSaves,1)||!Bits(aReader,decoded.CanStartPairedQuick,1)||
        !UInt32(aReader,decoded.QuickSavePeer)||!UInt32(aReader,decoded.QuickSaveChoice)) return false;
    *this=decoded;
    return true;
}
