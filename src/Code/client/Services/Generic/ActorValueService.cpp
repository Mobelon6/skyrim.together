#include <cmath>
#include <DiagnosticSession.h>
#include <TiltedOnlinePCH.h>

#include <Services/ActorValueService.h>
#include <Services/PlayerService.h>
#include <World.h>
#include <Forms/ActorValueInfo.h>
#include <Games/References.h>
#include <Components.h>
#include <Systems/OwnershipSystem.h>

#include <Events/UpdateEvent.h>
#include <Events/ActorRemovedEvent.h>
#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/HealthChangeEvent.h>

#include <Messages/NotifyActorValueChanges.h>
#include <Messages/RequestActorValueChanges.h>
#include <Messages/NotifyActorMaxValueChanges.h>
#include <Messages/RequestActorMaxValueChanges.h>
#include <Messages/NotifyHealthChangeBroadcast.h>
#include <Messages/RequestHealthChangeBroadcast.h>
#include <Messages/NotifyDeathStateChange.h>
#include <Messages/RequestDeathStateChange.h>
#include <Messages/RequestInventorySnapshot.h>
#include <Services/PendingInventorySave.h>
#include <Forms/TESObjectCELL.h>
#include <ExtraData/ExtraContainerChanges.h>
#include <Services/ObjectService.h>

#include <misc/ActorValueOwner.h>

ActorValueService::ActorValueService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
    , m_transport(aTransport)
{
    m_world.on_construct<LocalComponent>().connect<&ActorValueService::OnLocalComponentAdded>(this);
    m_dispatcher.sink<DisconnectedEvent>().connect<&ActorValueService::OnDisconnected>(this);
    m_dispatcher.sink<ActorRemovedEvent>().connect<&ActorValueService::OnActorRemoved>(this);
    m_dispatcher.sink<UpdateEvent>().connect<&ActorValueService::OnUpdate>(this);
    m_dispatcher.sink<NotifyActorValueChanges>().connect<&ActorValueService::OnActorValueChanges>(this);
    m_dispatcher.sink<NotifyActorMaxValueChanges>().connect<&ActorValueService::OnActorMaxValueChanges>(this);
    m_dispatcher.sink<HealthChangeEvent>().connect<&ActorValueService::OnHealthChange>(this);
    m_dispatcher.sink<NotifyHealthChangeBroadcast>().connect<&ActorValueService::OnHealthChangeBroadcast>(this);
    m_dispatcher.sink<NotifyDeathStateChange>().connect<&ActorValueService::OnDeathStateChange>(this);
}

void ActorValueService::CreateActorValuesComponent(const entt::entity aEntity, Actor* apActor) noexcept
{
    auto& actorValuesComponent = m_world.emplace_or_replace<ActorValuesComponent>(aEntity);

    for (int i = 0; i < ActorValueInfo::kActorValueCount; i++)
    {
        float value = apActor->GetActorValue(i);
        actorValuesComponent.CurrentActorValues.ActorValuesList.insert({i, value});
        float maxValue = apActor->GetActorPermanentValue(i);
        actorValuesComponent.CurrentActorValues.ActorMaxValuesList.insert({i, maxValue});
    }
}

void ActorValueService::OnLocalComponentAdded(entt::registry& aRegistry, const entt::entity aEntity) noexcept
{
    const auto& formIdComponent = aRegistry.get<FormIdComponent>(aEntity);
    Actor* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));

    if (pActor != NULL)
    {
        auto& localComponent = aRegistry.get<LocalComponent>(aEntity);
        localComponent.IsDead = pActor->IsDead();
        localComponent.IsWeaponDrawn = pActor->actorState.IsWeaponDrawn();
        CreateActorValuesComponent(aEntity, pActor);
    }
}

void ActorValueService::OnDisconnected(const DisconnectedEvent& acEvent) noexcept
{
    m_smallHealthChanges.clear();
    m_world.clear<ActorValuesComponent>();
}

void ActorValueService::OnActorRemoved(const ActorRemovedEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>();
    const uint32_t formId = acEvent.FormId;

    const auto it = std::find_if(
        std::begin(view), std::end(view),
        [view, formId](auto entity)
        {
            const auto& formIdComponent = view.get<FormIdComponent>(entity);

            return formIdComponent.Id == formId;
        });

    if (it != std::end(view))
        m_world.remove<ActorValuesComponent>(*it);
}

void ActorValueService::OnUpdate(const UpdateEvent& acEvent) noexcept
{
    if (!m_transport.IsOnline()) return;
    RunSmallHealthUpdates();
    RunDeathStateUpdates();
    RunActorValuesUpdates();
}

