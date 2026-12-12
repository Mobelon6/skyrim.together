#include <Services/ObjectService.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <Services/CharacterService.h>
#include <climits>

#include <GameServer.h>
#include <World.h>
#include <Components.h>

#include <Events/PlayerLeaveCellEvent.h>
#include <Events/PlayerLeaveEvent.h>
#include <Events/PlayerJoinEvent.h>
#include <limits>
#include <SharedContainerDelta.h>

#include <Messages/ActivateRequest.h>
#include <Messages/NotifyActivate.h>
#include <Messages/LockChangeRequest.h>
#include <Messages/NotifyLockChange.h>
#include <Messages/AssignObjectsRequest.h>
#include <Messages/AssignObjectsResponse.h>
#include <Messages/ScriptAnimationRequest.h>
#include <Messages/NotifyScriptAnimation.h>

ObjectService::ObjectService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_joinConnection=aDispatcher.sink<PlayerJoinEvent>().connect<&ObjectService::OnPlayerJoin>(this);
    m_leaveConnection = aDispatcher.sink<PlayerLeaveEvent>().connect<&ObjectService::OnPlayerLeave>(this);
    m_leaveCellConnection = aDispatcher.sink<PlayerLeaveCellEvent>().connect<&ObjectService::OnPlayerLeaveCellEvent>(this);
    m_assignObjectConnection = aDispatcher.sink<PacketEvent<AssignObjectsRequest>>().connect<&ObjectService::OnAssignObjectsRequest>(this);
    m_activateConnection = aDispatcher.sink<PacketEvent<ActivateRequest>>().connect<&ObjectService::OnActivate>(this);
    m_lockChangeConnection = aDispatcher.sink<PacketEvent<LockChangeRequest>>().connect<&ObjectService::OnLockChange>(this);
    m_scriptAnimationConnection = aDispatcher.sink<PacketEvent<ScriptAnimationRequest>>().connect<&ObjectService::OnScriptAnimationRequest>(this);
}

// TODO(cosideci): the cell handling of objects need to be revamped.
// We already store the location and worldspace of the mod through CellIdComponent.
// Clients need a message saying the entity was destroyed.
void ObjectService::OnPlayerLeaveCellEvent(const PlayerLeaveCellEvent& acEvent) noexcept
{
    std::erase_if(m_workbenches,[&](const auto& entry)
    {
        const auto* owner=m_world.GetPlayerManager().GetById(entry.second.PlayerId);
        return !owner || owner->GetCellComponent().Cell!=entry.second.Cell;
    });
    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer->GetCellComponent().Cell == acEvent.OldCell)
            return;
    }

    auto objectView = m_world.view<ObjectComponent, CellIdComponent>();
    Vector<entt::entity> toDestroy;

    for (auto entity : objectView)
    {
        const auto& cellIdComponent = objectView.get<CellIdComponent>(entity);

        if (cellIdComponent.Cell != acEvent.OldCell)
            continue;

        toDestroy.push_back(entity);
    }

    for (auto& entity : toDestroy)
    {
        auto snapshot=Snapshot(entity);
        if (snapshot.HasInventory && snapshot.Id.ModId!=0xffffffffu)
            m_retiredInventories.insert_or_assign(snapshot.Id,std::move(snapshot));
        m_world.destroy(entity);
    }
}

void ObjectService::PublishPersonalOwner(const GameId& id,uint32_t owner,Player* only) const noexcept
{
    NotifyActivate reply{};
    reply.Id=id;reply.ActivatorId=owner;reply.WorkbenchOp=NotifyActivate::PersonalOwner;
    if (only) {only->Send(reply);return;}
    for (auto* peer:m_world.GetPlayerManager()) if (peer) peer->Send(reply);
}
void ObjectService::ReleasePersonalPoints(uint32_t owner) const noexcept
{
    for (auto it=m_personalPoints.begin();it!=m_personalPoints.end();)
    {
        if (it->second!=owner) {++it;continue;}
        const auto id=it->first;
        it=m_personalPoints.erase(it);
        PublishPersonalOwner(id,0);
    }
}
void ObjectService::OnPlayerLeave(const PlayerLeaveEvent& event) noexcept
{
    if (event.pPlayer)
    {
        std::erase_if(m_workbenches,[&](const auto& entry){return entry.second.PlayerId==event.pPlayer->GetId();});
        ReleasePersonalPoints(event.pPlayer->GetId());
        m_vendorViews.erase(event.pPlayer->GetId());
    }
    for (auto* peer:m_world.GetPlayerManager())
        if (peer && peer!=event.pPlayer) return;
    m_retiredInventories.clear();
    m_vendorViews.clear();
    auto view=m_world.view<ObjectComponent>();
    Vector<entt::entity> objects(view.begin(),view.end());
    for (auto entity:objects) if (m_world.valid(entity)) m_world.destroy(entity);
}

