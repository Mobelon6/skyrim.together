#pragma once

#include <Structs/GameId.h>

#include <Structs/Vector3_NetQuantize.h>
#include <Structs/Rotator2_NetQuantize.h>
#include <Structs/AnimationVariables.h>

using TiltedPhoques::Buffer;

struct Movement
{
    Movement() = default;
    ~Movement() = default;

    bool operator==(const Movement& acRhs) const noexcept;
    bool operator!=(const Movement& acRhs) const noexcept;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    bool Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;

    // Generation of the native STR owner, not a persistent world identifier.
    uint32_t OwnershipEpoch{};
    GameId CellId{};
    GameId Furniture{};
    GameId WorldSpaceId{};
    Vector3_NetQuantize Position{};
    Rotator2_NetQuantize Rotation{};
    AnimationVariables Variables{};
    float Direction{};
    // Native combat observation: unknown, idle, fighting a player, other combat.
    uint8_t CombatMode{};
    bool BleedingOut{};
    bool Drawn{};
    bool ConfirmedDead{}; // NPC only, requires agreement of simulator and server
    bool NativeBrawl{};
    bool NativeFollower{};
    bool NativeGuard{}; // current native guard interaction, not a copied bounty
    bool HasLookAt{};
    Vector3_NetQuantize LookOffset{}; // From the head to the look-at target
};
