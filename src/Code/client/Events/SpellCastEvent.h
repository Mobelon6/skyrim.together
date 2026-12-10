#pragma once

struct Actor;
struct ActorMagicCaster;

// A native caster can disappear or change spell state before the next
// game-thread drain. Store the observed cast and the actor's identity.
struct SpellCastEvent
{
    SpellCastEvent(ActorMagicCaster* caster,uint32_t spell,uint32_t target) noexcept;
    Actor* ResolveCaster() const noexcept;

    uint32_t CasterFormID{},CasterHandle{},SpellId{},DesiredTargetID{};
    int32_t CastingSource{};
    bool IsDualCasting{};
};
