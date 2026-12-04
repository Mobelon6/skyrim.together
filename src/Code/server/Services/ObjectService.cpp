#include <Services/ObjectService.h>

#include <GameServer.h>
#include <World.h>
#include <Components.h>
#include <Services/CampaignAccess.h>
#include <HomeEstateConstruction.h>
#include <HomeCityPurchase.h>
#include <InventoryEvidence.h>
#include <Structs/EstateDoor.h>
#include <set>

#include <Events/PlayerLeaveCellEvent.h>
#include <Events/UpdateEvent.h>

#include <Messages/ActivateRequest.h>
#include <Messages/NotifyActivate.h>
#include <Messages/LockChangeRequest.h>
#include <Messages/NotifyLockChange.h>
#include <Messages/AssignObjectsRequest.h>
#include <Messages/AssignObjectsResponse.h>
#include <Messages/ScriptAnimationRequest.h>
#include <Messages/NotifyScriptAnimation.h>

namespace
{
constexpr std::string_view EstateDoorRecord="estate-door-v1";

std::string EstateDoorRoom(World& world,Player& player)
{
    const auto& location=player.GetCellComponent();
    if (location.WorldSpaceId || HomeScope::Private(location.Cell.ModId) ||
        !HomeEstateConstruction::SharedMode() || !HomeCityPurchase::PlotByInteriorCell(location.Cell.BaseId) ||
        !CampaignAccess::Authority().Campaign ||
        !CampaignAccess::Character(player)) return {};
    for (const auto& [name,mod]:world.ctx().at<ModsComponent>().GetStandardMods())
        if (mod.id==location.Cell.ModId &&
            InventoryEvidence::CanonicalPlugin({name.data(),name.size()})=="hearthfires.esm")
            return std::to_string(location.Cell.BaseId)+" ";
    return {};
}

std::string EstateDoorReference(World& world,const GameId& id)
{
    if (!id || HomeScope::Private(id.ModId)) return {};
    const auto& mods=world.ctx().at<ModsComponent>();
    for (const auto* list:{&mods.GetStandardMods(),&mods.GetLiteMods()})
        for (const auto& [name,mod]:*list)
            if (mod.id==id.ModId)
            {
                TradeProperties::FormKey form{InventoryEvidence::CanonicalPlugin({name.data(),name.size()}),id.BaseId};
                if (form.Valid() && (list!=&mods.GetLiteMods() || id.BaseId<=0xfff)) return form.Encode();
            }
    return {};
}

void SendEstateDoor(Player& player,const GameId& id,uint8_t state)
{
    NotifyActivate notice{};
    notice.Id=id;
    notice.PreActivationOpenState=state;
    player.Send(notice);
}
}

void ObjectService::UseEstateDoorCampaign(uint64_t campaign) noexcept
{
    if (m_estateDoorCampaign==campaign) return;
    m_pendingEstateDoors.clear();
    m_nextEstateDoorWrite={};
    m_estateDoorCampaign=campaign;
}

void ObjectService::SendEstateDoors(Player& player) noexcept
{
    try
    {
        auto& link=CampaignAccess::Authority();
        UseEstateDoorCampaign(link.Campaign);
        const auto room=EstateDoorRoom(m_world,player);
        if (room.empty()) return;
        const auto& mods=m_world.ctx().at<ModsComponent>();
        std::set<std::string_view> sent;
        const auto sendLatest=[&](std::string_view raw,uint8_t state)
        {
            if (!EstateDoor::Result(state) || sent.contains(raw)) return;
            const auto form=TradeProperties::DecodeForm(raw);
            if (!form || !form->Valid()) return;
            sent.insert(raw);
            for (const auto* list:{&mods.GetStandardMods(),&mods.GetLiteMods()})
                for (const auto& [name,mod]:*list)
                    if (InventoryEvidence::CanonicalPlugin({name.data(),name.size()})==form->Plugin &&
                        (list!=&mods.GetLiteMods() || form->Local<=0xfff))
                        SendEstateDoor(player,GameId{mod.id,form->Local},state);
        };
        // A door changed while the disk queue was full has a newer state than its journal row.
        for (const auto& [key,state]:m_pendingEstateDoors)
            if (key.starts_with(room)) sendLatest(std::string_view(key).substr(room.size()),state);
        if (link.State()!=CampaignReplication::Link::Mode::Ready) return;
        const auto& operations=link.Journal.Operations();
        for (auto it=operations.rbegin();it!=operations.rend();++it)
        {
            if (it->Kind!=EstateDoorRecord || !it->Payload.starts_with(room)) continue;
            const auto payload=std::string_view(it->Payload).substr(room.size());
            const auto separator=payload.rfind(' ');
            if (separator==std::string_view::npos || separator+2!=payload.size()) continue;
            sendLatest(payload.substr(0,separator),static_cast<uint8_t>(payload.back()-'0'));
        }
    }
    catch (const std::exception& e) {spdlog::error("STM estate door restoration failed: {}",e.what());}
}

