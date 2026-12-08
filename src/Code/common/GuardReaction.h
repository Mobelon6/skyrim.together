#pragma once
#include <cstdint>

namespace GuardReaction
{
// Native TESPackage PKDT procedure type, not a package FormID or a
// generic combat/dialogue flag. The package's actual actor target must
// be the local player. Warnings can precede any criminal fine.
constexpr bool IsCrimeInterrupt(uint8_t type) noexcept
{
    return type==21 || type==23 || type==34 || type==35; // Alarm, Trespass, Steal/PickPocketWarning
}
constexpr bool NativePackageEvidence(uint8_t type,bool targetsLocalPlayer) noexcept
{
    return targetsLocalPlayer&&IsCrimeInterrupt(type);
}
// A bounty by itself is not a witnessed crime or an active pursuit.
// Only a matching native guard reaction to the local player qualifies.
constexpr bool LocalEvidence(bool combatTarget,bool arrestSpeaker,bool nativeGuard,
    bool crimeFaction,int32_t bounty) noexcept
{
    return (combatTarget||arrestSpeaker)&&nativeGuard&&crimeFaction&&bounty>0;
}
constexpr bool ValidClaimFlags(bool brawl,bool follower,bool guard) noexcept
{
    return unsigned(brawl)+unsigned(follower)+unsigned(guard)<=1u;
}
// A routine leader claim or competing guard claim must not interrupt
// an already observed reaction. Existing brawl/follower rights win.
constexpr bool ProtectsOwner(bool reacting,bool brawlClaim,bool followerClaim) noexcept
{
    return reacting&&!brawlClaim&&!followerClaim;
}
}
