#include <TiltedOnlinePCH.h>

#include <Systems/AnimationSystem.h>

#include <Games/Animation/TESActionData.h>
#include <Games/Animation/ActorMediator.h>

#include <Games/References.h>
#include <Games/NativeFurniture.h>

#include <Forms/BGSAction.h>
#include <AI/AIProcess.h>
#include <Camera/PlayerCamera.h>
#include <Misc/MiddleProcess.h>

#include <Messages/RequestActionEvents.h>
#include <Structs/Movement.h>

#include <Components.h>
#include <Games/ReplicaTransition.h>
#include <World.h>

#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>

void AnimationSystem::Update(World& aWorld, Actor* apActor, RemoteAnimationComponent& aAnimationComponent, const uint64_t aTick) noexcept
{
    auto& actions = aAnimationComponent.TimePoints;
    if (!apActor || apActor->IsDeleted() || apActor->IsDisabled() || apActor->IsStillLoading() ||
        !apActor->GetExtension()) return;
    if (apActor->GetExtension()->IsRemote() && apActor->IsDead())
    {
        actions.clear();
        aAnimationComponent.ReplayCount=0;
        aAnimationComponent.ResetAnimationGraphForReplay=false;
        return; // native death owns the body, not a queued living action
    }

    const auto it = std::begin(actions);
    if (it != std::end(actions) && it->Tick <= aTick)
    {
        // Check if animation graph is ready before attempting to play animations
        if (!apActor->animationGraphHolder.IsReady())
        {
            // Animation graph not ready, keep the action in queue and try again later
            return;
        }

        const auto& first = *it;

        const auto actionId = first.ActionId;
        const auto targetId = first.TargetId;

        const auto pAction = Cast<BGSAction>(TESForm::GetById(actionId));
        const auto pTarget = Cast<TESObjectREFR>(TESForm::GetById(targetId));
        auto* mediator=ActorMediator::Get();
        if (!mediator) return;
        // A native action event has a concrete BGSAction. Never install
        // flags or replay a missing action; consume it rather than retry.
        if (apActor->GetExtension()->IsRemote() &&
            ReplicaTransition::RejectAction(actionId,first.Tick,aAnimationComponent.LifeBarrier))
        {
            if(aAnimationComponent.ReplayCount && !--aAnimationComponent.ReplayCount)
                aAnimationComponent.ResetAnimationGraphForReplay=false;
            actions.pop_front();
            return;
        }
        if (!pAction)
        {
            if (aAnimationComponent.ReplayCount>0) --aAnimationComponent.ReplayCount;
            if (!aAnimationComponent.ReplayCount) aAnimationComponent.ResetAnimationGraphForReplay=false;
            actions.pop_front();
            return;
        }
        if (aAnimationComponent.ReplayCount > 0 && aAnimationComponent.ResetAnimationGraphForReplay)
        {
            apActor->animationGraphHolder.RevertAnimationGraphManager();
            aAnimationComponent.ResetAnimationGraphForReplay = false;
        }


        // Life bits belong to native life transitions, never to old action history.
        const bool stale=aAnimationComponent.LifeBarrier && first.Tick<=aAnimationComponent.LifeBarrier;
        apActor->actorState.flags1 = apActor->GetExtension()->IsRemote()
            ? ReplicaTransition::MergeState(apActor->actorState.flags1,first.State1,stale) : first.State1;
        // Actions carry pre-action stance. The current movement sample owns it.
        constexpr uint32_t stanceMask=7u<<5;
        apActor->actorState.flags2 = (apActor->actorState.flags2&stanceMask)|(first.State2&~stanceMask);

        if (!stale) apActor->LoadAnimationVariables(first.Variables);

        aAnimationComponent.LastRanAction = first;

        // Play the animation
        TESActionData actionData(first.Type & 0x3, apActor, pAction, pTarget);
        actionData.eventName = BSFixedString(first.EventName.c_str());
        actionData.idleForm = Cast<TESIdleForm>(TESForm::GetById(first.IdleId));
        actionData.someFlag = ((first.Type & 0x4) != 0) ? 1 : 0;

        mediator->ForceAction(&actionData);

        if (aAnimationComponent.ReplayCount > 0)
            aAnimationComponent.ReplayCount--;

        actions.pop_front();
    }
}

void AnimationSystem::Setup(World& aWorld, const entt::entity aEntity) noexcept
{
    aWorld.emplace_or_replace<RemoteAnimationComponent>(aEntity);
}

void AnimationSystem::Clean(World& aWorld, const entt::entity aEntity) noexcept
{
    if (aWorld.all_of<RemoteAnimationComponent>(aEntity))
        aWorld.remove<RemoteAnimationComponent>(aEntity);
}