ObjectService::ObjectService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_updateConnection = aDispatcher.sink<UpdateEvent>().connect<&ObjectService::OnUpdate>(this);
    m_leaveCellConnection = aDispatcher.sink<PlayerLeaveCellEvent>().connect<&ObjectService::OnPlayerLeaveCellEvent>(this);
    m_assignObjectConnection = aDispatcher.sink<PacketEvent<AssignObjectsRequest>>().connect<&ObjectService::OnAssignObjectsRequest>(this);
    m_activateConnection = aDispatcher.sink<PacketEvent<ActivateRequest>>().connect<&ObjectService::OnActivate>(this);
    m_lockChangeConnection = aDispatcher.sink<PacketEvent<LockChangeRequest>>().connect<&ObjectService::OnLockChange>(this);
    m_scriptAnimationConnection = aDispatcher.sink<PacketEvent<ScriptAnimationRequest>>().connect<&ObjectService::OnScriptAnimationRequest>(this);
}

void ObjectService::OnUpdate(const UpdateEvent&) noexcept
{
    if (m_pendingEstateDoors.empty()) return;
    try
    {
        auto& link=CampaignAccess::Authority();
        UseEstateDoorCampaign(link.Campaign);
        const auto now=std::chrono::steady_clock::now();
        if (link.State()!=CampaignReplication::Link::Mode::Ready || now<m_nextEstateDoorWrite) return;
        for (unsigned attempt=0;attempt<16 && !m_pendingEstateDoors.empty();++attempt)
        {
            const auto it=m_pendingEstateDoors.begin();
            const auto head=link.Journal.Current();
            const auto payload=it->first+" "+std::to_string(it->second);
            if (link.Journal.AppendDeferred(head,{"estate-door-"+std::to_string(head.Revision+1),
                std::string(EstateDoorRecord),payload})!=CampaignJournal::Result::Accepted)
            {
                if (m_nextEstateDoorWrite==std::chrono::steady_clock::time_point{})
                    spdlog::warn("STM estate door journal: keeping {} current states for retry",m_pendingEstateDoors.size());
                m_nextEstateDoorWrite=now+std::chrono::milliseconds(250);
                break;
            }
            m_pendingEstateDoors.erase(it);
        }
        if (m_pendingEstateDoors.empty()) m_nextEstateDoorWrite={};
    }
    catch (const std::exception& e) {spdlog::error("STM estate door journal retry failed: {}",e.what());}
}

// TODO(cosideci): the cell handling of objects need to be revamped.
// We already store the location and worldspace of the mod through CellIdComponent.
// Clients need a message saying the entity was destroyed.
void ObjectService::OnPlayerLeaveCellEvent(const PlayerLeaveCellEvent& acEvent) noexcept
{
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
        m_world.destroy(entity);
    }
}

// NOTE: this whole system kinda relies on all objects in a cell being static.
// This is fine for containers and doors, but if this system is expanded, think of temporaries.
void ObjectService::OnAssignObjectsRequest(const PacketEvent<AssignObjectsRequest>& acMessage) noexcept
{
    auto view = m_world.view<FormIdComponent, ObjectComponent, InventoryComponent, CellIdComponent>();

    AssignObjectsResponse response;

    for (const ObjectData& object : acMessage.Packet.Objects)
    {
        if (acMessage.pPlayer->GetCellComponent().HasExteriorEstate()) continue;
        if (!HomeScope::AdmittedCell(acMessage.pPlayer->GetCellComponent().Cell,object.CellId,object.WorldSpaceId)) continue;
        const auto iter = std::find_if(
            std::begin(view), std::end(view),
            [view, id = object.Id, cell=object.CellId,sender=acMessage.pPlayer](auto entity)
            {
                const auto& formIdComponent = view.get<FormIdComponent>(entity);
                return sender->GetCellComponent().SamePresence(view.get<CellIdComponent>(entity))&&
                    HomeScope::ReferenceMatches(formIdComponent.Id,view.get<CellIdComponent>(entity).Cell,id,cell);
            });

        if (iter != std::end(view))
        {
            ObjectData objectData;
            objectData.ServerId = World::ToInteger(*iter);

            auto& formIdComponent = view.get<FormIdComponent>(*iter);
            objectData.Id = formIdComponent.Id;

            auto& objectComponent = view.get<ObjectComponent>(*iter);
            objectData.CurrentLockData = objectComponent.CurrentLockData;

            auto& inventoryComponent = view.get<InventoryComponent>(*iter);
            objectData.CurrentInventory = inventoryComponent.Content;

            objectData.IsSenderFirst = false;

            response.Objects.push_back(objectData);
        }
        else
        {
            const auto cEntity = m_world.create();

            m_world.emplace<FormIdComponent>(cEntity, object.Id);

            auto& objectComponent = m_world.emplace<ObjectComponent>(cEntity, acMessage.pPlayer);
            objectComponent.CurrentLockData = object.CurrentLockData;

            auto& location=m_world.emplace<CellIdComponent>(cEntity, object.CellId, object.WorldSpaceId, object.CurrentCoords);
            if (HomeScope::Private(object.CellId.ModId)&&acMessage.pPlayer->GetCellComponent().Cell==object.CellId)
                location.Estate=acMessage.pPlayer->GetCellComponent().Estate;
            auto& inventoryComp = m_world.emplace<InventoryComponent>(cEntity);
            inventoryComp.Content = object.CurrentInventory;

            ObjectData objectData;
            objectData.Id = object.Id;
            objectData.ServerId = World::ToInteger(cEntity);
            objectData.IsSenderFirst = true;

            response.Objects.push_back(objectData);
        }
    }

    if (!response.Objects.empty())
        acMessage.pPlayer->Send(response);
}

