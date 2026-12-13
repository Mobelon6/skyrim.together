#include <Structs/ObjectData.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include "InventoryService.h"

#include <Components.h>
#include <World.h>
#include <GameServer.h>
#include <Services/ObjectService.h>
#include <Services/CharacterService.h>
#include <SharedContainerDelta.h>

#include <Messages/NotifyObjectInventoryChanges.h>
#include <Messages/RequestInventoryChanges.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/RequestInventorySnapshot.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Messages/RequestEquipmentChanges.h>
#include <Messages/NotifyEquipmentChanges.h>
#include <Messages/DrawWeaponRequest.h>

#include <Setting.h>
#include <Events/PlayerLeaveEvent.h>
#include <climits>
#include <cmath>
namespace
{
Console::Setting bEnableItemDrops{"Gameplay:bEnableItemDrops", "Syncs native dropped items by players", true};
}

InventoryService::InventoryService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_leaveConnection=aDispatcher.sink<PlayerLeaveEvent>().connect<&InventoryService::OnPlayerLeave>(this);
    m_inventoryChangeConnection = aDispatcher.sink<PacketEvent<RequestInventoryChanges>>().connect<&InventoryService::OnInventoryChanges>(this);
    m_inventorySnapshotConnection = aDispatcher.sink<PacketEvent<RequestInventorySnapshot>>().connect<&InventoryService::OnInventorySnapshot>(this);
    m_equipmentChangeConnection = aDispatcher.sink<PacketEvent<RequestEquipmentChanges>>().connect<&InventoryService::OnEquipmentChanges>(this);
    m_drawWeaponConnection = aDispatcher.sink<PacketEvent<DrawWeaponRequest>>().connect<&InventoryService::OnWeaponDrawnRequest>(this);
}

void InventoryService::OnPlayerLeave(const PlayerLeaveEvent& event) noexcept
{
    bool another=false;
    for (auto* peer:m_world.GetPlayerManager()) if (peer&&peer!=event.pPlayer) {another=true;break;}
    if (!another) {m_liveDrops.clear();m_placedMotion.clear();}
    else if (event.pPlayer) ResetPlayerWorld(event.pPlayer->GetId());
}

void InventoryService::ResetPlayerWorld(uint32_t player) noexcept
{
    for(auto it=m_placedMotion.begin();it!=m_placedMotion.end();)
        if(it->second.Mover==player) it=m_placedMotion.erase(it);else ++it;
    for (auto& [id,stack]:m_liveDrops)
        if (stack.Mover==player) {stack.Mover=0;stack.MotionUntil=0;}
}

// A delayed final pose can finish the last grab after a stall. It cannot
// claim an idle stack, displace another player or renew an expired lease.
static bool AcceptDropMotion(uint8_t phase,uint32_t sender,uint32_t mover,uint64_t now,uint64_t until) noexcept
{
    if(!sender)return false;
    if(phase==LiveDropWire::Held)return !mover || mover==sender || now>=until;
    return mover==sender && (phase==LiveDropWire::Released ||
        (phase==LiveDropWire::Settling && now<until));
}

