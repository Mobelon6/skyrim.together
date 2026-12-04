#include <Services/CharacterService.h>
#include <Services/CampaignAccess.h>
#include <HomeRegistry.h>
#include <Components.h>
#include <GameServer.h>
#include <World.h>
#include <NpcTrace.h>

#include <Events/CharacterSpawnedEvent.h>
#include <Events/CharacterExteriorCellChangeEvent.h>
#include <Events/CharacterInteriorCellChangeEvent.h>
#include <Events/PlayerEnterWorldEvent.h>
#include <Events/UpdateEvent.h>
#include <Events/CharacterRemoveEvent.h>
#include <Events/OwnershipTransferEvent.h>

#include <Game/OwnerView.h>

#include <Messages/AssignCharacterRequest.h>
#include <Messages/AssignCharacterResponse.h>
#include <Messages/ServerReferencesMoveRequest.h>
#include <Messages/ClientReferencesMoveRequest.h>
#include <Messages/RequestActionEvents.h>
#include <Messages/NotifyActionEvents.h>
#include <Messages/CharacterSpawnRequest.h>
#include <Messages/RequestFactionsChanges.h>
#include <Messages/NotifyFactionsChanges.h>
#include <Messages/NotifyRemoveCharacter.h>
#include <Messages/RequestOwnershipTransfer.h>
#include <Messages/NotifyOwnershipTransfer.h>
#include <Messages/RequestOwnershipClaim.h>
#include <Messages/MountRequest.h>
#include <Messages/NotifyMount.h>
#include <Messages/NewPackageRequest.h>
#include <Messages/NotifyNewPackage.h>
#include <Messages/RequestRespawn.h>
#include <Messages/NotifyRespawn.h>
#include <Messages/SyncExperienceRequest.h>
#include <Messages/NotifySyncExperience.h>
#include <Messages/DialogueRequest.h>
#include <Messages/NotifyDialogue.h>
#include <Structs/DialogueAnchor.h>
#include <Messages/SubtitleRequest.h>
#include <Messages/NotifySubtitle.h>
#include <Messages/NotifyActorTeleport.h>

#include <Setting.h>
#include <optional>
namespace
{
Console::Setting bEnableXpSync{"Gameplay:bEnableXpSync", "Syncs combat XP within the party", false};
}

CharacterService::CharacterService(World& aWorld, entt::dispatcher& aDispatcher) noexcept
    : m_world(aWorld)
    , m_updateConnection(aDispatcher.sink<UpdateEvent>().connect<&CharacterService::OnUpdate>(this))
    , m_interiorCellChangeEventConnection(aDispatcher.sink<CharacterInteriorCellChangeEvent>().connect<&CharacterService::OnCharacterInteriorCellChange>(this))
    , m_exteriorCellChangeEventConnection(aDispatcher.sink<CharacterExteriorCellChangeEvent>().connect<&CharacterService::OnCharacterExteriorCellChange>(this))
    , m_characterAssignRequestConnection(aDispatcher.sink<PacketEvent<AssignCharacterRequest>>().connect<&CharacterService::OnAssignCharacterRequest>(this))
    , m_transferOwnershipConnection(aDispatcher.sink<PacketEvent<RequestOwnershipTransfer>>().connect<&CharacterService::OnOwnershipTransferRequest>(this))
    , m_ownershipTransferEventConnection(aDispatcher.sink<OwnershipTransferEvent>().connect<&CharacterService::OnOwnershipTransferEvent>(this))
    , m_claimOwnershipConnection(aDispatcher.sink<PacketEvent<RequestOwnershipClaim>>().connect<&CharacterService::OnOwnershipClaimRequest>(this))
    , m_removeCharacterConnection(aDispatcher.sink<CharacterRemoveEvent>().connect<&CharacterService::OnCharacterRemoveEvent>(this))
    , m_characterSpawnedConnection(aDispatcher.sink<CharacterSpawnedEvent>().connect<&CharacterService::OnCharacterSpawned>(this))
    , m_referenceMovementSnapshotConnection(aDispatcher.sink<PacketEvent<ClientReferencesMoveRequest>>().connect<&CharacterService::OnReferencesMoveRequest>(this))
    , m_actionEventsConnection(aDispatcher.sink<PacketEvent<RequestActionEvents>>().connect<&CharacterService::OnActionEventsRequest>(this))
    , m_factionsChangesConnection(aDispatcher.sink<PacketEvent<RequestFactionsChanges>>().connect<&CharacterService::OnFactionsChanges>(this))
    , m_mountConnection(aDispatcher.sink<PacketEvent<MountRequest>>().connect<&CharacterService::OnMountRequest>(this))
    , m_newPackageConnection(aDispatcher.sink<PacketEvent<NewPackageRequest>>().connect<&CharacterService::OnNewPackageRequest>(this))
    , m_requestRespawnConnection(aDispatcher.sink<PacketEvent<RequestRespawn>>().connect<&CharacterService::OnRequestRespawn>(this))
    , m_syncExperienceConnection(aDispatcher.sink<PacketEvent<SyncExperienceRequest>>().connect<&CharacterService::OnSyncExperienceRequest>(this))
    , m_dialogueConnection(aDispatcher.sink<PacketEvent<DialogueRequest>>().connect<&CharacterService::OnDialogueRequest>(this))
    , m_subtitleConnection(aDispatcher.sink<PacketEvent<SubtitleRequest>>().connect<&CharacterService::OnSubtitleRequest>(this))
{
}

void CharacterService::Serialize(World& aRegistry, entt::entity aEntity, CharacterSpawnRequest* apSpawnRequest) noexcept
{
    const auto& characterComponent = aRegistry.get<CharacterComponent>(aEntity);

    apSpawnRequest->ServerId = World::ToInteger(aEntity);
    apSpawnRequest->AppearanceBuffer = characterComponent.SaveBuffer;
    apSpawnRequest->ChangeFlags = characterComponent.ChangeFlags;
    apSpawnRequest->FaceTints = characterComponent.FaceTints;
    apSpawnRequest->FactionsContent = characterComponent.FactionsContent;
    apSpawnRequest->IsDead = characterComponent.IsDead();
    apSpawnRequest->IsPlayer = characterComponent.IsPlayer();
    apSpawnRequest->IsWeaponDrawn = characterComponent.IsWeaponDrawn();
    apSpawnRequest->IsPlayerSummon = characterComponent.IsPlayerSummon();
    apSpawnRequest->PlayerId = characterComponent.PlayerId;

    const auto* pOwnerComponent = aRegistry.try_get<OwnerComponent>(aEntity);
    if (pOwnerComponent)
    {
        apSpawnRequest->OwnershipEpoch = pOwnerComponent->OwnershipEpoch;
    }

    const auto* pFormIdComponent = aRegistry.try_get<FormIdComponent>(aEntity);
    if (pFormIdComponent)
    {
        apSpawnRequest->FormId = pFormIdComponent->Id;
    }

    const auto* pInventoryComponent = aRegistry.try_get<InventoryComponent>(aEntity);
    if (pInventoryComponent)
    {
        apSpawnRequest->InventoryContent = pInventoryComponent->Content;
    }

    const auto* pActorValuesComponent = aRegistry.try_get<ActorValuesComponent>(aEntity);
    if (pActorValuesComponent)
    {
        apSpawnRequest->InitialActorValues = pActorValuesComponent->CurrentActorValues;
    }

    if (characterComponent.BaseId)
    {
        apSpawnRequest->BaseId = characterComponent.BaseId.Id;
    }

    if (characterComponent.LeveledNpcPickId)
    {
        apSpawnRequest->LeveledNpcPickId = characterComponent.LeveledNpcPickId.Id;
    }

    const auto* pMovementComponent = aRegistry.try_get<MovementComponent>(aEntity);
    if (pMovementComponent)
    {
        apSpawnRequest->Position = pMovementComponent->Position;
        apSpawnRequest->Rotation.x = pMovementComponent->Rotation.x;
        apSpawnRequest->Rotation.y = pMovementComponent->Rotation.z;
    }

    const auto* pCellIdComponent = aRegistry.try_get<CellIdComponent>(aEntity);
    if (pCellIdComponent)
    {
        apSpawnRequest->CellId = pCellIdComponent->Cell;
        apSpawnRequest->WorldSpaceId = pCellIdComponent->WorldSpaceId;
    }

    auto& animationComponent = aRegistry.get<AnimationComponent>(aEntity);
    apSpawnRequest->ActionsToReplay = animationComponent.ActionsReplayCache.FormRefinedReplayChain();
}