void ObjectService::OnActivate(const PacketEvent<ActivateRequest>& acMessage) noexcept
{
    const auto& request=acMessage.Packet;
    if (EstateDoor::Result(request.PreActivationOpenState))
    {
        try
        {
            if (acMessage.pPlayer->GetCellComponent().Cell!=request.CellId) return;
            const auto room=EstateDoorRoom(m_world,*acMessage.pPlayer);
            const auto form=EstateDoorReference(m_world,request.Id);
            if (room.empty() || form.empty()) return;
            UseEstateDoorCampaign(CampaignAccess::Authority().Campaign);
            m_pendingEstateDoors.insert_or_assign(room+form,request.PreActivationOpenState);
            // Keep the last accepted absolute state even when both players use the door.
            for (auto* player:m_world.GetPlayerManager())
                if (player->GetCellComponent().Cell==request.CellId &&
                    !player->GetCellComponent().WorldSpaceId && CampaignAccess::Character(*player))
                    SendEstateDoor(*player,request.Id,request.PreActivationOpenState);
            spdlog::info("STM estate door {}: state {}",form,request.PreActivationOpenState);
        }
        catch (const std::exception& e) {spdlog::error("STM estate door update failed: {}",e.what());}
        return;
    }

    // Legacy notify contains only a canonical reference ID; suppress it
    // for homes until scoped object application is implemented.
    if (HomeScope::Private(acMessage.Packet.CellId.ModId) ||
        acMessage.pPlayer->GetCellComponent().HasExteriorEstate() ||
        HomeScope::Private(acMessage.pPlayer->GetCellComponent().Cell.ModId)) return;
    NotifyActivate notifyActivate;
    notifyActivate.Id = acMessage.Packet.Id;
    notifyActivate.ActivatorId = acMessage.Packet.ActivatorId;
    notifyActivate.PreActivationOpenState = acMessage.Packet.PreActivationOpenState;

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer != acMessage.pPlayer && !pPlayer->GetCellComponent().HasExteriorEstate() &&
            pPlayer->GetCellComponent().Cell == acMessage.Packet.CellId)
        {
            pPlayer->Send(notifyActivate);
        }
    }
}

void ObjectService::OnLockChange(const PacketEvent<LockChangeRequest>& acMessage) const noexcept
{
    if (HomeScope::Private(acMessage.Packet.CellId.ModId) ||
        acMessage.pPlayer->GetCellComponent().HasExteriorEstate() ||
        HomeScope::Private(acMessage.pPlayer->GetCellComponent().Cell.ModId)) return;
    NotifyLockChange notifyLockChange;
    notifyLockChange.Id = acMessage.Packet.Id;
    notifyLockChange.IsLocked = acMessage.Packet.IsLocked;
    notifyLockChange.LockLevel = acMessage.Packet.LockLevel;

    auto objectView = m_world.view<FormIdComponent, ObjectComponent, CellIdComponent>();

    const auto iter = std::find_if(
        std::begin(objectView), std::end(objectView),
        [objectView, id = acMessage.Packet.Id, cell=acMessage.Packet.CellId,sender=acMessage.pPlayer](auto entity)
        {
            const auto& formIdComponent = objectView.get<FormIdComponent>(entity);
            return sender->GetCellComponent().SamePresence(objectView.get<CellIdComponent>(entity))&&
                HomeScope::ReferenceMatches(formIdComponent.Id,objectView.get<CellIdComponent>(entity).Cell,id,cell);
        });

    if (iter != std::end(objectView))
    {
        auto& objectComponent = objectView.get<ObjectComponent>(*iter);
        objectComponent.CurrentLockData.IsLocked = acMessage.Packet.IsLocked;
        objectComponent.CurrentLockData.LockLevel = acMessage.Packet.LockLevel;
    }

    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer == acMessage.pPlayer)
            continue;

        if (!pPlayer->GetCellComponent().HasExteriorEstate()&&pPlayer->GetCellComponent().Cell == acMessage.Packet.CellId)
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

    // ScriptAnimation carries a raw local FormID and no target cell.
    if (HomeScope::Private(acMessage.pPlayer->GetCellComponent().Cell.ModId)||
        acMessage.pPlayer->GetCellComponent().HasExteriorEstate()) return;
    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        if (!HomeScope::Private(pPlayer->GetCellComponent().Cell.ModId)&&
            !pPlayer->GetCellComponent().HasExteriorEstate()) pPlayer->Send(message);
    }
}