void ActorValueService::BroadcastActorValues() noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent, LocalComponent, ActorValuesComponent>();

    for (auto entity : view)
    {
        auto& formIdComponent = view.get<FormIdComponent>(entity);
        auto* pForm = TESForm::GetById(formIdComponent.Id);
        auto* pActor = Cast<Actor>(pForm);

        if (!pActor || pActor->IsDeleted() || pActor->IsStillLoading() ||
            !pActor->GetExtension() || pActor->GetExtension()->IsRemote()) continue;

        auto& localComponent = view.get<LocalComponent>(entity);
        auto& actorValuesComponent = view.get<ActorValuesComponent>(entity);

        RequestActorValueChanges requestValueChanges;
        requestValueChanges.Id = localComponent.Id;
        requestValueChanges.OwnershipEpoch = localComponent.OwnershipEpoch;
        RequestActorMaxValueChanges requestMaxValueChanges;
        requestMaxValueChanges.Id = localComponent.Id;
        requestMaxValueChanges.OwnershipEpoch = localComponent.OwnershipEpoch;

        bool isPlayer = pActor->GetExtension() && pActor->GetExtension()->IsPlayer();

        for (int i = 0; i < ActorValueInfo::kActorValueCount; i++)
        {
            if (isPlayer && i == ActorValueInfo::kDragonSouls)
                continue;
            
            float newValue = pActor->GetActorValue(i);
            float oldValue = actorValuesComponent.CurrentActorValues.ActorValuesList[i];
            if (std::isfinite(newValue) && newValue != oldValue)
                requestValueChanges.Values.insert({i, newValue});

            float newMaxValue = pActor->GetActorPermanentValue(i);
            float oldMaxValue = actorValuesComponent.CurrentActorValues.ActorMaxValuesList[i];
            if (std::isfinite(newMaxValue) && newMaxValue != oldMaxValue)
                requestMaxValueChanges.Values.insert({i, newMaxValue});
        }

        // Only accepted transmissions advance the corresponding baseline.
        // Retry failed absolute updates with fresh native data at the same cadence.
        if (!requestValueChanges.Values.empty() && m_transport.Send(requestValueChanges))
            for (const auto& [id,value]:requestValueChanges.Values)
                actorValuesComponent.CurrentActorValues.ActorValuesList[id]=value;

        if (!requestMaxValueChanges.Values.empty() && m_transport.Send(requestMaxValueChanges))
            for (const auto& [id,value]:requestMaxValueChanges.Values)
                actorValuesComponent.CurrentActorValues.ActorMaxValuesList[id]=value;
    }
}