void CharacterService::OnUpdate(const UpdateEvent&) const noexcept
{
    ProcessFactionsChanges();
}

void CharacterService::OnCharacterExteriorCellChange(const CharacterExteriorCellChangeEvent& acEvent) const noexcept
{
    CharacterSpawnRequest spawnMessage;
    Serialize(m_world, acEvent.Entity, &spawnMessage);

    NotifyRemoveCharacter removeMessage;
    removeMessage.ServerId = World::ToInteger(acEvent.Entity);

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (acEvent.Owner == pPlayer)
            continue;

        const auto* location=m_world.try_get<CellIdComponent>(acEvent.Entity);
        if (location&&location->WorldSpaceId&&location->IsInRange(pPlayer->GetCellComponent(),false))
            pPlayer->Send(spawnMessage);
        else
            pPlayer->Send(removeMessage);
    }
}

void CharacterService::OnCharacterInteriorCellChange(const CharacterInteriorCellChangeEvent& acEvent) const noexcept
{
    CharacterSpawnRequest spawnMessage;
    Serialize(m_world, acEvent.Entity, &spawnMessage);

    NotifyRemoveCharacter removeMessage;
    removeMessage.ServerId = World::ToInteger(acEvent.Entity);

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (acEvent.Owner == pPlayer)
            continue;

        const auto* location=m_world.try_get<CellIdComponent>(acEvent.Entity);
        if (location&&!location->WorldSpaceId&&location->IsInRange(pPlayer->GetCellComponent(),false))
            pPlayer->Send(spawnMessage);
        else
            pPlayer->Send(removeMessage);
    }
}

void CharacterService::OnAssignCharacterRequest(const PacketEvent<AssignCharacterRequest>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;
    const auto& refId = message.ReferenceId;

    const auto isPlayer = (refId.ModId == 0 && refId.BaseId == 0x14);
    const auto isCustom = isPlayer || refId.ModId == std::numeric_limits<uint32_t>::max();
    if (!SpatialEpoch::Finite(message.Position.x, message.Position.y, message.Position.z)) return;
    // The legacy assignment packet has no exterior estate/transition identity.
    // Refuse rather than treat a private exterior as the ordinary world.
    if (acMessage.pPlayer->GetCellComponent().HasExteriorEstate()) return;
    if (!HomeScope::AdmittedCell(acMessage.pPlayer->GetCellComponent().Cell,message.CellId,message.WorldSpaceId)) return;
    if (!isPlayer && HomeRegistry::Scoped(message.CellId.ModId))
    {
        auto& link=CampaignAccess::Authority();
        if (link.State()!=CampaignReplication::Link::Mode::Ready ||
            !HomeRegistry::OwnsCell(link.Journal,CampaignAccess::Character(*acMessage.pPlayer),
                message.CellId.ModId,message.CellId.BaseId)) return;
    }

    // Check if id is the player
    if (!isCustom)
    {
        // Look for the character
        auto view = m_world.view<FormIdComponent, ActorValuesComponent, CharacterComponent, MovementComponent, CellIdComponent, OwnerComponent, InventoryComponent>();

        const auto itor = std::find_if(
            std::begin(view), std::end(view),
            [view, refId, cell=message.CellId,sender=acMessage.pPlayer](auto entity)
            {
                const auto& formIdComponent = view.get<FormIdComponent>(entity);
                const auto& location=view.get<CellIdComponent>(entity);
                return sender->GetCellComponent().SamePresence(location)&&
                    HomeScope::ReferenceMatches(formIdComponent.Id,location.Cell,refId,cell);
            });

        if (itor != std::end(view))
        {
            auto& ownerComponent = view.get<OwnerComponent>(*itor);
            if (!ownerComponent.GetOwner())
            {
                if (!ResumeLeveledActor(*itor, *acMessage.pPlayer, message))
                    CreateCharacter(acMessage);
                return;
            }

            spdlog::debug("FormId: {:x}:{:x} is already managed", refId.ModId, refId.BaseId);

            auto& characterComponent = view.get<CharacterComponent>(*itor);
            const bool isOwner = ownerComponent.GetOwner() == acMessage.pPlayer;
            const bool transferToLeader = !isOwner && CanClaimOwnership(acMessage.pPlayer, *itor, ownerComponent.OwnershipEpoch, OwnershipTransferReason::LeaderAssignment);

            if (!characterComponent.LeveledNpcPickId && message.LeveledNpcPickId != GameId{})
            {
                characterComponent.LeveledNpcPickId = FormIdComponent(message.LeveledNpcPickId);
                spdlog::debug(
                    "Stored previously unknown leveled NPC pick {:x}:{:x} for FormId {:x}:{:x}",
                    message.LeveledNpcPickId.ModId,
                    message.LeveledNpcPickId.BaseId,
                    refId.ModId,
                    refId.BaseId);
            }

            AssignCharacterResponse response{};
            response.Cookie = message.Cookie;
            response.Owner = isOwner;
            PopulateAssignmentResponse(*itor, response);
            acMessage.pPlayer->Send(response);

            // The assignment response establishes a remote component before the grant arrives.
            if (transferToLeader)
                TransferOwnership(acMessage.pPlayer, *itor, OwnershipTransferReason::LeaderAssignment);

            return;
        }
    }

    // This entity has no owner create it
    CreateCharacter(acMessage);
}

void CharacterService::OnOwnershipTransferRequest(const PacketEvent<RequestOwnershipTransfer>& acMessage) const noexcept
{
    const auto& message = acMessage.Packet;

    const entt::entity cEntity = static_cast<entt::entity>(message.ServerId);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent, MovementComponent>();
    const auto it = view.find(cEntity);
    if (it == view.end())
    {
        spdlog::debug("Ignored ownership release from player {:X} for missing actor {:X}", acMessage.pPlayer->GetId(), message.ServerId);
        return;
    }

    auto& ownerComponent = view.get<OwnerComponent>(*it);
    if (ownerComponent.GetOwner() != acMessage.pPlayer || ownerComponent.OwnershipEpoch != message.OwnershipEpoch)
    {
        const uint32_t ownerId = ownerComponent.GetOwner() ? ownerComponent.GetOwner()->GetId() : 0;
        spdlog::debug(
            "Ignored ownership release from player {:X} for actor {:X}; current owner is {:X} and requested epoch {} does not match {}",
            acMessage.pPlayer->GetId(), message.ServerId, ownerId, message.OwnershipEpoch, ownerComponent.OwnershipEpoch);
        return;
    }

    if (message.Reason != OwnershipReleaseReason::Relinquish && message.Reason != OwnershipReleaseReason::DeclineGrant)
    {
        spdlog::warn("Ignored ownership release with invalid reason from player {:X} for actor {:X}", acMessage.pPlayer->GetId(), message.ServerId);
        return;
    }

    auto& characterComponent = view.get<CharacterComponent>(*it);
    if (characterComponent.IsPlayerSummon())
    {
        spdlog::info("Removing summon {:X} after player {:X} relinquished ownership", message.ServerId, acMessage.pPlayer->GetId());
        m_world.GetDispatcher().trigger(CharacterRemoveEvent(message.ServerId));
        return;
    }

    // Send the final pose to peers in the old area before granting a new
    // simulator. The next simulator gets the updated snapshot on handoff.
    if (message.Reason == OwnershipReleaseReason::Relinquish && (message.WorldSpaceId || message.CellId) &&
        SpatialEpoch::Finite(message.Position.x, message.Position.y, message.Position.z) &&
        !view.get<CellIdComponent>(*it).HasExteriorEstate() &&
        !HomeScope::Private(view.get<CellIdComponent>(*it).Cell.ModId) && !HomeScope::Private(message.CellId.ModId))
    {
        const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(cEntity);
        if (pFormIdComponent)
        {
            NotifyActorTeleport notify{};
            notify.ServerId = message.ServerId;
            notify.OwnershipEpoch = ownerComponent.OwnershipEpoch;
            notify.FormId = pFormIdComponent->Id;
            notify.WorldSpaceId = message.WorldSpaceId;
            notify.CellId = message.CellId;
            notify.Position = message.Position;

            GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.pPlayer);
        }

        auto& cellIdComponent = view.get<CellIdComponent>(*it);
        cellIdComponent.WorldSpaceId = message.WorldSpaceId;
        cellIdComponent.Cell = message.CellId;
        cellIdComponent.CenterCoords = GridCellCoords::CalculateGridCellCoords(message.Position);

        auto& movementComponent = view.get<MovementComponent>(*it);
        movementComponent.Position = message.Position;
    }

    // A normal release starts a fresh search. A declined grant continues the current
    // search, retaining failed candidates so unloaded clients cannot bounce ownership.
    if (message.Reason == OwnershipReleaseReason::Relinquish)
    {
        RememberLeveledSimulator(ownerComponent, characterComponent);
        ownerComponent.InvalidOwners.clear();
    }

    ownerComponent.InvalidOwners.push_back(acMessage.pPlayer);

    TransferToNextOwner(cEntity, OwnershipTransferReason::Relinquish);
}

