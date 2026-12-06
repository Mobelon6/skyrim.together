#include "InventoryService.h"

#include <Components.h>
#include <World.h>
#include <GameServer.h>
#include <Services/CampaignAccess.h>
#include <Events/UpdateEvent.h>
#include <InventoryEvidence.h>
#include <LiveDropHistory.h>
#include <LiveDropRegistry.h>

#include <Messages/NotifyObjectInventoryChanges.h>
#include <Messages/RequestInventoryChanges.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/RequestInventorySnapshot.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Messages/RequestEquipmentChanges.h>
#include <Messages/NotifyEquipmentChanges.h>
#include <Messages/DrawWeaponRequest.h>

#include <Setting.h>
#include <algorithm>
#include <cstdint>
#include <set>
namespace
{
Console::Setting bEnableItemDrops{"Gameplay:bEnableItemDrops", "Sync ordinary dropped items by players", true};
LiveDropRegistry::State liveDrops;
uint64_t dropCampaign{};
std::map<uint64_t, LiveDropHistory::Snapshot> dropSnapshots;
std::set<uint64_t> pendingDrops;

void LoadDropHistory()
{
    auto& link = CampaignAccess::Authority();
    if (!link.Automatic() || !link.Campaign || link.Campaign == dropCampaign) return;

    std::map<uint64_t, LiveDropHistory::Snapshot> restored;
    // Load only verified history once. A live-only campaign starts with
    // empty server-side references, not invented copies of old items.
    if (link.State() == CampaignReplication::Link::Mode::Ready)
    for (const auto& operation : link.Journal.Operations())
        if (operation.Kind == LiveDropHistory::Kind)
        {
            const auto snapshot = LiveDropHistory::Decode(operation.Payload);
            if (!snapshot || !LiveDropHistory::Apply(restored, *snapshot))
                spdlog::warn("STM drop history: invalid or conflicting row {}", operation.Id);
        }
    liveDrops = {};
    dropSnapshots.swap(restored);
    pendingDrops.clear();
    dropCampaign = link.Campaign;
}

std::optional<TradeProperties::FormKey> StableDropForm(const ModsComponent& mods, LiveDropRegistry::Base form)
{
    for (const auto* list : {&mods.GetStandardMods(), &mods.GetLiteMods()})
        for (const auto& [name, mod] : *list)
            if (mod.id == form.Mod)
            {
                TradeProperties::FormKey key{InventoryEvidence::CanonicalPlugin({name.begin(), name.end()}), form.Form};
                if (key.Valid() && (list != &mods.GetLiteMods() || key.Local <= 0xfff)) return key;
                return {};
            }
    return {};
}

std::optional<LiveDropRegistry::Base> RuntimeDropForm(const ModsComponent& mods, const TradeProperties::FormKey& key)
{
    std::optional<LiveDropRegistry::Base> result;
    for (const auto* list : {&mods.GetStandardMods(), &mods.GetLiteMods()})
        for (const auto& [name, mod] : *list)
            if ((list != &mods.GetLiteMods() || key.Local <= 0xfff) &&
                InventoryEvidence::CanonicalPlugin({name.begin(), name.end()}) == key.Plugin)
            {
                if (result) return {};
                result = LiveDropRegistry::Base{mod.id, key.Local};
            }
    return result;
}

LiveDropMotion::Sample GroundPose(const LiveDropHistory::Placement& placement)
{
    LiveDropMotion::Sample sample;
    sample.State=LiveDropMotion::Phase::Released;
    for (size_t i=0;i<3;++i)
    {
        sample.Position[i]=std::bit_cast<float>(placement.Pose[i]);
        sample.Rotation[i]=std::bit_cast<float>(placement.Pose[i+3]);
    }
    return sample;
}

std::optional<LiveDropHistory::Placement> ReadDropPlacement(World& world, const Player& player,
    std::string_view payload, const LiveDropMotion::Sample* release = nullptr)
{
    auto placement=LiveDropHistory::DecodePlacement(payload);
    const auto actor=player.GetCharacter();
    const auto* movement=actor?world.try_get<MovementComponent>(*actor):nullptr;
    if (!placement || !movement) return {};
    const auto cell=RuntimeDropForm(world.ctx().at<ModsComponent>(),placement->Cell);
    const auto& location=player.GetCellComponent();
    if (!cell || (!location.WorldSpaceId && location.Cell!=GameId{cell->Mod,cell->Form})) return {};
    const auto pose=GroundPose(*placement);
    if (!pose.Valid() || !pose.Near(movement->Position.x,movement->Position.y,movement->Position.z,1536.f) ||
        (release && (pose.Position!=release->Position || pose.Rotation!=release->Rotation))) return {};
    return placement;
}

void SendDropSnapshot(World& world, Player& player, uint64_t character,
    const LiveDropHistory::Snapshot& snapshot, std::chrono::steady_clock::time_point now)
{
    const auto& presence=player.GetCellComponent();
    if (!snapshot.Remaining || !snapshot.Ground || !player.LocationEpoch() ||
        presence.HasExteriorEstate() || HomeScope::Private(presence.Cell.ModId) || liveDrops.IsMoving(snapshot.Token,now)) return;
    const auto* creator=world.GetPlayerManager().GetById(liveDrops.CreatorPlayer(snapshot.Token));
    const bool existingOnly=character==snapshot.Creator || !creator || CampaignAccess::Character(*creator)!=snapshot.Creator;
    if (existingOnly && !snapshot.Settled) return;
    const auto location=RuntimeDropForm(world.ctx().at<ModsComponent>(),snapshot.Location);
    if (!location) return;
    const GameId id{location->Mod,location->Form};
    if (snapshot.Exterior)
    {
        if (presence.WorldSpaceId!=id) return;
        const auto pose=GroundPose(*snapshot.Ground);
        const auto cell=GridCellCoords::CalculateGridCellCoords(pose.Position[0],pose.Position[1]);
        if (!GridCellCoords::IsCellInGridCell(cell,presence.CenterCoords,false)) return;
    }
    else if (presence.WorldSpaceId || presence.Cell!=id) return;

    NotifyInventoryChanges notice;
    notice.DropToken=snapshot.Token;
    notice.DropLocationEpoch=player.LocationEpoch();
    auto encoded=snapshot.Encode();
    if (existingOnly) encoded.insert(0,LiveDropHistory::ExistingReferencePrefix);
    notice.DropSnapshot.assign(encoded.data(),encoded.size());
    player.Send(notice);
}

void RestoreDrop(World& world, uint64_t token)
{
    if (liveDrops.Remaining(token)) return;
    const auto it = dropSnapshots.find(token);
    if (it == dropSnapshots.end()) return;

    const auto& mods = world.ctx().at<ModsComponent>();
    const auto& snapshot = it->second;
    const auto item = RuntimeDropForm(mods, snapshot.Item);
    const auto location = RuntimeDropForm(mods, snapshot.Location);
    if (item && location)
        liveDrops.Restore(token, snapshot.Creator, *item, snapshot.Remaining, {*location, snapshot.Exterior});
}

bool QueueDropSnapshot(uint64_t token)
{
    auto& link = CampaignAccess::Authority();
    if (link.State() != CampaignReplication::Link::Mode::Ready || link.Campaign != dropCampaign) return false;

    auto& journal = link.Journal;
    const auto head = journal.Current();
    const auto result = journal.AppendDeferred(head, {"live-drop-" + std::to_string(head.Revision + 1),
        std::string(LiveDropHistory::Kind), dropSnapshots.at(token).Encode()});
    if (result != CampaignJournal::Result::Accepted) return false;

    pendingDrops.erase(token);
    return true;
}

void RecordDrop(World& world, Player& player, uint64_t token, LiveDropRegistry::Base item,
    uint32_t count, LiveDropRegistry::Scope scope, std::string_view placement)
{
    const auto& mods = world.ctx().at<ModsComponent>();
    auto stableItem = StableDropForm(mods, item);
    auto stableLocation = StableDropForm(mods, scope.Location);
    if (!stableItem || !stableLocation)
    {
        spdlog::warn("STM drop history: token {} has no stable item or location", token);
        return;
    }
    const auto [it,inserted]=dropSnapshots.emplace(token, LiveDropHistory::Snapshot{
        token, CampaignAccess::Character(player), std::move(*stableItem), std::move(*stableLocation), count,
        scope.Exterior, ReadDropPlacement(world,player,placement)});
    if (!inserted) return;
    spdlog::info("STM drop: token {}, ground pose {}",token,it->second.Ground?"confirmed":"unavailable");
    pendingDrops.insert(token);
    if (!QueueDropSnapshot(token)) spdlog::warn("STM drop history: pending write for token {}", token);
    const auto now=std::chrono::steady_clock::now();
    for (auto* peer:world.GetPlayerManager())
        if (const auto character=CampaignAccess::Character(*peer); character && peer!=&player)
            SendDropSnapshot(world,*peer,character,it->second,now);
}

void RecordDropRelease(World& world, Player& player, uint64_t token, std::string_view placement,
    const LiveDropMotion::Sample& motion)
{
    const auto it=dropSnapshots.find(token);
    if (it==dropSnapshots.end() || !it->second.Remaining) return;
    auto ground=ReadDropPlacement(world,player,placement,&motion);
    if (!ground || (it->second.Ground && it->second.Ground->Variant!=ground->Variant)) return;
    it->second.Ground=std::move(ground);
    it->second.Settled=true;
    pendingDrops.insert(token);
    if (!QueueDropSnapshot(token)) spdlog::warn("STM drop history: pending release for token {}",token);

    const auto now=std::chrono::steady_clock::now();
    for (auto* peer:world.GetPlayerManager())
        if (const auto character=CampaignAccess::Character(*peer); character && peer!=&player)
            SendDropSnapshot(world,*peer,character,it->second,now);
}

void RecordDropPickup(uint64_t token, uint32_t count)
{
    const auto it = dropSnapshots.find(token);
    if (it == dropSnapshots.end() || count >= it->second.Remaining) return;
    it->second.Remaining = count;
    pendingDrops.insert(token);
    if (!QueueDropSnapshot(token)) spdlog::warn("STM drop history: pending write for token {}", token);
}

LiveDropRegistry::Scope DropScope(const CellIdComponent& cell) noexcept
{
    const bool exterior=bool(cell.WorldSpaceId);
    const auto& id=exterior?cell.WorldSpaceId:cell.Cell;
    return {{id.ModId,id.BaseId},exterior};
}

// Match exactly the same entries as Inventory::AddOrRemoveEntry. Never
// broadcast a debit larger than the authoritative ordinary object stock.
int32_t BoundObjectInventoryDelta(const Inventory& current,const Inventory::Entry& item) noexcept
{
    if(item.Count==INT32_MIN)return 0;
    if(item.Count>=0)return item.Count;
    int64_t remaining=-int64_t{item.Count};
    for(const auto& entry:current.Entries)
    {
        if(entry.Count<=0||!entry.CanBeMerged(item))continue;
        remaining-=(std::min)(remaining,int64_t{entry.Count});
        if(!remaining)break;
    }
    return static_cast<int32_t>(int64_t{item.Count}+remaining);
}
}

