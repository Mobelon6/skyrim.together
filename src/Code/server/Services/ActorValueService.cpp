#include <Structs/ObjectData.h>
#include <cmath>
#include <Game/Player.h>
#include <Components.h>
#include <Messages/RequestActorValueChanges.h>
#include <Messages/RequestActorMaxValueChanges.h>
#include <Messages/RequestHealthChangeBroadcast.h>
#include <Messages/RequestDeathStateChange.h>
#include <Services/ActorValueService.h>
#include <World.h>
#include <GameServer.h>
#include <Messages/NotifyActorValueChanges.h>
#include <Messages/NotifyActorMaxValueChanges.h>
#include <Messages/NotifyHealthChangeBroadcast.h>
#include <Messages/NotifyDeathStateChange.h>

ActorValueService::ActorValueService(World& aWorld, entt::dispatcher& aDispatcher) noexcept
    : m_world(aWorld)
{
    m_updateHealthConnection = aDispatcher.sink<PacketEvent<RequestActorValueChanges>>().connect<&ActorValueService::OnActorValueChanges>(this);
    m_updateMaxValueConnection = aDispatcher.sink<PacketEvent<RequestActorMaxValueChanges>>().connect<&ActorValueService::OnActorMaxValueChanges>(this);
    m_updateDeltaHealthConnection = aDispatcher.sink<PacketEvent<RequestHealthChangeBroadcast>>().connect<&ActorValueService::OnHealthChangeBroadcast>(this);
    m_deathStateConnection = aDispatcher.sink<PacketEvent<RequestDeathStateChange>>().connect<&ActorValueService::OnDeathStateChange>(this);
}

void ActorValueService::OnActorValueChanges(const PacketEvent<RequestActorValueChanges>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    auto actorValuesView = m_world.view<ActorValuesComponent, OwnerComponent>();

    auto it = actorValuesView.find(static_cast<entt::entity>(message.Id));

    if (it == actorValuesView.end() || !actorValuesView.get<OwnerComponent>(*it).IsCurrentOwner(acMessage.pPlayer, message.OwnershipEpoch))
        return;

    auto& actorValuesComponent = actorValuesView.get<ActorValuesComponent>(*it);
    for (auto& [id, value] : message.Values)
    {
        actorValuesComponent.CurrentActorValues.ActorValuesList[id] = value;
    }

    NotifyActorValueChanges notify;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.Id = acMessage.Packet.Id;
    notify.Values = acMessage.Packet.Values;

    const entt::entity cEntity = static_cast<entt::entity>(message.Id);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.pPlayer))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void ActorValueService::OnActorMaxValueChanges(const PacketEvent<RequestActorMaxValueChanges>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    auto actorValuesView = m_world.view<ActorValuesComponent, OwnerComponent>();

    auto it = actorValuesView.find(static_cast<entt::entity>(message.Id));

    if (it == actorValuesView.end() || !actorValuesView.get<OwnerComponent>(*it).IsCurrentOwner(acMessage.pPlayer, message.OwnershipEpoch))
        return;

    auto& actorValuesComponent = actorValuesView.get<ActorValuesComponent>(*it);
    for (auto& [id, value] : message.Values)
    {
        actorValuesComponent.CurrentActorValues.ActorMaxValuesList[id] = value;
    }

    NotifyActorMaxValueChanges notify;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.Id = message.Id;
    notify.Values = message.Values;

    const entt::entity cEntity = static_cast<entt::entity>(message.Id);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.pPlayer))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void ActorValueService::OnHealthChangeBroadcast(const PacketEvent<RequestHealthChangeBroadcast>& acMessage) const noexcept
{
    const auto& message=acMessage.Packet;
    const auto entity=static_cast<entt::entity>(message.Id);
    auto view=m_world.view<ActorValuesComponent,OwnerComponent,CharacterComponent,CellIdComponent>();
    const auto it=view.find(entity);
    if (it==view.end() || !message.OwnershipEpoch || !std::isfinite(message.DeltaHealth)) return;
    const auto& owner=view.get<OwnerComponent>(*it);
    const auto& character=view.get<CharacterComponent>(*it);
    if (!owner.GetOwner() || owner.OwnershipEpoch!=message.OwnershipEpoch) return;
    NotifyHealthChangeBroadcast notify{};
    notify.Id=message.Id;
    notify.OwnershipEpoch=message.OwnershipEpoch;
    notify.DeltaHealth=message.DeltaHealth;
    notify.KeepAlive=message.KeepAlive;
    if (!character.IsPlayer())
    {
        // The hitter's replica reports the hit, but only the simulator
        // changes the authoritative HP and publishes its native life state.
        if (owner.GetOwner()==acMessage.pPlayer || !view.get<CellIdComponent>(*it).IsInRange(acMessage.pPlayer->GetCellComponent(),character.IsDragon())) return;
        owner.GetOwner()->Send(notify);
        return;
    }
    if (!owner.IsCurrentOwner(acMessage.pPlayer,message.OwnershipEpoch)) return;
    auto& health=view.get<ActorValuesComponent>(*it).CurrentActorValues.ActorValuesList[24];
    if (std::isfinite(health+message.DeltaHealth)) health+=message.DeltaHealth;
    GameServer::Get()->SendToPlayersInRange(notify,entity,acMessage.pPlayer);
}

void ActorValueService::OnDeathStateChange(const PacketEvent<RequestDeathStateChange>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    auto characterView = m_world.view<CharacterComponent, OwnerComponent>();

    const auto it = characterView.find(static_cast<entt::entity>(message.Id));

    if (it == characterView.end() || !characterView.get<OwnerComponent>(*it).IsCurrentOwner(acMessage.pPlayer, message.OwnershipEpoch))
        return;

    auto& characterComponent = characterView.get<CharacterComponent>(*it);
    if (characterComponent.IsDead()!=message.IsDead)
    {
        if (auto* animation=m_world.try_get<AnimationComponent>(static_cast<entt::entity>(message.Id)))
            animation->ActionsReplayCache.Clear();
        if (auto* inventory=m_world.try_get<InventoryComponent>(static_cast<entt::entity>(message.Id));
            inventory && !characterComponent.IsPlayer() && !characterComponent.IsPlayerSummon())
        {
            inventory->CorpseInventoryBasis=ObjectData::LiveInventory;
            // A life transition does not establish the completed native
            // death inventory. Wait for the owner's actual snapshot.
            inventory->NativeInventoryKnown=false;
        }
    }
    characterComponent.SetDead(message.IsDead);
    if (message.IsDead && !characterComponent.IsPlayer())
    {
        // Release simulation priority, not the native follower alias/right.
        // A dead reference cannot be in a live brawl or guard interaction.
        auto& owner=characterView.get<OwnerComponent>(*it);
        owner.NativeBrawl=owner.NativeFollower=owner.NativeGuard=false;
    }
    spdlog::debug("Updating death state {:x}:{}", message.Id, message.IsDead);

    NotifyDeathStateChange notify;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.Id = message.Id;
    notify.IsDead = message.IsDead;

    const entt::entity cEntity = static_cast<entt::entity>(message.Id);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.pPlayer))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}
