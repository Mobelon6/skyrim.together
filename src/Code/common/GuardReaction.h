#pragma once
#include <cstdint>

namespace GuardReaction
{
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