InventoryService::InventoryService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_inventoryChangeConnection = aDispatcher.sink<PacketEvent<RequestInventoryChanges>>().connect<&InventoryService::OnInventoryChanges>(this);
    m_inventorySnapshotConnection = aDispatcher.sink<PacketEvent<RequestInventorySnapshot>>().connect<&InventoryService::OnInventorySnapshot>(this);
    m_equipmentChangeConnection = aDispatcher.sink<PacketEvent<RequestEquipmentChanges>>().connect<&InventoryService::OnEquipmentChanges>(this);
    m_drawWeaponConnection = aDispatcher.sink<PacketEvent<DrawWeaponRequest>>().connect<&InventoryService::OnWeaponDrawnRequest>(this);
    m_updateConnection = aDispatcher.sink<UpdateEvent>().connect<&InventoryService::OnUpdate>(this);
}

void InventoryService::OnUpdate(const UpdateEvent&) noexcept
{
    if (pendingDrops.empty() || CampaignAccess::Authority().State()!=CampaignReplication::Link::Mode::Ready) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < m_nextDropWrite) return;
    m_nextDropWrite = now + std::chrono::milliseconds(250);

    try
    {
        for (unsigned attempt = 0; attempt < 16 && !pendingDrops.empty(); ++attempt)
            if (!QueueDropSnapshot(*pendingDrops.begin())) break;
    }
    catch (...) { spdlog::error("STM drop history: retry failed"); }
}

