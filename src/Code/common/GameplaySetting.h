#pragma once
#include <cstdint>
namespace GameplaySetting
{
// Closed list: no secrets, arbitrary commands, startup settings or death/home overrides.
enum Key : uint32_t { Difficulty=1, Greetings, PvP, Calendar, AutoJoin, ConsoleCommands, TimeScale, PeriodicSaveMinutes, PairQuickSaves, QuickSaveInitiator };
constexpr bool Valid(uint32_t key,uint32_t value) noexcept
{
    switch(key)
    {
    case Difficulty:return value<=5;
    case Greetings:case PvP:case Calendar:case AutoJoin:case ConsoleCommands:case PairQuickSaves:return value<=1;
    case TimeScale:return value<=1000;
    case PeriodicSaveMinutes:return value<=120;
    case QuickSaveInitiator:return true; // actual live member ID (0 = automatic), validated on server
    default:return false;
    }
}
}