void ObjectService::ResetPlayerWorld(Player& player) noexcept
{
    std::erase_if(m_workbenches,[&](const auto& entry){return entry.second.PlayerId==player.GetId();});
    ReleasePersonalPoints(player.GetId());
    m_vendorViews.erase(player.GetId());
}

void ObjectService::OnPlayerJoin(const PlayerJoinEvent& event) noexcept
{
    if(event.pPlayer)RefreshPlayer(*event.pPlayer);
}

void ObjectService::RefreshPlayer(Player& player) noexcept
{
    for (const auto& [id,owner]:m_personalPoints) PublishPersonalOwner(id,owner,&player);
    // Authentication and mod mapping were sent before PlayerJoinEvent.
    // Send only current known states, one existing snapshot per packet.
    const auto send=[&](ObjectData data)
    {
        if (!data.HasInventory || !data.Id || data.Id.ModId==0xffffffffu) return;
        data.InventoryOnly=true;
        data.IsSenderFirst=false;
        AssignObjectsResponse response{};
        response.Objects.push_back(std::move(data));
        player.Send(response);
    };
    for (auto entity:m_world.view<FormIdComponent,ObjectComponent,InventoryComponent>())
        send(Snapshot(entity));
    for (const auto& [id,data]:m_retiredInventories) send(data);
    m_world.ctx().at<CharacterService>().RefreshCorpseInventories(player);
}

ObjectData ObjectService::Snapshot(entt::entity entity) noexcept
{
    ObjectData result{};
    if (!m_world.valid(entity)) return result;
    const auto* object=m_world.try_get<ObjectComponent>(entity);
    const auto* form=m_world.try_get<FormIdComponent>(entity);
    const auto* location=m_world.try_get<CellIdComponent>(entity);
    const auto* inventory=m_world.try_get<InventoryComponent>(entity);
    if (!object || !form || !location || !inventory) return result;
    result.Id=form->Id;
    result.ServerId=World::ToInteger(entity);
    result.CellId=location->Cell;
    result.WorldSpaceId=location->WorldSpaceId;
    result.CurrentCoords=location->CenterCoords;
    result.CurrentLockData=object->CurrentLockData;
    result.HasLockState=object->HasLockState;
    result.VendorInventory=object->VendorInventory;
    result.InventoryBasis=object->InventoryBasis;
    result.InventoryGeneration=object->InventoryGeneration;
    result.HasInventory=result.InventoryGeneration!=0;
    if (result.HasInventory) result.CurrentInventory=inventory->Content;
    return result;
}

void ObjectService::PublishInventory(entt::entity entity, Player* origin, bool allPeers) noexcept
{
    auto snapshot=Snapshot(entity);
    if (!snapshot.HasInventory) return;
    snapshot.InventoryOnly=true;
    const auto* location=m_world.try_get<CellIdComponent>(entity);
    AssignObjectsResponse response{};
    response.Objects.push_back(std::move(snapshot));
    for (auto* peer:m_world.GetPlayerManager())
        if (peer && peer!=origin && (allPeers || !location ||
            !location->IsInRange(peer->GetCellComponent(),false)))
            peer->Send(response);
}