void ActorValueService::OnHealthChange(const HealthChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    if (acEvent.RestoredPlayer && acEvent.HitteeId==0x14)
        m_world.ctx().at<PlayerService>().ObserveNativeRescueHeal();
    auto view = m_world.view<FormIdComponent>();

    const auto hitteeIt = std::find_if(std::begin(view), std::end(view), [id = acEvent.HitteeId, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (hitteeIt == std::end(view))
    {
        spdlog::warn("Health change event form id component not found, form id: {:X}", acEvent.HitteeId);
        return;
    }

    std::optional<uint32_t> serverIdRes = Utils::GetServerId(*hitteeIt);
    if (!serverIdRes.has_value())
    {
        spdlog::error("{}: failed to find server id", __FUNCTION__);
        return;
    }

    // The owner publishes an absolute value after engine processing. A queued owner hit
    // cannot be turned back into speculative damage if the reference has changed hands.
    if (const auto* pLocal = m_world.try_get<LocalComponent>(*hitteeIt))
    {
        Actor* pActor = Cast<Actor>(TESForm::GetById(acEvent.HitteeId));
        if (!pActor || pActor->IsDeleted() || pActor->IsDisabled() || pActor->IsStillLoading() ||
            !pActor->GetExtension() || pActor->GetExtension()->IsRemote()) return;
        if (!pActor->GetExtension()->IsPlayer())
        {
            PublishNpcLife(*pActor,pLocal->Id,pLocal->OwnershipEpoch);
            return;
        }
    }
    if (acEvent.SampleOwnerHealth)
        return;

    const uint32_t serverId = *serverIdRes;
    const uint32_t epoch = OwnershipSystem::GetOwnershipEpoch(m_world, *hitteeIt);
    if (epoch == 0 || !std::isfinite(acEvent.DeltaHealth))
        return;

    if (!acEvent.KeepAlive && acEvent.DeltaHealth > -1.0f && acEvent.DeltaHealth < 1.0f)
    {
        auto& pending = m_smallHealthChanges[serverId];
        if (pending.Epoch != epoch)
            pending = {epoch, 0.f};
        pending.Delta += acEvent.DeltaHealth;
        return;
    }

    RequestHealthChangeBroadcast requestHealthChange;
    requestHealthChange.Id = serverId;
    requestHealthChange.OwnershipEpoch = epoch;
    if (acEvent.KeepAlive && acEvent.DeltaHealth == 0.f)
        return;
    requestHealthChange.KeepAlive = acEvent.KeepAlive;
    requestHealthChange.DeltaHealth = acEvent.DeltaHealth;

    m_transport.Send(requestHealthChange);

    spdlog::debug("Sent out delta health through collection: {:X}:{:f}", serverId, acEvent.DeltaHealth);
}

void ActorValueService::PublishNpcLife(Actor& actor,uint32_t id,uint32_t epoch) const noexcept
{
    const float health=actor.GetActorValue(ActorValueInfo::kHealth);
    if (!epoch || !std::isfinite(health)) return;
    RequestActorValueChanges values{};
    values.Id=id;
    values.OwnershipEpoch=epoch;
    values.Values[ActorValueInfo::kHealth]=health;
    m_transport.Send(values);
    // Explicit native confirmation, including the case where a projected
    // lethal hit was actually a bleedout or the engine cancelled the hit.
    RequestDeathStateChange life{};
    life.Id=id;
    life.OwnershipEpoch=epoch;
    life.IsDead=actor.IsDead();
    m_transport.Send(life);
}

void ActorValueService::RunSmallHealthUpdates(bool flush) noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenUpdates = 250ms;

    const auto now = std::chrono::steady_clock::now();
    if (!flush && now - lastSendTimePoint < cDelayBetweenUpdates)
        return;

    lastSendTimePoint = now;

    if (!m_smallHealthChanges.empty())
    {
        for (auto& value : m_smallHealthChanges)
        {
            RequestHealthChangeBroadcast requestHealthChange;
            requestHealthChange.Id = value.first;
            requestHealthChange.OwnershipEpoch = value.second.Epoch;
            requestHealthChange.DeltaHealth = value.second.Delta;

            m_transport.Send(requestHealthChange);

            spdlog::debug("Sent out delta health through timer, {:X}:{:f}", value.first, value.second.Delta);
        }

        m_smallHealthChanges.clear();
    }
}

void ActorValueService::RunDeathStateUpdates() noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenUpdates = 250ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenUpdates)
        return;

    lastSendTimePoint = now;

    auto localView = m_world.view<FormIdComponent, LocalComponent>();

    for (auto entity : localView)
    {
        const auto& formIdComponent = localView.get<FormIdComponent>(entity);
        Actor* const pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
        if (!pActor || pActor->IsDeleted() || pActor->IsStillLoading() ||
            !pActor->GetExtension() || pActor->GetExtension()->IsRemote()) continue;

        auto& localComponent = localView.get<LocalComponent>(entity);

        bool isDead = pActor->IsDead();
        if (isDead != localComponent.IsDead)
        {
            spdlog::info("Sending death state {} for local actor {:X}, server id: {:X}", isDead, pActor->formID, localComponent.Id);

            RequestDeathStateChange requestChange;
            requestChange.Id = localComponent.Id;
            requestChange.OwnershipEpoch = localComponent.OwnershipEpoch;
            requestChange.IsDead = isDead;

            // Local resurrection invalidates the old corpse evidence even
            // if the network is temporarily unable to accept the update.
            if(!isDead&&PendingInventorySave::Has(pActor->formID))PendingInventorySave::Erase(pActor->formID);
            if (!m_transport.Send(requestChange)) continue;
            localComponent.IsDead=isDead;
            if(isDead&&!pActor->IsTemporary()&&
               !pActor->GetExtension()->IsPlayer()&&!pActor->IsCommandedActor()&&!pActor->IsStillLoading())
            {
                auto* cell=pActor->GetParentCellEx();
                auto* changes=cell&&cell->IsAttached()?pActor->GetContainerChanges():nullptr;
                // This update follows the runner's native inventory events.
                // Send actual native death stock, not the pre-death server bag.
                if(cell&&cell->IsAttached()&&changes&&changes->entries)
                {
                    RequestInventorySnapshot snapshot{};
                    snapshot.ServerId=localComponent.Id;snapshot.OwnershipEpoch=localComponent.OwnershipEpoch;
                    snapshot.HasNativeInventory=true;snapshot.CurrentInventory=pActor->GetActorInventory();
                    m_transport.Send(snapshot);
                }
            }
        }
    }
}

