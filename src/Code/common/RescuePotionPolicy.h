#pragma once
#include <cmath>
#include <cstdint>

// MGEF Hostile/Recover/Detrimental flags. Restore HP is a positive
// health value modifier, not a fortification of maximum health.
namespace RescuePotionPolicy
{
inline bool RestoresHealth(bool health,bool valueModifier,uint32_t flags,float magnitude) noexcept
{
    return health && valueModifier && !(flags&7u) && std::isfinite(magnitude) && magnitude>0.f;
}
inline bool ObservedRestore(float before,float after) noexcept
{
    return std::isfinite(before)&&std::isfinite(after)&&after>before;
}
}