std::vector<LiveDropRegistry::Status> InventoryService::ReconcileLiveDrops(World& world, Player& player,
    const std::vector<uint64_t>& tokens, const std::vector<uint64_t>& originals)
{
    if (tokens.size() > LiveDropRegistry::MaxRecoveryTokens || originals.size()>tokens.size()) return {};
    try
    {
        LoadDropHistory();
        std::vector<LiveDropRegistry::Status> result;
        result.reserve(tokens.size());
        const auto character=CampaignAccess::Character(player);
        for (const auto token : tokens)
        {
            RestoreDrop(world, token);
            if (character && std::find(originals.begin(),originals.end(),token)!=originals.end())
                liveDrops.ConfirmCreator(token,character,player.GetId());
            if (const auto remaining = liveDrops.Remaining(token))
                result.push_back({token, *remaining});
            else if (const auto it = dropSnapshots.find(token); it != dropSnapshots.end())
                result.push_back({token, it->second.Remaining});
        }
        return result;
    }
    catch (...) { spdlog::error("STM drop history: could not reconcile known tokens"); return {}; }
}

void InventoryService::SendLiveDrops(World& world, Player& player) noexcept
{
    if (!bEnableItemDrops || !CampaignAccess::Authority().Automatic()) return;
    try
    {
        const auto character=CampaignAccess::Character(player);
        if (!character) return;
        LoadDropHistory();
        const auto now=std::chrono::steady_clock::now();
        for (const auto& entry:dropSnapshots)
            SendDropSnapshot(world,player,character,entry.second,now);
    }
    catch (...) { spdlog::error("STM drop history: could not send ground snapshots"); }
}