void InventoryService::OnInventoryChanges(const PacketEvent<RequestInventoryChanges>& acMessage) noexcept
{
    auto& message = acMessage.Packet;

    auto view = m_world.view<InventoryComponent>();

    auto entity=static_cast<entt::entity>(message.ServerId);
    if (message.ContainerId)
    {
        if (message.ContainerId.ModId==0xffffffffu || message.OwnershipEpoch || message.Drop ||
            message.Item.IsQuestItem || message.Ground.Token || message.Ground.Motion!=LiveDropWire::None) return;
        auto objects=m_world.view<FormIdComponent,ObjectComponent,InventoryComponent>();
        const auto found=std::find_if(objects.begin(),objects.end(),[&](auto candidate)
        {return objects.get<FormIdComponent>(candidate).Id==message.ContainerId;});
        if (found==objects.end())
        {
            m_world.ctx().at<ObjectService>().ApplyRetiredInventoryDelta(message.ContainerId,message.Item,acMessage.pPlayer);
            return;
        }
        entity=*found;
        if (!objects.get<ObjectComponent>(entity).InventoryGeneration) return;
    }

    const auto it = view.find(entity);

    if (it == view.end())
        return;

    bool isRemoteNpcInteraction = false;

    const auto* pOwnerComponent = m_world.try_get<OwnerComponent>(*it);
    if (pOwnerComponent)
    {
        const auto* pOwner = pOwnerComponent->GetOwner();
        if (pOwnerComponent->OwnershipEpoch != message.OwnershipEpoch)
        {
            const uint32_t ownerId = pOwner ? pOwner->GetId() : 0;
            spdlog::debug(
                "Rejected inventory change from player {:X} for actor {:X} at stale epoch {}; current owner is {:X} at epoch {}",
                acMessage.pPlayer->GetId(), message.ServerId, message.OwnershipEpoch, ownerId, pOwnerComponent->OwnershipEpoch);
            return;
        }

        if (pOwner != acMessage.pPlayer)
        {
            const auto* pCharacterComponent = m_world.try_get<CharacterComponent>(*it);
            const auto* pCellComponent = m_world.try_get<CellIdComponent>(*it);
            // A non-owner may still change an NPC's inventory through normal gameplay interactions
            // such as pickpocketing or looting. The epoch and range checks keep the interaction tied
            // to the currently visible incarnation of that NPC.
            isRemoteNpcInteraction = pOwner && pCharacterComponent && pCellComponent && !pCharacterComponent->IsPlayer()
                && acMessage.pPlayer->GetCellComponent().IsInRange(*pCellComponent, pCharacterComponent->IsDragon());

            if (!isRemoteNpcInteraction)
            {
                const uint32_t ownerId = pOwner ? pOwner->GetId() : 0;
                spdlog::debug(
                    "Rejected inventory change from player {:X} for actor {:X} because it is owned by player {:X}", acMessage.pPlayer->GetId(), message.ServerId, ownerId);
                return;
            }
        }
    }
    else if (message.OwnershipEpoch != 0)
    {
        spdlog::warn(
            "Rejected inventory change from player {:X} because object {:X} unexpectedly carried ownership epoch {}",
            acMessage.pPlayer->GetId(), message.ServerId, message.OwnershipEpoch);
        return;
    }

    if (!message.Item.BaseId||message.Item.Count==INT32_MIN) return;
    const auto* character=m_world.try_get<CharacterComponent>(*it);
    const bool ownPlayer=character&&character->IsPlayer()&&pOwnerComponent&&
        pOwnerComponent->GetOwner()==acMessage.pPlayer;
    const auto& ground=message.Ground;
    const auto& location=acMessage.pPlayer->GetCellComponent();
    const auto sameSpace=[&](const LiveDropWire& placement)
    {
        return placement.World==location.WorldSpaceId&&
            (placement.World||placement.Cell==location.Cell);
    };
    if(ground.Motion==LiveDropWire::Restore)
    {
        if(!bEnableItemDrops||!ownPlayer||message.Drop||message.Item.Count||ground.PreviousRemaining||
           !ground.ValidPlacement()||!ground.Remaining||ground.Remaining>32767||!sameSpace(ground)||
           ground.Cell!=location.Cell)return;
        auto it=m_liveDrops.find(ground.Token);
        if(it==m_liveDrops.end())
        {
            if(m_liveDrops.size()>=65536)return;
            auto current=ground;current.Motion=LiveDropWire::None;
            m_liveDrops.emplace(ground.Token,LiveStack{message.Item.BaseId,current});
            return; // observation, never a new drop or backpack credit
        }
        auto& current=it->second;
        if(current.Base!=message.Item.BaseId||current.Ground.Cell!=ground.Cell||
           current.Ground.World!=ground.World)return;
        if(current.Ground.Remaining==ground.Remaining)return;
        if(!current.Ambiguous&&current.PickupBaseline==ground.Remaining&&current.Ground.Remaining<ground.Remaining)
        {
            // A confirmed pickup in this live session can retire only the
            // positively identified restored native copy, not a new item.
            NotifyInventoryChanges status{};
            status.Ground=current.Ground;
            status.Ground.PreviousRemaining=ground.Remaining;
            acMessage.pPlayer->Send(status);
        }
        else current.Ambiguous=true; // differing saved counts: no guessed debit
        return;
    }
    if (ground.Motion!=LiveDropWire::None)
    {
        const bool placed=ground.IsPlaced();
        if (!bEnableItemDrops||!ownPlayer||message.Drop||message.Item.Count||!ground.ValidPlacement()||
            !ground.Remaining||ground.PreviousRemaining||(!placed&&ground.Motion>LiveDropWire::Released)||!sameSpace(ground)) return;
        const auto* actorMove=m_world.try_get<MovementComponent>(static_cast<entt::entity>(message.ServerId));
        if(!actorMove)return;
        const auto delta=static_cast<const glm::vec3&>(ground.Position)-actorMove->Position;
        const auto distance=glm::dot(delta,delta);
        if (!std::isfinite(distance)||distance>1536.f*1536.f) return;
        const auto phase=placed?uint8_t(ground.Motion-LiveDropWire::PlacedHeld+LiveDropWire::Held):ground.Motion;
        const auto now=GameServer::Get()->GetTick();
        auto& motions=placed?m_placedMotion:m_liveDrops;
        if(placed)
        {
            if(ground.PlacedId().ModId==0xffffffffu || !ground.PlacedId().BaseId || ground.Remaining>32767)return;
            if(phase==LiveDropWire::Held&&!motions.contains(ground.Token))
            {
                for(auto old=motions.begin();old!=motions.end();)
                    if(now>=old->second.MotionUntil)old=motions.erase(old);else ++old;
                if(motions.size()>=64)return;
                motions.emplace(ground.Token,LiveStack{message.Item.BaseId,ground});
            }
        }
        auto motionIt=motions.find(ground.Token);
        if(motionIt==motions.end())return;
        auto& stack=motionIt->second;
        if (stack.Ambiguous||stack.Base!=message.Item.BaseId||stack.Ground.Remaining!=ground.Remaining||
            stack.Ground.Cell!=ground.Cell||stack.Ground.World!=ground.World) return;
        const auto sender=acMessage.pPlayer->GetId();
        if(!AcceptDropMotion(phase,sender,stack.Mover,now,stack.MotionUntil))return;
        if(phase==LiveDropWire::Released || (phase==LiveDropWire::Held && stack.Mover!=sender))
            RuntimeDiagnostics::RecordLazy("drop_motion_accepted",[&]{return fmt::format(
                "token={} player={} phase={}",ground.Token,sender,static_cast<unsigned>(phase));});
        stack.Ground=ground;
        stack.Ground.Motion=LiveDropWire::None; // ordinary count state is distinct
        stack.Mover=phase==LiveDropWire::Released?0:sender;
        stack.MotionUntil=stack.Mover?now+1500:0;
        NotifyInventoryChanges notice{};
        notice.Ground=ground;
        if(placed)notice.Item.BaseId=message.Item.BaseId;
        if (phase==LiveDropWire::Released)
        {
            if(placed)motions.erase(motionIt);
            for (auto* peer:m_world.GetPlayerManager()) if (peer&&peer!=acMessage.pPlayer) peer->Send(notice);
        }
        else GameServer::Get()->SendToPlayersInRange(notice,static_cast<entt::entity>(message.ServerId),acMessage.GetSender());
        return; // pose only, never modify an inventory
    }
    if (!message.Item.Count) return;
    if(ground.Token)RuntimeDiagnostics::RecordLazy("drop_request",[&]{return fmt::format(
        "token={} player={} entity={} epoch={} base={} mod={} count={} drop={}",ground.Token,
        acMessage.pPlayer->GetId(),message.ServerId,message.OwnershipEpoch,message.Item.BaseId.BaseId,
        message.Item.BaseId.ModId,message.Item.Count,message.Drop);});
    bool publishDrop=false;
    if (bEnableItemDrops&&ownPlayer&&ground.Token&&!message.Item.IsQuestItem)
    {
        if (message.Drop&&message.Item.Count<0&&ComparableSharedItem(message.Item,true)&&
            ground.ValidPlacement()&&sameSpace(ground)&&ground.Cell==location.Cell&&
            !ground.PreviousRemaining&&ground.Remaining<=32767&&
            ground.Remaining==static_cast<uint32_t>(-message.Item.Count))
        {
            if (m_liveDrops.contains(ground.Token)) return;
            if (m_liveDrops.size()<65536)
                publishDrop=m_liveDrops.emplace(ground.Token,LiveStack{message.Item.BaseId,ground}).second;
        }
        else if (!message.Drop&&message.Item.Count>0)
        {
            auto it=m_liveDrops.find(ground.Token);
            // A player can pick up a restored item before its first ready
            // frame report. The native pre-pickup observation is sufficient
            // to register its identity, never to materialize another copy.
            if(it==m_liveDrops.end()&&m_liveDrops.size()<65536&&ground.ValidPlacement()&&
               ground.Remaining&&ground.Remaining<=32767&&!ground.PreviousRemaining&&sameSpace(ground))
                it=m_liveDrops.emplace(ground.Token,LiveStack{message.Item.BaseId,ground}).first;
            if (it!=m_liveDrops.end()&&!it->second.Ambiguous&&it->second.Base==message.Item.BaseId&&
                sameSpace(it->second.Ground)&&it->second.Ground.Cell==ground.Cell&&
                it->second.Ground.World==ground.World&&it->second.Ground.Remaining==ground.Remaining&&
                static_cast<uint32_t>(message.Item.Count)<=ground.Remaining)
            {
                auto& stack=it->second.Ground;
                const auto count=static_cast<uint32_t>(message.Item.Count);
                const auto before=stack.Remaining;
                stack.Remaining-=count;
                RuntimeDiagnostics::RecordLazy("drop_pickup_applied",[&]{return fmt::format(
                    "token={} player={} previous={} count={} remaining={}",ground.Token,
                    acMessage.pPlayer->GetId(),before,count,stack.Remaining);});
                if(!it->second.PickupBaseline)it->second.PickupBaseline=before;
                if (!stack.Remaining) {it->second.Mover=0;it->second.MotionUntil=0;}
                NotifyInventoryChanges status{};
                status.Ground=stack;
                status.Ground.PreviousRemaining=before;
                // Status can retire a saved reference outside the picker grid;
                // it never adds items to anyone's inventory.
                for (auto* peer:m_world.GetPlayerManager()) if (peer) peer->Send(status);
            }
        }
    }
    // Preserve actual native credits; never guess which backpack item to
    // remove in the event of concurrent acquisition.
    auto& inventoryComponent = view.get<InventoryComponent>(*it);
    auto* container=m_world.try_get<ObjectComponent>(*it);
    const bool sharedContainer=container&&container->InventoryGeneration;
    auto appliedItem=message.Item;
    if (sharedContainer)
    {
        appliedItem.Count=ApplySharedContainerDelta(inventoryComponent.Content,message.Item);
        if (!appliedItem.Count) return;
        container->InventoryBasis=ObjectData::LiveInventory;
    }
    else
    {
        const auto* placed=m_world.try_get<FormIdComponent>(entity);
        if (placed && placed->Id && placed->Id.ModId!=0xffffffffu &&
            character && !character->IsPlayer() && character->IsDead() && !character->IsPlayerSummon() &&
            inventoryComponent.NativeInventoryKnown && message.Item.Count)
        {
            NormalizeCorpseItems(inventoryComponent.Content);
            appliedItem.ExtraWorn=appliedItem.ExtraWornLeft=false;
            appliedItem.Count=ApplySharedContainerDelta(inventoryComponent.Content,appliedItem);
            if (!appliedItem.Count) return;
            inventoryComponent.CorpseInventoryBasis=ObjectData::LiveInventory;
            m_world.ctx().at<CharacterService>().PublishCorpseInventory(entity,acMessage.pPlayer);
            return;
        }
        inventoryComponent.Content.AddOrRemoveEntry(message.Item);
    }
    // Merchant stock can live in a hidden cell outside either player's
    // grid. Send canonical stock once, never both an ECS delta and snapshot.
    if (sharedContainer && container->VendorInventory)
    {
        m_world.ctx().at<ObjectService>().PublishInventory(*it,acMessage.pPlayer,true);
        return;
    }
    if (!message.UpdateClients && !isRemoteNpcInteraction)
    {
        if (sharedContainer) m_world.ctx().at<ObjectService>().PublishInventory(*it,acMessage.pPlayer,true);
        return;
    }

    NotifyInventoryChanges notify;
    notify.ServerId = World::ToInteger(entity);
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.Item = appliedItem;
    if (sharedContainer)
    {
        notify.ContainerId=m_world.get<FormIdComponent>(entity).Id;
        notify.ContainerGeneration=container->InventoryGeneration;
    }

    notify.Drop=publishDrop;
    if (publishDrop) notify.Ground=ground;
    if(ground.Token)RuntimeDiagnostics::RecordLazy("drop_relay_decision",[&]{return fmt::format(
        "token={} player={} entity={} epoch={} count={} projected_drop={}",ground.Token,
        acMessage.pPlayer->GetId(),message.ServerId,message.OwnershipEpoch,appliedItem.Count,publishDrop);});

    const entt::entity cOrigin = entity;
    if (!GameServer::Get()->SendToPlayersInRange(notify, cOrigin, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
    if (sharedContainer) m_world.ctx().at<ObjectService>().PublishInventory(cOrigin,acMessage.pPlayer);
}

void InventoryService::OnInventorySnapshot(const PacketEvent<RequestInventorySnapshot>& acMessage) noexcept
{
    auto& message = acMessage.Packet;

    auto view = m_world.view<InventoryComponent, OwnerComponent>();

    const auto it = view.find(static_cast<entt::entity>(message.ServerId));

    if (it == view.end())
        return;

    const auto& ownerComponent = view.get<OwnerComponent>(*it);
    if (!ownerComponent.IsCurrentOwner(acMessage.pPlayer, message.OwnershipEpoch))
    {
        const uint32_t ownerId = ownerComponent.GetOwner() ? ownerComponent.GetOwner()->GetId() : 0;
        spdlog::debug(
            "Rejected inventory snapshot from player {:X} for actor {:X}; current owner is {:X} and requested epoch {} does not match {}",
            acMessage.pPlayer->GetId(), message.ServerId, ownerId, message.OwnershipEpoch, ownerComponent.OwnershipEpoch);
        return;
    }

    auto& inventory=view.get<InventoryComponent>(*it);
    const auto* actor=m_world.try_get<CharacterComponent>(*it);
    const auto* form=m_world.try_get<FormIdComponent>(*it);
    const bool placedCorpse=actor&&actor->IsDead()&&!actor->IsPlayer()&&!actor->IsPlayerSummon()&&
        form&&form->Id&&form->Id.ModId!=0xffffffffu;
    if(placedCorpse&&!KnownCorpseStock(message.CurrentInventory,message.HasNativeInventory))
        return; // unavailable or invalid snapshot cannot overwrite the known remainder
    if (const auto* character=m_world.try_get<CharacterComponent>(*it);
        character && !character->IsPlayer() && character->IsDead() &&
        inventory.NativeInventoryKnown && !message.HasNativeInventory) return;
    if (const auto* character=m_world.try_get<CharacterComponent>(*it);
        character && !character->IsPlayer() && character->IsDead() && !character->IsPlayerSummon() &&
        message.HasNativeInventory && inventory.Content!=message.CurrentInventory)
        inventory.CorpseInventoryBasis=ObjectData::LiveInventory;
    inventory.Content = message.CurrentInventory;
    inventory.NativeInventoryKnown=message.HasNativeInventory;
    if(m_world.ctx().at<CharacterService>().PublishCorpseInventory(*it,acMessage.pPlayer))return;
    if(const auto* actor=m_world.try_get<CharacterComponent>(*it);
       actor&&actor->IsDead()&&!actor->IsPlayer()&&!actor->IsPlayerSummon())
        if(const auto* form=m_world.try_get<FormIdComponent>(*it);form&&form->Id&&form->Id.ModId!=0xffffffffu)
            return; // unavailable placed corpse state is not an authoritative empty inventory

    NotifyInventorySnapshot notify;
    notify.ServerId = message.ServerId;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.CurrentInventory = message.CurrentInventory;

    if (!GameServer::Get()->SendToPlayersInRange(notify, *it, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void InventoryService::OnEquipmentChanges(const PacketEvent<RequestEquipmentChanges>& acMessage) noexcept
{
    auto& message = acMessage.Packet;

    auto view = m_world.view<InventoryComponent>();

    const auto it = view.find(static_cast<entt::entity>(message.ServerId));

    if (it == view.end())
        return;

    const auto* pOwnerComponent = m_world.try_get<OwnerComponent>(*it);
    if (pOwnerComponent)
    {
        if (pOwnerComponent->GetOwner() != acMessage.pPlayer || pOwnerComponent->OwnershipEpoch != message.OwnershipEpoch)
        {
            const uint32_t ownerId = pOwnerComponent->GetOwner() ? pOwnerComponent->GetOwner()->GetId() : 0;
            spdlog::debug(
                "Rejected equipment change from player {:X} for actor {:X}; current owner is {:X} and requested epoch {} does not match {}",
                acMessage.pPlayer->GetId(), message.ServerId, ownerId, message.OwnershipEpoch, pOwnerComponent->OwnershipEpoch);
            return;
        }
    }
    else if (message.OwnershipEpoch != 0)
    {
        spdlog::warn(
            "Rejected equipment change from player {:X} because object {:X} unexpectedly carried ownership epoch {}",
            acMessage.pPlayer->GetId(), message.ServerId, message.OwnershipEpoch);
        return;
    }

    auto& inventoryComponent = view.get<InventoryComponent>(*it);
    inventoryComponent.Content.UpdateEquipment(message.CurrentInventory);

    NotifyEquipmentChanges notify;
    notify.ServerId = message.ServerId;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.ItemId = message.ItemId;
    notify.EquipSlotId = message.EquipSlotId;
    notify.Count = message.Count;
    notify.Unequip = message.Unequip;
    notify.IsSpell = message.IsSpell;
    notify.IsShout = message.IsShout;

    const entt::entity cOrigin = static_cast<entt::entity>(message.ServerId);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cOrigin, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void InventoryService::OnWeaponDrawnRequest(const PacketEvent<DrawWeaponRequest>& acMessage) noexcept
{
    auto& message = acMessage.Packet;

    auto characterView = m_world.view<CharacterComponent, OwnerComponent>();
    const auto it = characterView.find(static_cast<entt::entity>(message.Id));

    if (it != std::end(characterView) && characterView.get<OwnerComponent>(*it).GetOwner() == acMessage.pPlayer)
    {
        auto& characterComponent = characterView.get<CharacterComponent>(*it);
        characterComponent.SetWeaponDrawn(message.IsWeaponDrawn);
        spdlog::debug("Updating weapon drawn state {:x}:{}", message.Id, message.IsWeaponDrawn);
    }
}