void CharacterService::OnOwnershipTransferEvent(const OwnershipTransferEvent& acEvent) const noexcept
{
    // A disconnect starts a fresh search; previously unavailable clients may be ready now.
    const auto view = m_world.view<OwnerComponent>();
    if (const auto it = view.find(acEvent.Entity); it != view.end() && view.get<OwnerComponent>(*it).GetOwner())
    {
        view.get<OwnerComponent>(*it).InvalidOwners.clear();
        TransferToNextOwner(acEvent.Entity, OwnershipTransferReason::OwnerUnavailable);
    }
}

void CharacterService::OnCharacterRemoveEvent(const CharacterRemoveEvent& acEvent) const noexcept
{
    const auto view = m_world.view<OwnerComponent>();
    const auto it = view.find(static_cast<entt::entity>(acEvent.ServerId));
    if (it == view.end())
        return;

    GameServer::Get()->GetWorld().GetScriptService().HandleCharacterDestoy(*it);

    NotifyRemoveCharacter response;
    response.ServerId = acEvent.ServerId;

    const auto* character = m_world.try_get<CharacterComponent>(*it);
    const auto epoch = view.get<OwnerComponent>(*it).OwnershipEpoch;
    for (auto pPlayer : m_world.GetPlayerManager())
    {
        pPlayer->Send(response);
        if (character && !character->IsPlayer())
            NpcTrace::Record(response.ServerId, epoch, pPlayer->GetId(), "removal-dispatched", "server-retired-actor");
    }

    m_world.destroy(*it);
    spdlog::debug("Character destroyed {:X}", acEvent.ServerId);
}

void CharacterService::OnOwnershipClaimRequest(const PacketEvent<RequestOwnershipClaim>& acMessage) const noexcept
{
    const auto& message = acMessage.Packet;
    const entt::entity cEntity = static_cast<entt::entity>(message.ServerId);

    if (message.ExpectedOwnershipEpoch==RequestOwnershipClaim::ReplicaOnly)
    {
        const auto* owner=m_world.try_get<OwnerComponent>(cEntity);
        const auto* character=m_world.try_get<CharacterComponent>(cEntity);
        const auto* location=m_world.try_get<CellIdComponent>(cEntity);
        const char* rejection = nullptr;
        if (!owner || !owner->GetOwner() || !character || !location)
            rejection = "actor-unavailable";
        else if (owner->GetOwner() == acMessage.pPlayer)
            rejection = "requester-is-simulator";
        else if (!acMessage.pPlayer->GetCharacter())
            rejection = "requester-character-unavailable";
        else if (!location->IsInRange(acMessage.pPlayer->GetCellComponent(), character->IsDragon()))
            rejection = "outside-actor-area";
        if (rejection)
        {
            NpcTrace::Record(message.ServerId, owner ? owner->OwnershipEpoch : 0,
                acMessage.pPlayer->GetId(), "snapshot-request-refused", rejection);
            return;
        }
        CharacterSpawnRequest spawn{};
        Serialize(m_world,cEntity,&spawn);
        acMessage.pPlayer->Send(spawn);
        return;
    }

    if (!CanClaimOwnership(acMessage.pPlayer, cEntity, message.ExpectedOwnershipEpoch, OwnershipTransferReason::LeaderClaim))
    {
        // A claim from an older epoch means the leader missed a transfer and would keep claiming with it.
        // Send it the current owner so it catches up and can claim again.
        const auto view = m_world.view<OwnerComponent, CharacterComponent>();
        const auto it = view.find(cEntity);
        if (it == view.end())
            return;

        const auto* cell=m_world.try_get<CellIdComponent>(cEntity);
        if (cell && !HomeScope::Compatible(acMessage.pPlayer->GetCellComponent().Cell,cell->Cell)) return;
        if (cell&&!acMessage.pPlayer->GetCellComponent().SamePresence(*cell)) return;
        const auto& ownerComponent = view.get<OwnerComponent>(*it);
        Player* const pOwner = ownerComponent.GetOwner();
        if (!pOwner || pOwner == acMessage.pPlayer || message.ExpectedOwnershipEpoch >= ownerComponent.OwnershipEpoch)
            return;

        NotifyOwnershipTransfer notify{};
        notify.ServerId = message.ServerId;
        notify.OwnerPlayerId = pOwner->GetId();
        notify.OwnershipEpoch = ownerComponent.OwnershipEpoch;
        notify.CurrentActorData = BuildActorData(cEntity);
        notify.LeveledNpcPickId = view.get<CharacterComponent>(*it).LeveledNpcPickId.Id;
        notify.FactionsContent = view.get<CharacterComponent>(*it).FactionsContent;
        acMessage.pPlayer->Send(notify);
        return;
    }

    TransferOwnership(acMessage.pPlayer, cEntity, OwnershipTransferReason::LeaderClaim);
}