void ObjectService::ApplyRetiredInventoryDelta(const GameId& id,const Inventory::Entry& item,Player* origin) noexcept
{
    const auto it=m_retiredInventories.find(id);
    if (it==m_retiredInventories.end() || !it->second.HasInventory) return;
    const auto applied=ApplySharedContainerDelta(it->second.CurrentInventory,item);
    RuntimeDiagnostics::RecordLazy("container_retired_delta",[&]{return fmt::format(
        "base={} mod={} generation={} player={} item={} item_mod={} expected={} actual={}",id.BaseId,id.ModId,
        it->second.InventoryGeneration,origin?origin->GetId():0,item.BaseId.BaseId,item.BaseId.ModId,item.Count,applied);});
    if(!applied)return;
    it->second.InventoryBasis=ObjectData::LiveInventory;
    AssignObjectsResponse response{};
    response.Objects.push_back(it->second);
    response.Objects.back().InventoryOnly=true;
    for (auto* peer:m_world.GetPlayerManager())
        if (peer && peer!=origin) peer->Send(response);
}

void ObjectService::OnAssignObjectsRequest(const PacketEvent<AssignObjectsRequest>& acMessage) noexcept
{
    if(acMessage.Packet.HasVendorView)
    {
        const auto id=acMessage.Packet.VendorView;
        if(id&&id.ModId!=0xffffffffu)m_vendorViews.insert_or_assign(acMessage.pPlayer->GetId(),id);
        else m_vendorViews.erase(acMessage.pPlayer->GetId());
    }
    auto view = m_world.view<FormIdComponent,ObjectComponent,InventoryComponent>();
    AssignObjectsResponse response{};
    for (const ObjectData& object:acMessage.Packet.Objects)
    {
        if (!object.Id) continue;
        const auto iter=std::find_if(view.begin(),view.end(),[&](auto entity)
        {return view.get<FormIdComponent>(entity).Id==object.Id;});
        const bool existing=iter!=view.end();
        if (object.InventoryOnly)
        {
            // Read-only catch-up: an unknown ID cannot create an ECS record
            // or be mistaken for an empty container.
            ObjectData result{};
            result.Id=object.Id;
            if (existing) result=Snapshot(*iter);
            else if (const auto retired=m_retiredInventories.find(object.Id);retired!=m_retiredInventories.end())
                result=retired->second;
            result.InventoryOnly=true;
            result.NativeReset=false;
            result.IsSenderFirst=false;
            RuntimeDiagnostics::RecordLazy("container_server_catchup",[&]{return fmt::format(
                "base={} mod={} player={} known={} generation={} rows={}",object.Id.BaseId,object.Id.ModId,
                acMessage.pPlayer->GetId(),result.HasInventory,result.InventoryGeneration,result.CurrentInventory.Entries.size());});
            response.Objects.push_back(std::move(result));
            continue;
        }
        if (!object.CellId) continue;
        const auto entity=existing?*iter:m_world.create();
        if (!existing)
        {
            m_world.emplace<FormIdComponent>(entity,object.Id);
            m_world.emplace<ObjectComponent>(entity,acMessage.pPlayer);
            m_world.emplace<CellIdComponent>(entity,object.CellId,object.WorldSpaceId,object.CurrentCoords);
            m_world.emplace<InventoryComponent>(entity);
        }
        auto& current=m_world.get<ObjectComponent>(entity);
        auto& inventory=m_world.get<InventoryComponent>(entity).Content;
        if (!existing)
        {
            if (const auto retired=m_retiredInventories.find(object.Id);retired!=m_retiredInventories.end())
            {
                current.InventoryGeneration=retired->second.InventoryGeneration;
                current.VendorInventory=retired->second.VendorInventory;
                current.InventoryBasis=retired->second.InventoryBasis;
                inventory=std::move(retired->second.CurrentInventory);
                m_retiredInventories.erase(retired);
            }
        }
        if (!current.HasLockState && object.HasLockState)
        {
            current.CurrentLockData=object.CurrentLockData;
            current.HasLockState=true;
        }
        const bool knownVendor=current.VendorInventory;
        current.VendorInventory=knownVendor || object.VendorInventory;
        bool firstInventory=false,changedSaved=false,unresolvedSaved=false;
        if (object.HasInventory && object.Id.ModId!=0xffffffffu)
        {
            // An unrepresentable first or reset candidate is unknown,
            // not permission to establish/replace a shared generation.
            if (!KnownSharedStock(object.CurrentInventory))
                unresolvedSaved=true;
            else if (!current.InventoryGeneration)
            {
                current.InventoryGeneration=1;
                inventory=object.CurrentInventory;
                current.InventoryBasis=object.InventoryBasis==ObjectData::SavedInventory?
                    ObjectData::SavedInventory:ObjectData::GeneratedInventory;
                firstInventory=true;
            }
            else if (object.NativeReset)
            {
                const auto& location=m_world.get<CellIdComponent>(entity);
                const auto& senderCell=acMessage.pPlayer->GetCellComponent().Cell;
                const bool sameStock=location.Cell==object.CellId &&
                    location.WorldSpaceId==object.WorldSpaceId;
                const bool hiddenVendor=knownVendor&&object.VendorInventory&&senderCell&&
                    senderCell!=object.CellId;
                // VENC is a physical reference in a hidden cell. Only
                // the actually observed barter stock may use this route.
                // Keep the normal shared-cell exclusion, and also the
                // merchant's active player cell for a hidden stock reset.
                bool otherInCell=false;
                for (auto* peer:m_world.GetPlayerManager())
                    if (peer && peer!=acMessage.pPlayer &&
                        (peer->GetCellComponent().Cell==object.CellId||
                         (hiddenVendor&&peer->GetCellComponent().Cell==senderCell)))
                    {otherInCell=true;break;}
                if(knownVendor&&object.VendorInventory)
                    for(const auto& [player,stock]:m_vendorViews)
                        if(player!=acMessage.pPlayer->GetId()&&stock==object.Id)
                        {otherInCell=true;break;}
                if (CanAcceptNativeReset(current.InventoryGeneration,object.InventoryGeneration,
                    sameStock,object.CellId==senderCell,hiddenVendor,otherInCell))
                {
                    ++current.InventoryGeneration;
                    inventory=object.CurrentInventory;
                    current.InventoryBasis=ObjectData::LiveInventory;
                    firstInventory=true;
                }
            }
            else if (!object.NativeReset && !object.InventoryGeneration &&
                     object.InventoryBasis==ObjectData::SavedInventory &&
                     current.InventoryBasis!=ObjectData::LiveInventory &&
                     current.InventoryGeneration==1)
            {
                // A proven saved state outranks a newly generated baseline.
                // Two saved candidates without proven freshness use D-12.
                if (m_world.get<CellIdComponent>(entity).Cell!=object.CellId)
                    unresolvedSaved=true;
                else if (current.InventoryBasis==ObjectData::GeneratedInventory)
                {
                    inventory=object.CurrentInventory;
                    current.InventoryBasis=ObjectData::SavedInventory;
                    changedSaved=true;
                }
                else
                {
                    const auto before=inventory;
                    if (!MergeSavedInventory(inventory,object.CurrentInventory))
                        unresolvedSaved=true;
                    else changedSaved=inventory!=before;
                }
            }
        }
        auto result=Snapshot(entity);
        // Echo the request type only in the direct reply, including a
        // rejection. Broadcast snapshots must not acknowledge a reset.
        result.NativeReset=object.NativeReset;
        result.IsSenderFirst=firstInventory || (!existing && !result.HasInventory);
        if (unresolvedSaved)
        {
            // Unknown is not empty. Keep the candidate's actual native state;
            // do not send the conflicting/invalid baseline as a destructive answer.
            result.HasInventory=false;
            result.InventoryGeneration=0;
            result.CurrentInventory={};
            result.IsSenderFirst=false;
        }
        if(object.HasInventory||result.HasInventory)RuntimeDiagnostics::RecordLazy("container_server_snapshot",[&]{return fmt::format(
            "base={} mod={} player={} generation={} known={} native_reset={} first={} merged={} unresolved={} rows={}",
            object.Id.BaseId,object.Id.ModId,acMessage.pPlayer->GetId(),result.InventoryGeneration,result.HasInventory,
            object.NativeReset,firstInventory,changedSaved,unresolvedSaved,result.CurrentInventory.Entries.size());});
        response.Objects.push_back(std::move(result));
        if (firstInventory || changedSaved) PublishInventory(entity,acMessage.pPlayer,true);
    }
    if (!response.Objects.empty()) acMessage.pPlayer->Send(response);
}

