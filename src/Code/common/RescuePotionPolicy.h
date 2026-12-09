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
// Native row callbacks also run for other inventory menus. During
// initial construction the selected ContainerMenu target can already
// be available before the menu is reported open. After the menu has
// been seen, its stale target alone cannot keep the filter active.
constexpr bool FilterTarget(bool displaySelected,bool menuSeen,bool menuOpen) noexcept
{
    return displaySelected&&(!menuSeen||menuOpen);
}
inline bool ObservedRestore(float before,float after) noexcept
{
    return std::isfinite(before)&&std::isfinite(after)&&after>before;
}
}