void CharacterService::OnCharacterSpawned(const CharacterSpawnedEvent& acEvent) const noexcept
{
    CharacterSpawnRequest message;
    Serialize(m_world, acEvent.Entity, &message);

    const auto& ownerComp = m_world.get<OwnerComponent>(acEvent.Entity);
    if (!GameServer::Get()->SendToPlayersInRange(message, acEvent.Entity, ownerComp.GetOwner()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);

    GameServer::Get()->GetWorld().GetScriptService().HandleCharacterSpawn(acEvent.Entity);
}

void CharacterService::OnReferencesMoveRequest(const PacketEvent<ClientReferencesMoveRequest>& acMessage) const noexcept
{
    OwnerView<MovementComponent, CellIdComponent, CharacterComponent> view(m_world, acMessage.GetSender());

    auto& message = acMessage.Packet;
    if (message.SpatialEpoch!=acMessage.pPlayer->LocationEpoch()) return;

    // Relayed as soon as it arrives, with the owner's capture tick, so receivers can schedule it on the owner's timeline.
    // Snapshots can arrive out of order, receivers sort them out.
    Map<Player*, ServerReferencesMoveRequest> messages;
    Vector<uint32_t> reassign;

    for (auto& [id, movement] : message.Updates)
    {
        const auto entity = static_cast<entt::entity>(id);

        auto itor = view.find(entity);
        if (itor == std::end(view))
        {
            spdlog::debug("{:x} requested move of {:x} but does not exist", acMessage.pPlayer->GetConnectionId(), World::ToInteger(entity));
            continue;
        }

        auto& movementComponent = view.get<MovementComponent>(*itor);
        auto& cellIdComponent = view.get<CellIdComponent>(*itor);
        const auto& characterComponent = view.get<CharacterComponent>(*itor);
        auto& owner=m_world.get<OwnerComponent>(*itor);
        if (!owner.IsCurrentOwner(acMessage.pPlayer,movement.OwnershipEpoch)||
            !SpatialEpoch::Finite(movement.Position.x,movement.Position.y,movement.Position.z)) continue;

        const auto& senderLocation=acMessage.pPlayer->GetCellComponent();
        if (senderLocation.HasExteriorEstate()||cellIdComponent.HasExteriorEstate()) continue;
        const auto& senderCell=senderLocation.Cell;
        const bool scoped=HomeScope::Private(senderCell.ModId) || HomeScope::Private(cellIdComponent.Cell.ModId) || HomeScope::Private(movement.CellId.ModId);
        if (scoped)
        {
            if (!HomeScope::AdmittedCell(senderCell,movement.CellId,movement.WorldSpaceId)) continue;
            if (characterComponent.IsPlayer())
            {
                // Reliable cell enter, not an old unreliable movement sample.
                if (movement.CellId!=senderCell || cellIdComponent.Cell!=senderCell) continue;
            }
            else if (!HomeScope::Compatible(cellIdComponent.Cell,movement.CellId))
            {
                // Discover the actor again instead of moving the old instance ID.
                reassign.push_back(id);
                continue;
            }
        }
        const auto order=movementComponent.LastMovement.Observe(movement.OwnershipEpoch,message.SpatialEpoch,message.Tick);
        if (order==SpatialEpoch::Order::Duplicate) continue;
        const auto previousLocation = cellIdComponent;
        // Keep historical interpolation points only in the same physical cell;
        // never let a delayed packet change the authoritative pose or routing.
        if (order==SpatialEpoch::Order::Historical)
        {
            if (cellIdComponent.Cell!=movement.CellId||cellIdComponent.WorldSpaceId!=movement.WorldSpaceId) continue;
        }
        else
        {
            movementComponent.Tick = message.Tick;
            movementComponent.Position = movement.Position;
            movementComponent.Rotation = glm::vec3(movement.Rotation.x, 0.f, movement.Rotation.y);
            movementComponent.Variables = movement.Variables;
            movementComponent.Direction = movement.Direction;

            cellIdComponent.Cell = movement.CellId;
            cellIdComponent.WorldSpaceId = movement.WorldSpaceId;
            cellIdComponent.CenterCoords = GridCellCoords::CalculateGridCellCoords(movement.Position.x, movement.Position.y);
            RememberLeveledSimulator(owner, characterComponent);
        }

        const bool npcChangedArea = order == SpatialEpoch::Order::Newest && !characterComponent.IsPlayer() &&
            (previousLocation.Cell != cellIdComponent.Cell || previousLocation.WorldSpaceId != cellIdComponent.WorldSpaceId ||
                previousLocation.CenterCoords != cellIdComponent.CenterCoords);
        std::optional<CharacterSpawnRequest> enteredSnapshot;
        for (auto pPlayer : m_world.GetPlayerManager())
        {
            const auto& viewerLocation = pPlayer->GetCellComponent();
            if (pPlayer == acMessage.pPlayer || !cellIdComponent.IsInRange(viewerLocation, characterComponent.IsDragon()))
                continue;

            // NPCs can enter a player's area without a player cell event. The
            // first movement relay may reach a peer that has no replica yet.
            if (npcChangedArea && !previousLocation.IsInRange(viewerLocation, characterComponent.IsDragon()))
            {
                if (!enteredSnapshot)
                    Serialize(m_world, entity, &enteredSnapshot.emplace());
                pPlayer->Send(*enteredSnapshot);
                spdlog::debug("STM npc trace: actor {:X} entered player {} area in cell {:X} at ownership epoch {}",
                    id, pPlayer->GetId(), cellIdComponent.Cell.LogFormat(), owner.OwnershipEpoch);
            }

            auto& relay = messages[pPlayer];
            relay.SpatialEpoch=pPlayer->LocationEpoch();
            relay.Tick = message.Tick;
            relay.Updates[id] = movement;
        }
    }

    // Sent right away, Nagle would hold every relay back by up to 5 ms waiting for more to share the packet with
    for (auto& [pPlayer, relay] : messages)
        pPlayer->Send(relay, TiltedPhoques::kUnreliableNoNagle);
    for (auto id:reassign)
        m_world.GetDispatcher().trigger(CharacterRemoveEvent(id));
}

void CharacterService::OnActionEventsRequest(const PacketEvent<RequestActionEvents>& acMessage) const noexcept
{
    OwnerView<AnimationComponent> view(m_world, acMessage.GetSender());

    auto& message = acMessage.Packet;

    for (auto& [id, actions] : message.Actions)
    {
        const auto entity = static_cast<entt::entity>(id);

        auto itor = view.find(entity);
        if (itor == std::end(view))
        {
            spdlog::debug("{:x} requested actions of {:x} but does not exist", acMessage.pPlayer->GetConnectionId(), World::ToInteger(entity));
            continue;
        }

        NotifyActionEvents notify;
        auto& acceptedActions = notify.Actions[id];

        for (auto& action : actions)
        {
            auto [canceled, reason] = GameServer::Get()->GetWorld().GetScriptService().HandleCharacterMove(entity);
            if (!canceled)
                acceptedActions.push_back(action);
        }

        view.get<AnimationComponent>(*itor).ActionsReplayCache.AppendAll(actions);

        if (!acceptedActions.empty())
            GameServer::Get()->SendToPlayersInRange(notify, entity, acMessage.pPlayer);
    }
}

void CharacterService::OnFactionsChanges(const PacketEvent<RequestFactionsChanges>& acMessage) const noexcept
{
    OwnerView<CharacterComponent> view(m_world, acMessage.GetSender());

    auto& message = acMessage.Packet;

    for (auto& [id, factions] : message.Changes)
    {
        auto it = view.find(static_cast<entt::entity>(id));

        if (it == std::end(view) || !view.get<OwnerComponent>(*it).IsCurrentOwner(acMessage.pPlayer, factions.OwnershipEpoch))
            continue;

        auto& characterComponent = view.get<CharacterComponent>(*it);
        characterComponent.FactionsContent = factions.Content;
        characterComponent.SetDirtyFactions(true);
    }
}

void CharacterService::OnMountRequest(const PacketEvent<MountRequest>& acMessage) const noexcept
{
    const auto& message = acMessage.Packet;
    const entt::entity cRiderEntity = static_cast<entt::entity>(message.RiderId);
    const entt::entity cMountEntity = static_cast<entt::entity>(message.MountId);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent>();
    const auto riderIt = view.find(cRiderEntity);
    const auto mountIt = view.find(cMountEntity);

    if (riderIt == view.end() || mountIt == view.end() || cRiderEntity == cMountEntity)
    {
        spdlog::debug("Rejected mount request from player {:X} because rider {:X} or mount {:X} is invalid", acMessage.pPlayer->GetId(), message.RiderId, message.MountId);
        return;
    }

    if (!view.get<CharacterComponent>(*mountIt).IsMount())
    {
        spdlog::warn("Rejected mount request from player {:X} because actor {:X} is not a mount", acMessage.pPlayer->GetId(), message.MountId);
        return;
    }

    const auto& riderOwner = view.get<OwnerComponent>(*riderIt);
    const auto& mountOwner = view.get<OwnerComponent>(*mountIt);
    if (riderOwner.GetOwner() != acMessage.pPlayer || riderOwner.OwnershipEpoch != message.RiderOwnershipEpoch || mountOwner.OwnershipEpoch != message.MountOwnershipEpoch)
    {
        spdlog::debug(
            "Rejected stale mount request from player {:X} for rider {:X} at epoch {} and mount {:X} at epoch {}; current epochs are {} and {}",
            acMessage.pPlayer->GetId(), message.RiderId, message.RiderOwnershipEpoch, message.MountId, message.MountOwnershipEpoch,
            riderOwner.OwnershipEpoch, mountOwner.OwnershipEpoch);
        return;
    }

    const auto& mountCell = view.get<CellIdComponent>(*mountIt);
    if (!acMessage.pPlayer->GetCellComponent().IsInRange(mountCell, view.get<CharacterComponent>(*mountIt).IsDragon()))
    {
        spdlog::debug("Rejected mount request from player {:X} because mount {:X} is out of range", acMessage.pPlayer->GetId(), message.MountId);
        return;
    }

    if (!TransferOwnership(acMessage.pPlayer, *mountIt, OwnershipTransferReason::Mount))
        return;

    NotifyMount notify;
    notify.RiderId = message.RiderId;
    notify.MountId = message.MountId;

    if (!GameServer::Get()->SendToPlayersInRange(notify, cMountEntity, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void CharacterService::OnNewPackageRequest(const PacketEvent<NewPackageRequest>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    NotifyNewPackage notify;
    notify.ActorId = message.ActorId;
    notify.PackageId = message.PackageId;

    const entt::entity cEntity = static_cast<entt::entity>(message.ActorId);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void CharacterService::OnRequestRespawn(const PacketEvent<RequestRespawn>& acMessage) const noexcept
{
    auto view = m_world.view<OwnerComponent, CharacterComponent>();
    auto it = view.find(static_cast<entt::entity>(acMessage.Packet.ActorId));
    if (it == view.end())
    {
        spdlog::warn("No OwnerComponent found for actor id {:X}", acMessage.Packet.ActorId);
        return;
    }

    auto& ownerComponent = view.get<OwnerComponent>(*it);

    if (!ownerComponent.GetOwner()) return;
    const auto* cell=m_world.try_get<CellIdComponent>(*it);
    if (cell && !HomeScope::Compatible(acMessage.pPlayer->GetCellComponent().Cell,cell->Cell)) return;
    if (cell&&!acMessage.pPlayer->GetCellComponent().SamePresence(*cell)) return;
    // Replay cache needs to be cleared when a character respawns
    if (auto* pAnimationComponent = m_world.try_get<AnimationComponent>(*it))
        pAnimationComponent->ActionsReplayCache.Clear();

    if (ownerComponent.GetOwner() == acMessage.pPlayer)
    {
        if (!acMessage.Packet.AppearanceBuffer.empty())
        {
            auto& characterComponent = view.get<CharacterComponent>(*it);
            characterComponent.SaveBuffer = acMessage.Packet.AppearanceBuffer;
            characterComponent.ChangeFlags = acMessage.Packet.ChangeFlags;
        }

        NotifyRespawn notify;
        notify.ActorId = acMessage.Packet.ActorId;

        if (!GameServer::Get()->SendToPlayersInRange(notify, *it, acMessage.GetSender()))
            spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
    }
    else
    {
        CharacterSpawnRequest message;
        Serialize(m_world, *it, &message);

        acMessage.GetSender()->Send(message);
    }
}

void CharacterService::OnSyncExperienceRequest(const PacketEvent<SyncExperienceRequest>& acMessage) const noexcept
{
    if (!bEnableXpSync)
        return;

    NotifySyncExperience notify;
    notify.Experience = acMessage.Packet.Experience;

    const auto& partyComponent = acMessage.pPlayer->GetParty();
    GameServer::Get()->SendToParty(notify, partyComponent, acMessage.GetSender());
}

void CharacterService::OnDialogueRequest(const PacketEvent<DialogueRequest>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    NotifyDialogue notify{};
    notify.ServerId = message.ServerId;
    notify.SoundFilename = message.SoundFilename;
    notify.SceneId = message.SceneId;
    notify.ScenePhase = message.ScenePhase;

    const entt::entity cEntity = static_cast<entt::entity>(message.ServerId);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void CharacterService::OnSubtitleRequest(const PacketEvent<SubtitleRequest>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    NotifySubtitle notify{};
    notify.ServerId = message.ServerId;
    notify.Text = message.Text;
    notify.SceneId = message.SceneId;
    notify.ScenePhase = message.ScenePhase;

    const entt::entity cEntity = static_cast<entt::entity>(message.ServerId);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void CharacterService::CreateCharacter(const PacketEvent<AssignCharacterRequest>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    const auto gameId = message.ReferenceId;
    const auto baseId = message.FormId;

    const auto cEntity = m_world.create();
    const auto isTemporary = gameId.ModId == std::numeric_limits<uint32_t>::max();
    const auto isPlayer = (gameId.ModId == 0 && gameId.BaseId == 0x14);
    const auto isCustom = isPlayer || isTemporary;

    // For player characters and temporary forms
    if (!isCustom)
    {
        m_world.emplace<FormIdComponent>(cEntity, gameId.BaseId, gameId.ModId);
    }
    else if (baseId != GameId{} && !isTemporary)
    {
        m_world.destroy(cEntity);
        spdlog::warn("Unexpected NpcId, player {:x} might be forging packets", acMessage.pPlayer->GetConnectionId());
        return;
    }

    auto* const pServer = GameServer::Get();

    auto& owner = m_world.emplace<OwnerComponent>(cEntity, acMessage.pPlayer);

    auto& cellIdComponent = m_world.emplace<CellIdComponent>(cEntity, message.CellId);
    if (HomeScope::Private(message.CellId.ModId)&&acMessage.pPlayer->GetCellComponent().Cell==message.CellId)
        cellIdComponent.Estate=acMessage.pPlayer->GetCellComponent().Estate;
    if (message.WorldSpaceId != GameId{})
    {
        cellIdComponent.WorldSpaceId = message.WorldSpaceId;
        cellIdComponent.CenterCoords = GridCellCoords::CalculateGridCellCoords(message.Position);
    }

    auto& characterComponent = m_world.emplace<CharacterComponent>(cEntity);
    characterComponent.ChangeFlags = message.ChangeFlags;
    characterComponent.SaveBuffer = std::move(message.AppearanceBuffer);
    characterComponent.BaseId = FormIdComponent(message.FormId);
    // Client-authoritative like BaseId; worst case a forged id changes which NPC identity renders.
    if (message.LeveledNpcPickId != GameId{})
        characterComponent.LeveledNpcPickId = FormIdComponent(message.LeveledNpcPickId);

    if (characterComponent.LeveledNpcPickId)
        spdlog::debug("Stored leveled NPC pick {:x}:{:x} for FormId {:x}:{:x}", message.LeveledNpcPickId.ModId, message.LeveledNpcPickId.BaseId, gameId.ModId, gameId.BaseId);
    characterComponent.FaceTints = message.FaceTints;
    characterComponent.FactionsContent = message.FactionsContent;
    characterComponent.SetDead(message.CurrentActorData.IsDead);
    characterComponent.SetPlayer(isPlayer);
    characterComponent.SetWeaponDrawn(message.CurrentActorData.IsWeaponDrawn);
    characterComponent.SetDragon(message.IsDragon);
    characterComponent.SetMount(message.IsMount);
    characterComponent.SetPlayerSummon(message.IsPlayerSummon);
    if (!isCustom)
        RememberLeveledSimulator(owner, characterComponent);

    auto& inventoryComponent = m_world.emplace<InventoryComponent>(cEntity);
    inventoryComponent.Content = message.CurrentActorData.InitialInventory;

    auto& actorValuesComponent = m_world.emplace<ActorValuesComponent>(cEntity);
    actorValuesComponent.CurrentActorValues = message.CurrentActorData.InitialActorValues;

    spdlog::debug("FormId: {:x}:{:x} - NpcId: {:x}:{:x} assigned to {:x}", gameId.ModId, gameId.BaseId, baseId.ModId, baseId.BaseId, acMessage.pPlayer->GetConnectionId());

    auto& movementComponent = m_world.emplace<MovementComponent>(cEntity);
    movementComponent.Tick = pServer->GetTick();
    movementComponent.Position = message.Position;
    movementComponent.Rotation = {message.Rotation.x, 0.f, message.Rotation.y};

    m_world.emplace<AnimationComponent>(cEntity);

    // If this is a player character store a ref and trigger an event
    if (isPlayer)
    {
        const auto pPlayer = acMessage.pPlayer;

        pPlayer->SetCharacter(cEntity);
        pPlayer->GetQuestLogComponent().QuestContent = message.QuestContent;
        characterComponent.PlayerId = pPlayer->GetId();

        auto& dispatcher = m_world.GetDispatcher();
        dispatcher.trigger(PlayerEnterWorldEvent(pPlayer));
    }

    AssignCharacterResponse response{};
    response.Cookie = message.Cookie;
    response.Owner = true;
    PopulateAssignmentResponse(cEntity, response);

    pServer->Send(acMessage.pPlayer->GetConnectionId(), response);

    auto& dispatcher = m_world.GetDispatcher();
    dispatcher.trigger(CharacterSpawnedEvent(cEntity));
}

void CharacterService::PopulateAssignmentResponse(const entt::entity aEntity, AssignCharacterResponse& aResponse) const noexcept
{
    aResponse.ServerId = World::ToInteger(aEntity);

    if (const auto* pOwnerComponent = m_world.try_get<OwnerComponent>(aEntity))
        aResponse.OwnershipEpoch = pOwnerComponent->OwnershipEpoch;

    if (const auto* pActorValuesComponent = m_world.try_get<ActorValuesComponent>(aEntity))
        aResponse.AllActorValues = pActorValuesComponent->CurrentActorValues;

    if (const auto* pInventoryComponent = m_world.try_get<InventoryComponent>(aEntity))
        aResponse.CurrentInventory = pInventoryComponent->Content;

    if (const auto* pCharacterComponent = m_world.try_get<CharacterComponent>(aEntity))
    {
        aResponse.PlayerId = pCharacterComponent->PlayerId;
        aResponse.IsDead = pCharacterComponent->IsDead();
        aResponse.IsWeaponDrawn = pCharacterComponent->IsWeaponDrawn();
        aResponse.LeveledNpcPickId = pCharacterComponent->LeveledNpcPickId.Id;
        aResponse.FactionsContent = pCharacterComponent->FactionsContent;

        if (pCharacterComponent->LeveledNpcPickId)
        {
            spdlog::debug(
                "Including leveled NPC pick in assignment response for actor {:X}, pick: {:x}:{:x}, owner: {}, epoch: {}",
                aResponse.ServerId,
                aResponse.LeveledNpcPickId.ModId,
                aResponse.LeveledNpcPickId.BaseId,
                aResponse.Owner,
                aResponse.OwnershipEpoch);
        }
    }

    if (const auto* pMovementComponent = m_world.try_get<MovementComponent>(aEntity))
        aResponse.Position = pMovementComponent->Position;

    if (const auto* pCellIdComponent = m_world.try_get<CellIdComponent>(aEntity))
    {
        aResponse.CellId = pCellIdComponent->Cell;
        aResponse.WorldSpaceId = pCellIdComponent->WorldSpaceId;
    }

    if (auto* pAnimationComponent = m_world.try_get<AnimationComponent>(aEntity))
        aResponse.ActionsToReplay = pAnimationComponent->ActionsReplayCache.FormRefinedReplayChain();
}

const char* CharacterService::GetOwnershipTransferReasonName(const OwnershipTransferReason aReason) noexcept
{
    switch (aReason)
    {
    case OwnershipTransferReason::PartyInteraction:
        return "party interaction";
    case OwnershipTransferReason::LeaderAssignment:
        return "party leader assignment";
    case OwnershipTransferReason::LeaderClaim:
        return "party leader claim";
    case OwnershipTransferReason::Mount:
        return "mounting";
    case OwnershipTransferReason::Relinquish:
        return "owner relinquished control";
    case OwnershipTransferReason::OwnerUnavailable:
        return "owner became unavailable";
    case OwnershipTransferReason::ResumeSimulation:
        return "resuming simulation";
    }

    return "unknown reason";
}

static bool MatchesDialogueTarget(const DialogueAnchor& anchor, uint32_t serverId, const FormIdComponent* form) noexcept
{
    if (anchor.TargetEntity != UINT32_MAX && anchor.TargetEntity != serverId) return false;
    if (anchor.TargetForm && (!form || anchor.TargetForm != form->Id)) return false;
    return anchor.TargetEntity != UINT32_MAX || bool(anchor.TargetForm);
}

static bool CanDriveDialogue(World& world, entt::entity entity, Player& speaker,
    const DialogueAnchor& anchor, const CellIdComponent& cell) noexcept
{
    if (anchor.Cell != cell.Cell || anchor.WorldSpace != cell.WorldSpaceId ||
        !speaker.GetCharacter() || !cell.SamePresence(speaker.GetCellComponent())) return false;
    const auto* actor = world.try_get<MovementComponent>(entity);
    const auto* player = world.try_get<MovementComponent>(*speaker.GetCharacter());
    return actor && player && glm::distance(actor->Position,player->Position)<=420.f &&
        glm::distance(actor->Position,static_cast<const glm::vec3&>(anchor.Position))<=420.f;
}

bool CharacterService::CanClaimOwnership(Player* apPlayer, const entt::entity aEntity, const uint32_t aExpectedOwnershipEpoch, const OwnershipTransferReason aReason) const noexcept
{
    const uint32_t serverId = World::ToInteger(aEntity);
    const char* pReasonName = GetOwnershipTransferReasonName(aReason);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent>();
    const auto it = view.find(aEntity);
    if (it == view.end())
    {
        spdlog::debug("Rejected {} from player {:X} because actor {:X} is unavailable", pReasonName, apPlayer->GetId(), serverId);
        return false;
    }

    const auto& ownerComponent = view.get<OwnerComponent>(*it);
    const auto& characterComponent = view.get<CharacterComponent>(*it);
    const auto& cellIdComponent = view.get<CellIdComponent>(*it);
    Player* const pCurrentOwner = ownerComponent.GetOwner();
    const uint32_t currentOwnerId = pCurrentOwner ? pCurrentOwner->GetId() : 0;

    const auto reject = [&](const char* apReason)
    {
        spdlog::debug(
            "Rejected {} from player {:X} for actor {:X}: {} (requested epoch {}, current owner {:X}, current epoch {})",
            pReasonName, apPlayer->GetId(), serverId, apReason, aExpectedOwnershipEpoch, currentOwnerId, ownerComponent.OwnershipEpoch);
        return false;
    };

    if (aExpectedOwnershipEpoch == 0 || ownerComponent.OwnershipEpoch != aExpectedOwnershipEpoch)
        return reject("the ownership epoch is stale");

    if (!pCurrentOwner || pCurrentOwner == apPlayer)
        return reject("the player already owns the actor");

    if (characterComponent.IsMount() || characterComponent.IsPlayer())
        return reject("the actor cannot be claimed");

    if (!apPlayer->GetCellComponent().IsInRange(cellIdComponent, characterComponent.IsDragon()))
        return reject("the actor is out of range");

    auto& partyService = m_world.GetPartyService();
    const auto* form = m_world.try_get<FormIdComponent>(*it);
    const auto key = form ? form->Id.LogFormat() : 0;
    if (!CampaignAccess::RestoreFollowers(m_world)) return false;
    const auto& followers = partyService.Followers();
    const auto follower = form ? followers.find(key) : followers.end();
    if (follower != followers.end() &&
        (follower->second.Confirmed || follower->second.Expires > std::chrono::steady_clock::now()))
        return !follower->second.Detached && follower->second.Owner == apPlayer->GetId();

    if (!partyService.IsPlayerInParty(apPlayer))
        return reject("the player is not in a party");
    PartyService::Party* const pParty = partyService.GetPlayerParty(apPlayer);
    if (!pParty || std::find(pParty->Members.begin(), pParty->Members.end(), pCurrentOwner) == pParty->Members.end())
        return reject("the current owner is not in the party");

    std::optional<uint32_t> preferredOwner;
    if (form)
        for (const auto& [challenger, fight] : pParty->Brawls)
            if (fight.Anchor.TargetForm.LogFormat() == key && fight.Expires > std::chrono::steady_clock::now())
                preferredOwner = challenger;
    if (preferredOwner)
        return *preferredOwner == apPlayer->GetId();

    const auto dialogueOwner=[&](Player* speaker) {
        if (characterComponent.IsDead()) return false;
        const auto talk=pParty->Talks.find(speaker->GetId());
        if (talk==pParty->Talks.end() || talk->second.Closed ||
            talk->second.Expires<=std::chrono::steady_clock::now()) return false;
        const auto& anchor=talk->second.Anchor;
        return MatchesDialogueTarget(anchor,serverId,form) &&
            CanDriveDialogue(m_world,aEntity,*speaker,anchor,cellIdComponent);
    };
    if (dialogueOwner(pCurrentOwner)) return false;
    if (dialogueOwner(apPlayer)) return true;
    if (ownerComponent.RetainAfterDialogue && !characterComponent.IsDead() &&
        pCurrentOwner->GetCellComponent().IsInRange(cellIdComponent, characterComponent.IsDragon()))
        return reject("the last speaker can still simulate the actor");
    return (form || ownerComponent.RetainAfterDialogue) &&
        aReason != OwnershipTransferReason::PartyInteraction && partyService.IsPlayerLeader(apPlayer);
}

void CharacterService::AssignInteractionOwner(Player* player, const GameId& npc) const noexcept
{
    if (!player || !npc)
        return;
    auto view = m_world.view<FormIdComponent, OwnerComponent, CellIdComponent>();
    for (auto entity : view)
    {
        if (!HomeScope::ReferenceMatches(view.get<FormIdComponent>(entity).Id,
            view.get<CellIdComponent>(entity).Cell,npc,player->GetCellComponent().Cell))
            continue;
        const auto& owner = view.get<OwnerComponent>(entity);
        // A deliberately relinquished, unloaded actor must not bounce between clients.
        if (owner.GetOwner() != player &&
            std::find(owner.InvalidOwners.begin(), owner.InvalidOwners.end(), player) == owner.InvalidOwners.end() &&
            CanClaimOwnership(player, entity, owner.OwnershipEpoch, OwnershipTransferReason::PartyInteraction))
            TransferOwnership(player, entity, OwnershipTransferReason::PartyInteraction);
        break;
    }
}

void CharacterService::AssignDialogueOwner(Player* speaker, const DialogueAnchor& anchor) const noexcept
{
    if (!speaker || !speaker->GetCharacter()) return;
    auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent>();
    const auto assign = [&](entt::entity entity)
    {
        auto& owner = view.get<OwnerComponent>(entity);
        const auto& character = view.get<CharacterComponent>(entity);
        if (character.IsPlayer() || character.IsMount() || character.IsDead() ||
            !MatchesDialogueTarget(anchor,World::ToInteger(entity),m_world.try_get<FormIdComponent>(entity)) ||
            !CanDriveDialogue(m_world,entity,*speaker,anchor,view.get<CellIdComponent>(entity))) return;
        if (owner.GetOwner()==speaker ||
            (std::find(owner.InvalidOwners.begin(),owner.InvalidOwners.end(),speaker)==owner.InvalidOwners.end() &&
                CanClaimOwnership(speaker,entity,owner.OwnershipEpoch,OwnershipTransferReason::PartyInteraction) &&
                TransferOwnership(speaker,entity,OwnershipTransferReason::PartyInteraction)))
            owner.RetainAfterDialogue = true;
    };
    if (anchor.TargetEntity != UINT32_MAX)
    {
        const auto target = static_cast<entt::entity>(anchor.TargetEntity);
        if (view.contains(target)) assign(target);
        return;
    }
    if (!anchor.TargetForm) return;
    for (auto entity : m_world.view<FormIdComponent, OwnerComponent, CharacterComponent, CellIdComponent>())
        if (MatchesDialogueTarget(anchor,World::ToInteger(entity),m_world.try_get<FormIdComponent>(entity)) &&
            CanDriveDialogue(m_world,entity,*speaker,anchor,view.get<CellIdComponent>(entity)))
        {
            assign(entity);
            break;
        }
}

bool CharacterService::TransferOwnership(Player* apPlayer, const entt::entity aEntity, const OwnershipTransferReason aReason, const bool aResetInvalidOwners) const noexcept
{
    const char* pReasonName = GetOwnershipTransferReasonName(aReason);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent>();
    const auto it = view.find(aEntity);
    if (!apPlayer || it == view.end())
    {
        spdlog::warn("Cannot transfer ownership of actor {:X} for {} because the target is invalid", World::ToInteger(aEntity), pReasonName);
        return false;
    }

    const auto& location = view.get<CellIdComponent>(*it);
    const auto& cell = location.Cell;
    const auto& character = view.get<CharacterComponent>(*it);
    if (!apPlayer->GetCellComponent().SamePresence(location)) return false;
    if (!character.IsPlayer() && HomeRegistry::Scoped(cell.ModId))
    {
        // A guest's ephemeral actor is not an authoritative incarnation.
        auto& link=CampaignAccess::Authority();
        if (link.State()!=CampaignReplication::Link::Mode::Ready ||
            !HomeRegistry::OwnsCell(link.Journal,CampaignAccess::Character(*apPlayer),cell.ModId,cell.BaseId)) return false;
    }
    auto& ownerComponent = view.get<OwnerComponent>(*it);
    Player* const pOldOwner = ownerComponent.GetOwner();
    if (pOldOwner == apPlayer)
        return true;

    const uint32_t oldOwnerId = pOldOwner ? pOldOwner->GetId() : 0;
    const bool previousSimulatorLeft = aReason == OwnershipTransferReason::Relinquish ||
        aReason == OwnershipTransferReason::OwnerUnavailable;
    if (previousSimulatorLeft && !character.IsPlayer())
    {
        // The next simulator can still be entering the cell. Send the actor
        // description before giving it the new epoch on the reliable stream.
        CharacterSpawnRequest snapshot{};
        Serialize(m_world, aEntity, &snapshot);
        apPlayer->Send(snapshot);
    }

    const uint32_t oldEpoch = ownerComponent.OwnershipEpoch;
    uint32_t newEpoch = oldEpoch + 1;
    if (newEpoch == 0)
        newEpoch = 1;

    NotifyOwnershipTransfer notify{};
    notify.ServerId = World::ToInteger(aEntity);
    notify.OwnerPlayerId = apPlayer->GetId();
    notify.OwnershipEpoch = newEpoch;
    notify.CurrentActorData = BuildActorData(aEntity);
    notify.LeveledNpcPickId = character.LeveledNpcPickId.Id;
    notify.FactionsContent = character.FactionsContent;
    if ((previousSimulatorLeft || aReason == OwnershipTransferReason::ResumeSimulation) &&
        !character.IsPlayer() && !character.IsPlayerSummon() && (cell || location.WorldSpaceId))
    {
        if (const auto* movement = m_world.try_get<MovementComponent>(aEntity))
        {
            auto& finalPosition = notify.FinalPosition.emplace();
            finalPosition.CellId = cell;
            finalPosition.WorldSpaceId = location.WorldSpaceId;
            finalPosition.Position = movement->Position;
        }
    }

    ownerComponent.SetOwner(apPlayer);
    ownerComponent.OwnershipEpoch = newEpoch;
    if (aResetInvalidOwners)
        ownerComponent.InvalidOwners.clear();

    if (!GameServer::Get()->SendToPlayersInRange(notify, aEntity, pOldOwner))
        spdlog::error("Failed to broadcast ownership transfer for actor {:X}", notify.ServerId);

    // The former owner may already be out of range, so notify it directly as well.
    if (pOldOwner)
        pOldOwner->Send(notify);

    if (!character.IsPlayer())
        NpcTrace::Record(notify.ServerId, newEpoch, notify.OwnerPlayerId, "grant-issued", pReasonName);

    spdlog::debug(
        "Transferred ownership of actor {:X} from player {:X} to player {:X} for {} (epoch {} to {})",
        notify.ServerId, oldOwnerId, notify.OwnerPlayerId, pReasonName, oldEpoch, newEpoch);

    return true;
}

void CharacterService::RememberLeveledSimulator(OwnerComponent& aOwner, const CharacterComponent& aCharacter) const noexcept
{
    const auto* simulator = aOwner.GetOwner();
    if (!simulator || !aCharacter.LeveledNpcPickId || aOwner.LastSimulationEpoch == aOwner.OwnershipEpoch) return;
    auto& link = CampaignAccess::Authority();
    if (link.State() != CampaignReplication::Link::Mode::Ready) return;
    const auto character = CampaignAccess::Character(*simulator);
    if (!character) return;
    aOwner.SimulationCampaign = link.Campaign;
    aOwner.LastSimulator = character;
    aOwner.LastSimulationEpoch = aOwner.OwnershipEpoch;
}

bool CharacterService::SuspendLeveledActor(entt::entity aEntity, OwnerComponent& aOwner,
    const CharacterComponent& aCharacter, const CellIdComponent& aLocation) const noexcept
{
    const auto* form = m_world.try_get<FormIdComponent>(aEntity);
    if (!form || !aCharacter.LeveledNpcPickId || aCharacter.IsPlayer() || aCharacter.IsPlayerSummon() ||
        aCharacter.IsMount() || aCharacter.IsDragon() || !aLocation.Cell || aLocation.HasExteriorEstate() ||
        HomeScope::Private(aLocation.Cell.ModId) || !aOwner.LastSimulator) return false;
    auto& link = CampaignAccess::Authority();
    if (link.State() != CampaignReplication::Link::Mode::Ready || link.Campaign != aOwner.SimulationCampaign) return false;
    const auto& followers = m_world.GetPartyService().Followers();
    if (followers.find(form->Id.LogFormat()) != followers.end()) return false;

    aOwner.SetOwner(nullptr);
    aOwner.InvalidOwners.clear();
    NotifyRemoveCharacter retire{};
    retire.ServerId = World::ToInteger(aEntity);
    GameServer::Get()->SendToPlayers(retire);
    spdlog::info("STM npc trace: suspended actor {:X}, reference {:X}, epoch {}", retire.ServerId,
        form->Id.LogFormat(), aOwner.OwnershipEpoch);
    return true;
}

bool CharacterService::ResumeLeveledActor(entt::entity aEntity, Player& aPlayer, const AssignCharacterRequest& aRequest) const noexcept
{
    const auto& owner = m_world.get<OwnerComponent>(aEntity);
    const auto& character = m_world.get<CharacterComponent>(aEntity);
    const auto& location = m_world.get<CellIdComponent>(aEntity);
    const auto serverId = World::ToInteger(aEntity);
    auto& link = CampaignAccess::Authority();
    const auto participant = CampaignAccess::Character(aPlayer);
    AssignCharacterResponse response{};
    response.Cookie = aRequest.Cookie;
    if (link.State() != CampaignReplication::Link::Mode::Ready || !participant ||
        !location.IsInRange(aPlayer.GetCellComponent(), character.IsDragon()))
    {
        aPlayer.Send(response); // release the assignment cookie without binding an actor
        return true;
    }

    const bool nativeReset = participant == owner.LastSimulator && aRequest.ResetServerId == serverId &&
        aRequest.ResetOwnershipEpoch != 0 && aRequest.ResetOwnershipEpoch == owner.LastSimulationEpoch &&
        aRequest.LeveledNpcPickId != GameId{} && !aRequest.CurrentActorData.IsDead;
    if (owner.SimulationCampaign != link.Campaign || nativeReset)
    {
        if (nativeReset)
            spdlog::info("STM npc trace: retiring suspended actor {:X} after a native reset from player {}",
                serverId, aPlayer.GetId());
        m_world.GetDispatcher().trigger(CharacterRemoveEvent(serverId));
        return false;
    }

    // Install our saved state as a replica first. The ownership grant then
    // adopts the same actor with a fresh epoch, even if the native reload rolled a different pick.
    PopulateAssignmentResponse(aEntity, response);
    aPlayer.Send(response);
    CharacterSpawnRequest snapshot{};
    Serialize(m_world, aEntity, &snapshot);
    GameServer::Get()->SendToPlayersInRange(snapshot, aEntity, &aPlayer);
    TransferOwnership(&aPlayer, aEntity, OwnershipTransferReason::ResumeSimulation);
    spdlog::info("STM npc trace: resuming actor {:X} for player {}", serverId, aPlayer.GetId());
    return true;
}

void CharacterService::TransferToNextOwner(const entt::entity aEntity, const OwnershipTransferReason aReason) const noexcept
{
    const char* pReasonName = GetOwnershipTransferReasonName(aReason);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent>();
    const auto it = view.find(aEntity);
    if (it == view.end())
    {
        spdlog::warn("Cannot select a new owner for actor {:X} after {} because the actor is missing", World::ToInteger(aEntity), pReasonName);
        return;
    }

    auto& ownerComponent = view.get<OwnerComponent>(*it);
    const auto& characterComponent = view.get<CharacterComponent>(*it);
    const auto& cellIdComponent = view.get<CellIdComponent>(*it);

    // Reuse the confirmed follower assignment when selecting a simulator
    // after a relinquish/disconnect. The normal handoff remains the fallback
    // when the hirer is offline, out of range or has declined this grant.
    const auto eligible = [&](Player* player)
    {
        return player && player != ownerComponent.GetOwner() &&
            std::find(ownerComponent.InvalidOwners.begin(), ownerComponent.InvalidOwners.end(), player) == ownerComponent.InvalidOwners.end() &&
            player->GetCellComponent().IsInRange(cellIdComponent, characterComponent.IsDragon());
    };
    Player* preferred = nullptr;
    if (!characterComponent.IsPlayer() && !characterComponent.IsMount())
        if (const auto* form=m_world.try_get<FormIdComponent>(*it))
        {
            const auto& followers=m_world.GetPartyService().Followers();
            const auto follower=followers.find(form->Id.LogFormat());
            if (follower!=followers.end() && follower->second.Confirmed && !follower->second.Detached)
                preferred=m_world.GetPlayerManager().GetById(follower->second.Owner);
        }
    if (eligible(preferred) && TransferOwnership(preferred,aEntity,aReason,false))
        return;

    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer==preferred || !eligible(pPlayer))
            continue;

        // Retain every owner that declined this handoff chain so the actor cannot bounce between unloaded clients.
        if (TransferOwnership(pPlayer, aEntity, aReason, false))
            return;
    }

    if (SuspendLeveledActor(aEntity, ownerComponent, characterComponent, cellIdComponent)) return;

    spdlog::debug("Removing actor {:X} after {} because no eligible owner remains", World::ToInteger(aEntity), pReasonName);
    m_world.GetDispatcher().trigger(CharacterRemoveEvent(World::ToInteger(aEntity)));
}

ActorData CharacterService::BuildActorData(const entt::entity acEntity) const noexcept
{
    ActorData actorData{};

    const auto* pActorValuesComponent = m_world.try_get<ActorValuesComponent>(acEntity);
    if (pActorValuesComponent)
    {
        actorData.InitialActorValues = pActorValuesComponent->CurrentActorValues;
    }

    const auto* pInventoryComponent = m_world.try_get<InventoryComponent>(acEntity);
    if (pInventoryComponent)
    {
        actorData.InitialInventory = pInventoryComponent->Content;
    }

    actorData.IsDead = false;
    const auto* pCharacterComponent = m_world.try_get<CharacterComponent>(acEntity);
    if (pCharacterComponent)
    {
        actorData.IsDead = pCharacterComponent->IsDead();
        actorData.IsWeaponDrawn = pCharacterComponent->IsWeaponDrawn();
    }

    return actorData;
}

void CharacterService::ProcessFactionsChanges() const noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenSnapshots = 2000ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenSnapshots)
        return;

    lastSendTimePoint = now;

    const auto characterView = m_world.view<CellIdComponent, CharacterComponent, OwnerComponent>();

    TiltedPhoques::Map<Player*, NotifyFactionsChanges> messages;

    for (auto entity : characterView)
    {
        auto& characterComponent = characterView.get<CharacterComponent>(entity);
        auto& cellIdComponent = characterView.get<CellIdComponent>(entity);
        auto& ownerComponent = characterView.get<OwnerComponent>(entity);

        // If we have nothing new to send skip this
        if (!ownerComponent.GetOwner() || !characterComponent.IsDirtyFactions())
            continue;

        for (auto pPlayer : m_world.GetPlayerManager())
        {
            if (pPlayer == ownerComponent.GetOwner())
                continue;

            if (!cellIdComponent.IsInRange(pPlayer->GetCellComponent(), characterComponent.IsDragon()))
                continue;

            auto& message = messages[pPlayer];
            if (message.Changes.size() == 1023)
            {
                pPlayer->Send(message);
                message.Changes.clear();
            }
            auto& change = message.Changes[World::ToInteger(entity)];

            change = {ownerComponent.OwnershipEpoch, characterComponent.FactionsContent};
        }

        characterComponent.SetDirtyFactions(false);
    }

    for (auto [pPlayer, message] : messages)
    {
        if (!message.Changes.empty())
            pPlayer->Send(message);
    }
}
