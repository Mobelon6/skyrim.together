#pragma once
#include <Components/CorpseMotion.h>

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Structs/Inventory.h>
#include <optional>

struct RemoteComponent
{
    RemoteComponent(uint32_t aId, uint32_t aRefId, uint32_t aOwnershipEpoch) noexcept
        : Id(aId)
        , CachedRefId(aRefId)
        , OwnershipEpoch(aOwnershipEpoch)
    {
    }

    uint32_t Id;
    uint32_t CachedRefId;
    uint32_t SpawnHandle{}; // Generation of the custom clone before discovery binds its form.
    uint32_t OwnershipEpoch;
    std::optional<float> LastHealth{};
    // Only a received life transition waiting for native 3D; never persisted.
    struct DeferredDeath {uint32_t Epoch{};bool IsDead{};};
    std::optional<DeferredDeath> PendingDeath{};
    // A failed native rebuild must not start again on every grant/snapshot.
    uint32_t FailedLeveledPick{};
    uint32_t GuardClaimEpoch{}; // once per epoch while the current priority is unchanged
    bool NativeInteractionPriority{}; // latest existing owner movement, never saved
    bool NativeBrawlPriority{}; // subset that prevents both competing brawl and follower claims
    uint64_t LastCombatTick{}, LastCombatArrival{};
    uint8_t CombatMode{};
    bool BleedingOut{}, AppliedBleedout{}, HasLifeSample{};
    bool Drawn{}, DrawPending{}, ConfirmedDead{}, DeathRetried{};
    uint64_t BleedRetryAt{}, FirstDeathArrival{};
    CorpseMotion Corpse{};
};