void ObjectService::OnActivate(const PacketEvent<ActivateRequest>& acMessage) const noexcept
{
    const auto& request=acMessage.Packet;
    if (request.WorkbenchOp>ActivateRequest::PersonalReset) return;
    if (request.WorkbenchOp>=ActivateRequest::PersonalClaim&&request.WorkbenchOp<=ActivateRequest::PersonalReset)
    {
        auto* sender=acMessage.pPlayer;
        if (!sender||!sender->GetId()||request.QuestId) return;
        const auto owner=sender->GetId();
        if (request.WorkbenchOp==ActivateRequest::PersonalReset)
        {
            ReleasePersonalPoints(owner);
            for (const auto& [id,other]:m_personalPoints) PublishPersonalOwner(id,other,sender);
            return;
        }
        if (!request.Id||request.Id.ModId==0xffffffffu) return;
        const auto found=m_personalPoints.find(request.Id);
        if (request.WorkbenchOp==ActivateRequest::PersonalRelease)
        {
            if (found!=m_personalPoints.end()&&found->second==owner)
            {m_personalPoints.erase(found);PublishPersonalOwner(request.Id,0);}
            return;
        }
        // A saved local designation is announced once at connection/load.
        // A new live assignment is admitted only by the same current owner
        // rule. Never overwrite another participant's existing point.
        if (found!=m_personalPoints.end())
        {PublishPersonalOwner(request.Id,found->second,sender);return;}
        m_personalPoints.emplace(request.Id,owner);
        PublishPersonalOwner(request.Id,owner);
        return;
    }
    if (request.WorkbenchOp)
    {
        auto* sender=acMessage.pPlayer;
        if (!request.Id || request.Id.ModId==0xffffffffu || !request.WorkbenchNonce ||
            request.QuestId) return;
        auto found=m_workbenches.find(request.Id);
        if (request.WorkbenchOp==ActivateRequest::ReleaseWorkbench)
        {
            if (found!=m_workbenches.end() && found->second.PlayerId==sender->GetId() &&
                found->second.Nonce==request.WorkbenchNonce) m_workbenches.erase(found);
            return;
        }
        const bool construction=request.WorkbenchOp==ActivateRequest::ReserveConstructionWorkbench;
        if (!construction&&request.WorkbenchOp!=ActivateRequest::ReserveWorkbench) return;
        const auto party=sender->GetParty().JoinedPartyId;
        if (!party || !sender->GetCharacter() || request.CellId!=sender->GetCellComponent().Cell) return;
        if (construction)
        {
            const auto* group=m_world.GetPartyService().GetPlayerParty(sender);
            if (!group||group->Members.size()!=2) return;
        }
        // Reuse the same transient reservation map and cleanup rules.
        // A group construction reservation conflicts across ALL stations,
        // not just the same ref/cell; ordinary crafting stays per ref.
        std::erase_if(m_workbenches,[&](const auto& entry)
        {
            const auto& reservation=entry.second;
            const auto* owner=m_world.GetPlayerManager().GetById(reservation.PlayerId);
            return !owner||!owner->GetParty().JoinedPartyId||
                *owner->GetParty().JoinedPartyId!=reservation.PartyId||
                owner->GetCellComponent().Cell!=reservation.Cell;
        });
        bool busy=false;
        for (const auto& [id,reservation]:m_workbenches)
        {
            if (reservation.PlayerId==sender->GetId()) continue;
            if (ActivateRequest::WorkbenchConflict(id==request.Id,reservation.Construction,construction,
                reservation.PartyId==*party)) {busy=true;break;}
        }
        NotifyActivate reply{};
        reply.Id=request.Id;reply.WorkbenchNonce=request.WorkbenchNonce;
        reply.WorkbenchOp=NotifyActivate::WorkbenchBusy;
        if (!busy)
        {
            // One active reservation per player, exactly like the client.
            std::erase_if(m_workbenches,[&](const auto& entry){return entry.second.PlayerId==sender->GetId();});
            m_workbenches.insert_or_assign(request.Id,WorkbenchReservation{
                sender->GetId(),*party,request.WorkbenchNonce,request.CellId,construction});
            reply.WorkbenchOp=NotifyActivate::WorkbenchGranted;
        }
        // A refused grant cannot be acted on. Never remove another player's
        // reservation when the refused reply was WorkbenchBusy.
        if (!sender->Send(reply) && !busy) m_workbenches.erase(request.Id);
        return; // reservation packets are not native activation replays
    }
    NotifyActivate notifyActivate;
    notifyActivate.Id = acMessage.Packet.Id;
    notifyActivate.ActivatorId = acMessage.Packet.ActivatorId;
    notifyActivate.PreActivationOpenState = acMessage.Packet.PreActivationOpenState;
    if (acMessage.Packet.QuestId)
    {
        const auto& packet=acMessage.Packet;
        auto* sender=acMessage.pPlayer;
        auto* party=m_world.GetPartyService().GetPlayerParty(sender);
        if (!party||party->Members.size()!=2||!sender->GetCharacter()||
            static_cast<uint32_t>(*sender->GetCharacter())!=packet.ActivatorId||
            sender->GetCellComponent().Cell!=packet.CellId||
            !packet.Id||!packet.QuestItem||!packet.PickupCount||packet.PickupCount>INT32_MAX) return;
        // The current party must have actually observed this shared stage.
        // Old ESS progress, different runs and unknown targets do not
        // authorize a physical move on the other client.
        const auto stage=party->QuestStages.find(packet.QuestId);
        if (stage==party->QuestStages.end()||!stage->second.count(packet.QuestStage)) return;
        notifyActivate.QuestId=packet.QuestId; notifyActivate.QuestItem=packet.QuestItem;
        notifyActivate.QuestAlias=packet.QuestAlias; notifyActivate.QuestStage=packet.QuestStage;
        notifyActivate.PickupCount=packet.PickupCount;
        for (auto* peer:party->Members)
            if (peer!=sender&&peer->GetCellComponent().Cell==packet.CellId)
                peer->Send(notifyActivate);
        return;
    }

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer != acMessage.pPlayer && pPlayer->GetCellComponent().Cell == acMessage.Packet.CellId)
        {
            pPlayer->Send(notifyActivate);
        }
    }
}

