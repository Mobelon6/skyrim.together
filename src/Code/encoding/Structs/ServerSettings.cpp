#include "ServerSettings.h"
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

void ServerSettings::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    Difficulty = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    GreetingsEnabled = Serialization::ReadBool(aReader);
    PvpEnabled = Serialization::ReadBool(aReader);
    SyncPlayerHomes = Serialization::ReadBool(aReader);
    DeathSystemEnabled = Serialization::ReadBool(aReader);
    SyncPlayerCalendar = Serialization::ReadBool(aReader);
    AutoPartyJoin = Serialization::ReadBool(aReader);
    ConsoleCommandsAllowed = Serialization::ReadBool(aReader);
    TimeScale = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    PeriodicSaveMinutes = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    CanEditGameplay = Serialization::ReadBool(aReader);
    PairQuickSaves = Serialization::ReadBool(aReader);
    CanStartPairedQuick = Serialization::ReadBool(aReader);
    QuickSavePeer=Serialization::ReadVarInt(aReader)&0xFFFFFFFF;
    QuickSaveChoice=Serialization::ReadVarInt(aReader)&0xFFFFFFFF;
}