void InventoryService::OnInventoryChanges(const PacketEvent<RequestInventoryChanges>& acMessage) noexcept
{
    auto& message = acMessage.Packet;
    const auto dropBlocked=[&](const char* reason)
    {
        if(message.Drop||message.DropToken)
            spdlog::info("STM drop authority blocked: token {}, reason {}, entity {}, epoch {}, drop {}, count {}",message.DropToken,reason,message.ServerId,message.OwnershipEpoch,message.Drop,message.Item.Count);
    };
    const bool motion=message.Motion.State!=LiveDropMotion::Phase::None;
    const bool originalProof=message.DropToken && !message.Drop && !motion && !message.Item.Count && message.Item.BaseId &&
        !message.QuestId && !message.QuestRef && message.DropPlacement.empty();
    // INT32_MIN cannot be negated by the native signed count API.
    if(!motion&&!originalProof&&(!message.Item.Count||message.Item.Count==INT32_MIN)){dropBlocked("invalid count");return;}

    auto view = m_world.view<InventoryComponent>();

    const auto it = view.find(static_cast<entt::entity>(message.ServerId));

    if (it == view.end())
    {dropBlocked("server entity not tracked");return;}

    if (const auto* cell=m_world.try_get<CellIdComponent>(*it);
        cell && !HomeScope::Compatible(acMessage.pPlayer->GetCellComponent().Cell,cell->Cell))
    {dropBlocked("incompatible home scope");return;}
    if (const auto* cell=m_world.try_get<CellIdComponent>(*it);
        cell && (!acMessage.pPlayer->GetCellComponent().SamePresence(*cell)||
            cell->HasExteriorEstate()||acMessage.pPlayer->GetCellComponent().HasExteriorEstate()))
    {dropBlocked("different presence or exterior estate");return;}

    bool isRemoteNpcInteraction = false;

    const auto* pOwnerComponent = m_world.try_get<OwnerComponent>(*it);
    if (pOwnerComponent)
    {
        const auto* pOwner = pOwnerComponent->GetOwner();
        if (pOwnerComponent->OwnershipEpoch != message.OwnershipEpoch)
        {
            dropBlocked("stale ownership epoch");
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
                dropBlocked("sender is not authorized inventory owner");
                const uint32_t ownerId = pOwner ? pOwner->GetId() : 0;
                spdlog::debug(
                    "Rejected inventory change from player {:X} for actor {:X} because it is owned by player {:X}", acMessage.pPlayer->GetId(), message.ServerId, ownerId);
                return;
            }
        }
    }
    else if (message.OwnershipEpoch != 0)
    {
        dropBlocked("non-actor carried ownership epoch");
        spdlog::warn(
            "Rejected inventory change from player {:X} because object {:X} unexpectedly carried ownership epoch {}",
            acMessage.pPlayer->GetId(), message.ServerId, message.OwnershipEpoch);
        return;
    }

    const bool automatic=CampaignAccess::Authority().Automatic();
    const auto* character=m_world.try_get<CharacterComponent>(*it);
    const bool ownPlayer=character&&character->IsPlayer()&&pOwnerComponent&&
        pOwnerComponent->GetOwner()==acMessage.pPlayer;
    if (automatic && ownPlayer && message.DropToken)
    {
        try
        {
            LoadDropHistory();
            RestoreDrop(m_world, message.DropToken);
        }
        catch (...) { spdlog::error("STM drop history: could not recover token {}", message.DropToken); }
    }
    if (originalProof)
    {
        if (!automatic || !ownPlayer) return;
        auto& player=*acMessage.pPlayer;
        const auto owner=CampaignAccess::Character(player);
        if (!owner) return;
        const auto remaining=liveDrops.VerifyOriginal(message.DropToken,owner,{message.Item.BaseId.ModId,message.Item.BaseId.BaseId});
        if (!remaining) return;
        const bool newProof=liveDrops.CreatorPlayer(message.DropToken)!=player.GetId();
        liveDrops.ConfirmCreator(message.DropToken,owner,player.GetId());
        NotifyInventoryChanges status;
        status.DropToken=message.DropToken;
        status.DropRemaining=*remaining;
        player.Send(status);
        if (newProof) spdlog::info("STM drop: confirmed restored original token {}, remaining {}",message.DropToken,*remaining);
        if (newProof && *remaining)
            for (auto* peer:m_world.GetPlayerManager())
                SendLiveDrops(m_world,*peer);
        return;
    }
    if (motion)
    {
        const auto* movement=m_world.try_get<MovementComponent>(*it);
        if (!automatic || !bEnableItemDrops || !ownPlayer || !movement || !message.DropToken ||
            message.Drop || message.Item.Count || !message.Motion.Valid() ||
            !message.Motion.Near(movement->Position.x,movement->Position.y,movement->Position.z,1536.f)) return;
        const auto scope=DropScope(acMessage.pPlayer->GetCellComponent());
        const auto sender=CampaignAccess::Character(*acMessage.pPlayer);
        if (!liveDrops.Move(message.DropToken,sender,scope,message.Motion.State,std::chrono::steady_clock::now())) return;
        liveDrops.ConfirmCreator(message.DropToken,sender,acMessage.pPlayer->GetId());
        NotifyInventoryChanges notify;
        notify.DropToken=message.DropToken;
        notify.Motion=message.Motion;
        notify.Motion.Tick=GameServer::Get()->GetTick();
        GameServer::Get()->SendToPlayersInRange(notify,*it,acMessage.GetSender());
        if (message.Motion.State==LiveDropMotion::Phase::Released)
        {
            spdlog::info("STM drop motion authority: token {}, release relayed",message.DropToken);
            try { RecordDropRelease(m_world,*acMessage.pPlayer,message.DropToken,
                {message.DropPlacement.data(),message.DropPlacement.size()},message.Motion); }
            catch (...) { spdlog::error("STM drop history: could not record release of token {}",message.DropToken); }
        }
        return;
    }
    // A replayed drop token, including a consumed tombstone, must not
    // debit the server's copy of the actor inventory a second time.
    if (automatic&&ownPlayer&&message.Drop&&message.Item.Count<0&&message.DropToken&&
        (liveDrops.Remaining(message.DropToken)||dropSnapshots.contains(message.DropToken))) return;
    auto& inventoryComponent = view.get<InventoryComponent>(*it);
    auto appliedItem=message.Item;
    // Ordinary objects have one server-owned stock. Actors use their
    // existing owner/epoch and native snapshot paths; do not change those.
    if(!pOwnerComponent&&m_world.try_get<ObjectComponent>(*it))
        appliedItem.Count=BoundObjectInventoryDelta(inventoryComponent.Content,message.Item);
    if(!appliedItem.Count)return;
    std::optional<LiveDropRegistry::State::Claim> pickup;
    if(automatic&&ownPlayer&&!message.Drop&&message.DropToken&&appliedItem.Count>0)
    {
        const LiveDropRegistry::Base base{appliedItem.BaseId.ModId,appliedItem.BaseId.BaseId};
        pickup=liveDrops.ClaimPickup(message.DropToken,base,static_cast<uint32_t>(appliedItem.Count));
        if(pickup)
        {
            if (pickup->Accepted)
                try { RecordDropPickup(message.DropToken, pickup->Remaining); }
                catch (...) { spdlog::error("STM drop history: could not record pickup of token {}", message.DropToken); }
            const auto excess=appliedItem.Count-static_cast<int32_t>(pickup->Accepted);
            appliedItem.Count=static_cast<int32_t>(pickup->Accepted);
            // The picker already received its native delta. Correct only the
            // rejected part using the existing owner-inventory notification.
            // No pre-pickup permit, journal write or receipt is introduced.
            if(excess>0)
            {
                NotifyInventoryChanges correction;
                correction.ServerId=message.ServerId;
                correction.OwnershipEpoch=message.OwnershipEpoch;
                correction.Item=message.Item;
                correction.Item.Count=-excess;
                correction.DropToken=message.DropToken;
                correction.DropRemaining=pickup->Remaining;
                acMessage.pPlayer->Send(correction);
            }
        }
    }
    if(!appliedItem.Count)return;
    inventoryComponent.Content.AddOrRemoveEntry(appliedItem);
    bool sharedOriginal=false;
    if (message.QuestId && message.QuestRef && message.Item.IsQuestItem &&
        message.Item.Count != 0 && !message.Drop && acMessage.pPlayer->GetCharacter() &&
        *acMessage.pPlayer->GetCharacter() == *it)
        sharedOriginal=CampaignAccess::RecordQuestItemChange(m_world,*acMessage.pPlayer,message);

    if (!message.UpdateClients && !isRemoteNpcInteraction)
    {dropBlocked("UpdateClients flag disabled");return;}

    // The old positive quest-item delta auto-copies a remote player's item
    // into the local backpack. A confirmed original already has a holder.
    // Use STR's existing remote actor snapshot instead; no packet ABI change.
    if (sharedOriginal&&message.Item.Count>0)
    {
        NotifyInventorySnapshot snapshot;
        snapshot.ServerId=message.ServerId;
        snapshot.OwnershipEpoch=message.OwnershipEpoch;
        snapshot.CurrentInventory=inventoryComponent.Content;
        if (!GameServer::Get()->SendToPlayersInRange(snapshot,*it,acMessage.GetSender()))
            spdlog::debug("Could not relay shared quest inventory snapshot");
        return;
    }

    NotifyInventoryChanges notify;
    notify.ServerId = message.ServerId;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.Item = appliedItem;

    // Keep the ordinary inventory event path. Native world copies are
    // identified independently of the actor's inventory and the disk journal.
    notify.Drop=bEnableItemDrops&&!automatic&&!isRemoteNpcInteraction&&message.Drop;
    if (automatic&&ownPlayer&&message.DropToken)
    {
        const LiveDropRegistry::Base base{appliedItem.BaseId.ModId,appliedItem.BaseId.BaseId};
        const auto creator = CampaignAccess::Character(*acMessage.pPlayer);
        const auto scope = DropScope(acMessage.pPlayer->GetCellComponent());
        const auto count = message.Drop&&appliedItem.Count<0?static_cast<uint32_t>(-appliedItem.Count):0;
        if (bEnableItemDrops&&count&&liveDrops.Drop(message.DropToken,creator,base,count,scope))
        {
            liveDrops.ConfirmCreator(message.DropToken,creator,acMessage.pPlayer->GetId());
            notify.Drop=true;
            notify.DropToken=message.DropToken;
            notify.DropRemaining=static_cast<uint32_t>(-appliedItem.Count);
        }
        else if (pickup)
        {
            notify.DropToken=message.DropToken;
            notify.DropRemaining=pickup->Remaining;
            // The original drop owner may now be outside the picking
            // actor's range. Every connected peer can retire its exact
            // copy; normal actor ownership checks still apply to inventory.
            GameServer::Get()->SendToPlayers(notify,acMessage.GetSender());
            spdlog::info("STM pickup authority: token {}, accepted {}, remaining {}",message.DropToken,pickup->Accepted,pickup->Remaining);
            return;
        }
    }

    if(message.Drop&&!notify.Drop)
    {
        const char* reason=!bEnableItemDrops?"server item drops disabled":
            isRemoteNpcInteraction?"remote NPC interaction":
            automatic&&!ownPlayer?"automatic mode requires player ownership":
            automatic&&!message.DropToken?"automatic mode requires native stack token":
            appliedItem.Count>=0?"non-negative drop delta":"live drop registry rejected projection";
        dropBlocked(reason);
    }
    const entt::entity cOrigin = static_cast<entt::entity>(message.ServerId);
    const bool relayed=GameServer::Get()->SendToPlayersInRange(notify, cOrigin, acMessage.GetSender());
    if (automatic && ownPlayer && notify.Drop && notify.DropToken)
        try
        {
            const std::string_view placement=appliedItem.IsQuestItem?std::string_view{}:
                std::string_view(message.DropPlacement.data(),message.DropPlacement.size());
            RecordDrop(m_world, *acMessage.pPlayer, notify.DropToken, {appliedItem.BaseId.ModId, appliedItem.BaseId.BaseId},
                notify.DropRemaining, DropScope(acMessage.pPlayer->GetCellComponent()),
                placement);
        }
        catch (...) { spdlog::error("STM drop history: could not record token {}", notify.DropToken); }
    if(message.Drop||message.DropToken)
        spdlog::info("STM drop relay: token {}, applied count {}, projected drop {}, relayed {}",message.DropToken,appliedItem.Count,notify.Drop,relayed);
    if (!relayed)
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void InventoryService::OnInventorySnapshot(const PacketEvent<RequestInventorySnapshot>& acMessage) noexcept
{
    auto& message = acMessage.Packet;

    auto view = m_world.view<InventoryComponent, OwnerComponent>();

    const auto it = view.find(static_cast<entt::entity>(message.ServerId));

    if (it == view.end())
        return;

    if (const auto* cell=m_world.try_get<CellIdComponent>(*it);
        cell && !HomeScope::Compatible(acMessage.pPlayer->GetCellComponent().Cell,cell->Cell)) return;
    if (const auto* cell=m_world.try_get<CellIdComponent>(*it);
        cell && (!acMessage.pPlayer->GetCellComponent().SamePresence(*cell)||
            cell->HasExteriorEstate()||acMessage.pPlayer->GetCellComponent().HasExteriorEstate())) return;

    const auto& ownerComponent = view.get<OwnerComponent>(*it);
    if (!ownerComponent.IsCurrentOwner(acMessage.pPlayer, message.OwnershipEpoch))
    {
        const uint32_t ownerId = ownerComponent.GetOwner() ? ownerComponent.GetOwner()->GetId() : 0;
        spdlog::debug(
            "Rejected inventory snapshot from player {:X} for actor {:X}; current owner is {:X} and requested epoch {} does not match {}",
            acMessage.pPlayer->GetId(), message.ServerId, ownerId, message.OwnershipEpoch, ownerComponent.OwnershipEpoch);
        return;
    }

    view.get<InventoryComponent>(*it).Content = message.CurrentInventory;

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

    if (const auto* cell=m_world.try_get<CellIdComponent>(*it);
        cell && !HomeScope::Compatible(acMessage.pPlayer->GetCellComponent().Cell,cell->Cell)) return;
    if (const auto* cell=m_world.try_get<CellIdComponent>(*it);
        cell && (!acMessage.pPlayer->GetCellComponent().SamePresence(*cell)||
            cell->HasExteriorEstate()||acMessage.pPlayer->GetCellComponent().HasExteriorEstate())) return;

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
