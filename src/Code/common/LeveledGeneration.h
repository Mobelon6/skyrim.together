#pragma once
#include <cstdint>

// A generation is scoped to one placed reference in the active session.
// A native reset consumes the observation once; unloading and handoff do not.
constexpr bool CanAcceptLeveledReset(uint32_t current,uint32_t observed,bool hasPick,bool dead) noexcept
{
    return current!=0 && current==observed && hasPick && !dead;
}
constexpr uint32_t NextLeveledGeneration(uint32_t generation) noexcept
{
    ++generation;
    return generation?generation:1;
}
