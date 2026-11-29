#pragma once
#include <cstdint>
uint64_t ScriptedTravelEpoch() noexcept;
// Valid only during a single authoritative rest-arrival handler; never persisted.
#include <RestSleepPolicy.h>
struct PersonalSleepEffect
{
    RestSleepPolicy::Mode Kind=RestSleepPolicy::Mode::Unavailable;
    uint32_t Quest{};
    float Amount{};
};
PersonalSleepEffect PreparePersonalSleepBonus(uint8_t hours) noexcept;
bool DispatchPersonalSleepBonus(PersonalSleepEffect effect) noexcept;
