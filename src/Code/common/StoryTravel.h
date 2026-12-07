#pragma once
#include <cstdint>

namespace StoryTravel
{
// DA09 original Skyrim/USSEP stage fragments:
// 200 movePlayerToSky, 300 movePlayerToEarth, 450 TeleportPlayerToSky,
// 500 movePlayerToEarth. They include latent waits and native controls/FX.
// DBEntranceQuest.OnSleepStart is individual and deliberately absent.
// No general MoveTo interception, no extra travel packet or replay.
constexpr bool WaitForFragment(uint32_t quest,uint16_t stage) noexcept
{
    return quest==0x4E4E1&&(stage==200||stage==300||stage==450||stage==500);
}
}