void ActorValueService::RunActorValuesUpdates() noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenUpdates = 1000ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenUpdates)
        return;

    lastSendTimePoint = now;

    // A later delta must never reapply damage already in this absolute sample.
    RunSmallHealthUpdates(true);
    BroadcastActorValues();
}

void ActorValueService::OnHealthChangeBroadcast(const NotifyHealthChangeBroadcast& acMessage) const noexcept
{
    const auto entity=Utils::FindEntityByServerId(acMessage.Id);
    if (!entity || !acMessage.OwnershipEpoch || OwnershipSystem::GetOwnershipEpoch(m_world,*entity)!=acMessage.OwnershipEpoch ||
        !std::isfinite(acMessage.DeltaHealth)) return;
    auto* actor=Utils::GetByServerId<Actor>(acMessage.Id);
    if (!actor || actor->IsDeleted() || actor->IsDisabled() || actor->IsStillLoading() ||
        !actor->GetNiNode() || !actor->GetExtension() ||
        actor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
        m_world.any_of<WaitingFor3D>(*entity)) return;
    const auto* extension=actor->GetExtension();
    const float current=actor->GetActorValue(ActorValueInfo::kHealth);
    if (!std::isfinite(current)) return;
    float next=current+acMessage.DeltaHealth;
    if (!std::isfinite(next)) return;
    if (extension->IsPlayer())
    {
        // Only the real player enters native bleedout. A lethal delta on
        // a clone would trigger ragdoll before its movement sample arrives.
        if(extension->IsRemote())next=std::max(1.f,next);
        actor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE,ActorValueInfo::kHealth,next);
        return;
    }
    // NPC damage is applied by its current simulator, not independently
    // on every replica. Only the simulator publishes the native outcome.
    if (!m_world.all_of<LocalComponent>(*entity) || extension->IsRemote()) return;
    if (actor->IsDead())
    {
        PublishNpcLife(*actor,acMessage.Id,acMessage.OwnershipEpoch);
        return;
    }
    // Ordinary enemies can bleed out before dying. Only a native duel
    // or the simulator's essential flag can protect them from a finisher.
    const bool keepAlive=acMessage.KeepAlive || actor->IsEssential() ||
        CharacterService::IsNativeBrawlOpponent(actor->formID);
    if (keepAlive)
        next=std::max(std::min(current,1.f),next);
    actor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE,ActorValueInfo::kHealth,next);
    if (!keepAlive && acMessage.DeltaHealth<0.f && !actor->IsDead() &&
        actor->GetActorValue(ActorValueInfo::kHealth)<=0.f)
        actor->Kill();
    PublishNpcLife(*actor,acMessage.Id,acMessage.OwnershipEpoch);
    if (acMessage.DeltaHealth<0.f && current<=-acMessage.DeltaHealth)
        RuntimeDiagnostics::RecordLazy("npc_finisher",[&]{return fmt::format(
            "entity={} epoch={} hp={} delta={} duelHint={} protected={} after={} dead={}",
            acMessage.Id,acMessage.OwnershipEpoch,current,acMessage.DeltaHealth,acMessage.KeepAlive,
            keepAlive,actor->GetActorValue(ActorValueInfo::kHealth),actor->IsDead());});
}

