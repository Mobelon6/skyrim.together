#pragma once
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
}