void ObjectService::OnLockChange(const PacketEvent<LockChangeRequest>& acMessage) const noexcept
{
    NotifyLockChange notifyLockChange;
    notifyLockChange.Id = acMessage.Packet.Id;
    notifyLockChange.IsLocked = acMessage.Packet.IsLocked;
    notifyLockChange.LockLevel = acMessage.Packet.LockLevel;

    auto objectView = m_world.view<FormIdComponent, ObjectComponent>();

    const auto iter = std::find_if(
        std::begin(objectView), std::end(objectView),
        [objectView, id = acMessage.Packet.Id](auto entity)
        {
            const auto& formIdComponent = objectView.get<FormIdComponent>(entity);
            return formIdComponent.Id == id;
        });

    if (iter != std::end(objectView))
    {
        auto& objectComponent = objectView.get<ObjectComponent>(*iter);
        objectComponent.HasLockState=true;
        objectComponent.CurrentLockData.IsLocked = acMessage.Packet.IsLocked;
        objectComponent.CurrentLockData.LockLevel = acMessage.Packet.LockLevel;
    }

    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer == acMessage.pPlayer)
            continue;

        if (pPlayer->GetCellComponent().Cell == acMessage.Packet.CellId)
            pPlayer->Send(notifyLockChange);
    }
}

void ObjectService::OnScriptAnimationRequest(const PacketEvent<ScriptAnimationRequest>& acMessage) noexcept
{
    auto& packet = acMessage.Packet;

    NotifyScriptAnimation message{};
    message.FormID = packet.FormID;
    message.Animation = packet.Animation;
    message.EventName = packet.EventName;

    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        pPlayer->Send(message);
    }
}