void ActorValueService::OnActorValueChanges(const NotifyActorValueChanges& acMessage) const noexcept
{
    m_world.GetCharacterService().UpdatePendingActorValues(acMessage);
    const auto entity=Utils::FindEntityByServerId(acMessage.Id);
    if (!entity || !acMessage.OwnershipEpoch) return;
    auto* remote=m_world.try_get<RemoteComponent>(*entity);
    if (!remote || remote->OwnershipEpoch!=acMessage.OwnershipEpoch) return;
    if (auto* waiting=m_world.try_get<WaitingFor3D>(*entity))
    {
        for (const auto& [key,value]:acMessage.Values)
            if (key<ActorValueInfo::kActorValueCount && std::isfinite(value) && key!=ActorValueInfo::kDragonSouls)
            {
                waiting->SpawnRequest.InitialActorValues.ActorValuesList[key]=value;
                if (key==ActorValueInfo::kHealth) remote->LastHealth=value;
            }
        // NPCs receive these values when their current native base is ready,
        // not during the disable/rebuild of an old leveled template.
        if (!waiting->SpawnRequest.IsPlayer) return;
    }
    const auto* form=m_world.try_get<FormIdComponent>(*entity);
    auto* actor=form?Cast<Actor>(TESForm::GetById(form->Id)):nullptr;
    for (const auto& [key,value]:acMessage.Values)
    {
        if (key>=ActorValueInfo::kActorValueCount || !std::isfinite(value) || key==ActorValueInfo::kDragonSouls) continue;
        if (key==ActorValueInfo::kHealth)
        {
            remote->LastHealth=value;
            if (actor && !actor->IsDeleted() && !actor->IsDisabled() && !actor->IsStillLoading() && actor->GetNiNode() && actor->GetExtension() &&
                !actor->GetExtension()->IsPlayer() && !actor->IsDead() && value>0.f)
                actor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE,key,value);
            continue; // only the explicit native life state can confirm death
        }
        if (!actor || actor->IsDeleted() || actor->IsDisabled() || actor->IsStillLoading() || !actor->GetNiNode()) continue;
        if (key==ActorValueInfo::kStamina || key==ActorValueInfo::kMagicka)
            actor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE,key,value);
        else actor->SetActorValue(key,value);
    }
}

void ActorValueService::OnActorMaxValueChanges(const NotifyActorMaxValueChanges& acMessage) const noexcept
{
    m_world.GetCharacterService().UpdatePendingActorMaxValues(acMessage);
    const auto entity=Utils::FindEntityByServerId(acMessage.Id);
    if (!entity || !acMessage.OwnershipEpoch || m_world.any_of<LocalComponent>(*entity)) return;
    const auto* remote=m_world.try_get<RemoteComponent>(*entity);
    // A scalar max update is not an authoritative handoff snapshot.
    if (!remote || remote->OwnershipEpoch!=acMessage.OwnershipEpoch) return;
    if (auto* waiting=m_world.try_get<WaitingFor3D>(*entity))
    {
        for (const auto& [key,value]:acMessage.Values)
            if (key<ActorValueInfo::kActorValueCount && std::isfinite(value) && key!=ActorValueInfo::kDragonSouls)
                waiting->SpawnRequest.InitialActorValues.ActorMaxValuesList[key]=value;
        if (!waiting->SpawnRequest.IsPlayer) return;
    }
    const auto* form=m_world.try_get<FormIdComponent>(*entity);
    auto* actor=form?Cast<Actor>(TESForm::GetById(form->Id)):nullptr;
    if (!actor || actor->IsDeleted() || actor->IsDisabled() || actor->IsStillLoading() || !actor->GetNiNode()) return;
    for (const auto& [key,value]:acMessage.Values)
    {
        if (key>=ActorValueInfo::kActorValueCount || !std::isfinite(value) || key==ActorValueInfo::kDragonSouls) continue;
        actor->ForceActorValue(ActorValueOwner::ForceMode::PERMANENT,key,value);
    }
}

void ActorValueService::OnDeathStateChange(const NotifyDeathStateChange& acMessage) const noexcept
{
    m_world.GetCharacterService().UpdatePendingDeathState(acMessage);
    const auto entity=Utils::FindEntityByServerId(acMessage.Id);
    if (!entity || !acMessage.OwnershipEpoch) return;
    auto* remote=m_world.try_get<RemoteComponent>(*entity);
    if (!remote || remote->OwnershipEpoch!=acMessage.OwnershipEpoch) return;
    if (auto* waiting=m_world.try_get<WaitingFor3D>(*entity))
    {
        remote->PendingDeath.reset();
        const bool changed=waiting->SpawnRequest.IsDead!=acMessage.IsDead;
        waiting->SpawnRequest.IsDead=acMessage.IsDead;
        if (changed || acMessage.IsDead)
        {
            waiting->SpawnRequest.ActionsToReplay={};
            if (auto* animation=m_world.try_get<RemoteAnimationComponent>(*entity))
            {
                animation->TimePoints.clear();
                animation->ReplayCount=0;
                animation->ResetAnimationGraphForReplay=false;
            }
        }
        return;
    }
    remote->PendingDeath=RemoteComponent::DeferredDeath{acMessage.OwnershipEpoch,acMessage.IsDead};
    const auto* form=m_world.try_get<FormIdComponent>(*entity);
    auto* actor=form?Cast<Actor>(TESForm::GetById(form->Id)):nullptr;
    m_world.GetCharacterService().ApplyPendingReplicaDeath(*entity,actor);
}
