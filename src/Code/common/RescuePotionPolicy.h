#pragma once
#include <cmath>
#include <cstdint>

namespace RescuePotionPolicy
{
// Native MGEF flags Hostile=1, Recover=2, Detrimental=4.
// A temporary increase to maximum health isn't Restore Health.
inline bool RestoresHealth(bool health,bool valueModifier,uint32_t flags,float magnitude) noexcept
{
    return health&&valueModifier&&!(flags&7u)&&std::isfinite(magnitude)&&magnitude>0.f;
}
}
