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

// A fresh local alive/reset/different-pick actor is not the previous corpse.
// This helper cannot establish cross-ESS identity; it is session scoped.
// An assignment sent before the local reset is not its acknowledgement.
// If the server has already advanced the cycle or another owner wins,
// use the ordinary assignment/reconciliation path instead.
constexpr bool UnreportedOwnedReset(bool owner,bool observed,uint32_t known,
    uint32_t reported,uint32_t received) noexcept
{
    return owner&&observed&&known&&known==received&&reported!=known;
}
constexpr bool CanRestoreCorpseInventory(bool dead,bool knownInventory,bool samePick,uint32_t resetObservation) noexcept
{
    return dead && knownInventory && samePick && resetObservation==0;
}