void AnimationSystem::AddActionsForReplay(RemoteAnimationComponent& aAnimationComponent,
                                          const ActionReplayChain& acReplay) noexcept
{
    // A replay rebuilds past state, so it is due right away rather than when playback reaches the original ticks
    for (auto action : acReplay.Actions)
    {
        action.Tick = 0;
        aAnimationComponent.TimePoints.push_back(std::move(action));
    }

    aAnimationComponent.ReplayCount = acReplay.Actions.size();
    aAnimationComponent.ResetAnimationGraphForReplay = acReplay.ResetAnimationGraph;
}

void AnimationSystem::AddAction(RemoteAnimationComponent& aAnimationComponent, const std::string& acActionDiff) noexcept
{
    auto itor = std::begin(aAnimationComponent.TimePoints);
    const auto end = std::cend(aAnimationComponent.TimePoints);

    auto& lastProcessedAction = aAnimationComponent.LastProcessedAction;

    TiltedPhoques::ViewBuffer buffer((uint8_t*)acActionDiff.data(), acActionDiff.size());
    Buffer::Reader reader(&buffer);

    auto nextAction=lastProcessedAction;
    if (!nextAction.ApplyDifferential(reader)) return;
    lastProcessedAction=std::move(nextAction);

    aAnimationComponent.TimePoints.push_back(lastProcessedAction);
}

void AnimationSystem::SerializeMovement(World& aWorld, Actor* apActor, Movement& aMovement) noexcept
{
    if (const auto pCell = apActor->parentCell)
        aWorld.GetModSystem().GetServerModId(pCell->formID, aMovement.CellId.ModId, aMovement.CellId.BaseId);

    if (const auto pWorldSpace = apActor->GetWorldSpace())
        aWorld.GetModSystem().GetServerModId(pWorldSpace->formID, aMovement.WorldSpaceId.ModId, aMovement.WorldSpaceId.BaseId);

    aMovement.Furniture={};
    if (const auto id=NativeFurniture::Occupied(apActor); id && (id>>24)!=0xff)
    {
        GameId furniture{};
        if (aWorld.GetModSystem().GetServerModId(id,furniture)) aMovement.Furniture=furniture;
    }
    aMovement.Position = apActor->position;

    aMovement.Rotation.x = apActor->rotation.x;
    aMovement.Rotation.y = apActor->rotation.z;

    apActor->SaveAnimationVariables(aMovement.Variables);

    if (apActor->currentProcess && apActor->currentProcess->middleProcess)
    {
        aMovement.Direction = apActor->currentProcess->middleProcess->direction;

        static BSFixedString s_targetLocation("TargetLocation");
        NiPoint3 target{};

        if (apActor == PlayerCharacter::Get() && apActor->currentProcess->middleProcess->lookAt && PlayerCamera::Get()->IsThirdPerson() &&
            apActor->animationGraphHolder.GetVariableNiPoint3(&s_targetLocation, &target))
        {
            aMovement.HasLookAt = true;
            aMovement.LookOffset = target - apActor->GetLookingAtLocation();
        }
    }
}

void AnimationSystem::SerializeActions(RequestActionEvents& aMessage, LocalComponent& localComponent, LocalAnimationComponent& animationComponent) noexcept
{
    if (animationComponent.Actions.empty())
        return;

    localComponent.CurrentAction = animationComponent.Actions.back();

    aMessage.Epochs[localComponent.Id] = localComponent.OwnershipEpoch;
    aMessage.Actions[localComponent.Id] = std::move(animationComponent.Actions);
    animationComponent.Actions.clear();
}

bool AnimationSystem::Serialize(World& aWorld, const ActionEvent& aActionEvent, const ActionEvent& aLastProcessedAction, std::string* apData)
{
    uint32_t actionBaseId = 0;
    uint32_t actionModId = 0;
    if (!aWorld.GetModSystem().GetServerModId(aActionEvent.ActionId, actionModId, actionBaseId))
        return false;

    uint32_t targetBaseId = 0;
    uint32_t targetModId = 0;
    if (!aWorld.GetModSystem().GetServerModId(aActionEvent.TargetId, targetModId, targetBaseId))
        return false;

    uint8_t scratch[1 << 14];
    TiltedPhoques::ViewBuffer buffer(scratch, std::size(scratch));
    Buffer::Writer writer(&buffer);
    aActionEvent.GenerateDifferential(aLastProcessedAction, writer);

    apData->assign(buffer.GetData(), buffer.GetData() + writer.Size());

    return true;
}
