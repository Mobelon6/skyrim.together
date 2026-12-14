#pragma once
#include <Games/ActorExtension.h>
#include <Actor.h>
#include <AI/AIProcess.h>
#include <Misc/MiddleProcess.h>

namespace NativeFurniture
{
// AE ActorState::sitSleepState. Riding shares state 3, so require a FURN.
inline uint32_t Occupied(Actor* actor) noexcept
{
    if (!actor || !actor->currentProcess || !actor->currentProcess->middleProcess) return 0;
    const auto state=(actor->actorState.flags1>>14)&15u;
    if (!state || state>8) return 0;
    const auto handle=actor->currentProcess->middleProcess->occupiedFurniture.handle.iBits;
    auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
    return ref && ref->baseForm && ref->baseForm->formType==static_cast<FormType>(40) &&
        !ref->IsDeleted() && !ref->IsDisabled() && ref->parentCell && ref->parentCell==actor->parentCell
        ?ref->formID:0;
}

// Keep all transform hooks consistent. The native solver owns ragdolls
// and furniture markers, even when locomotion belongs to the peer.
inline bool SuppressLocomotion(Actor* actor) noexcept
{
    const auto* ext=actor->GetExtension();
    return ext && ext->IsRemote() && (ext->IsPlayer() || !actor->IsDead()) && !Occupied(actor);
}
}
