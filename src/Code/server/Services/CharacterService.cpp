#include <Messages/NotifyInventorySnapshot.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <Structs/ObjectData.h>
#include <SharedContainerDelta.h>
#include <GuardReaction.h>
#include <Services/CharacterService.h>
#include <Components.h>
#include <GameServer.h>
#include <World.h>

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
#include <Messages/RequestFollowerState.h>
#include <Messages/NotifyFollowerState.h>
#include <Messages/SubtitleRequest.h>
#include <Messages/NotifySubtitle.h>
#include <Messages/NotifyActorTeleport.h>

#include <Setting.h>
#include "../../common/LeveledGeneration.h"
#include <optional>
namespace
{
Console::Setting bEnableXpSync{"Gameplay:bEnableXpSync", "Syncs combat XP within the party", false};
}

namespace
{
// Keep the relay consistent with the server's actual ownership arbitration.
// A historical point may feed interpolation, but cannot renew a priority.
void NormalizeNativePriorities(OwnerComponent& owner,const Movement& movement,
    bool historical,bool livingNpc,bool placed,bool confirmedFollower) noexcept
{
    if (!historical)
    {
        owner.NativeBrawl=livingNpc&&movement.NativeBrawl;
        owner.NativeFollower=livingNpc&&confirmedFollower&&movement.NativeFollower;
        owner.NativeGuard=livingNpc&&placed&&movement.NativeGuard&&!owner.NativeBrawl&&!owner.NativeFollower;
    }
}

void CopyNativePriorities(const OwnerComponent& owner,Movement& outgoing) noexcept
{
    outgoing.NativeBrawl=owner.NativeBrawl;
    outgoing.NativeFollower=owner.NativeFollower;
    outgoing.NativeGuard=owner.NativeGuard;
}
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
    m_followerConnection=aDispatcher.sink<PacketEvent<RequestFollowerState>>().connect<&CharacterService::OnFollowerState>(this);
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
        apSpawnRequest->LeveledGeneration=characterComponent.LeveledGeneration;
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
    RetryCharacterMessages();
    ProcessFactionsChanges();
    UpdateFollowerRights();
    // ESS is authoritative when a new session starts after all players left.
    if (!m_world.GetPlayerManager().Count()) m_retiredPlacedActors.clear();
    const auto now=std::chrono::steady_clock::now();
    const auto expired=[&](const auto& entry){
        const auto* player=m_world.GetPlayerManager().GetById(entry.first);
        return now>=entry.second.Expires || !player || !player->GetParty().JoinedPartyId ||
            *player->GetParty().JoinedPartyId!=entry.second.Party;
    };
    std::erase_if(m_dialogueChoices,expired);
}

void CharacterService::OnCharacterExteriorCellChange(const CharacterExteriorCellChangeEvent& acEvent) const noexcept
{
    CharacterSpawnRequest spawnMessage;
    Serialize(m_world, acEvent.Entity, &spawnMessage);

    NotifyRemoveCharacter removeMessage;
    removeMessage.ServerId = World::ToInteger(acEvent.Entity);
    removeMessage.OutOfRange = true;

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (acEvent.Owner == pPlayer)
            continue;

        if (pPlayer->GetCellComponent().WorldSpaceId != acEvent.WorldSpaceId || pPlayer->GetCellComponent().WorldSpaceId == acEvent.WorldSpaceId && !GridCellCoords::IsCellInGridCell(acEvent.CurrentCoords, pPlayer->GetCellComponent().CenterCoords, false))
        {
            pPlayer->Send(removeMessage);
        }
        else if (pPlayer->GetCellComponent().WorldSpaceId == acEvent.WorldSpaceId && GridCellCoords::IsCellInGridCell(acEvent.CurrentCoords, pPlayer->GetCellComponent().CenterCoords, false))
        {
            // The reliable cell event may precede the first current movement.
            // Do not publish coordinates from the previous worldspace.
            if (spawnMessage.WorldSpaceId==acEvent.WorldSpaceId &&
                GridCellCoords::CalculateGridCellCoords(spawnMessage.Position)==acEvent.CurrentCoords)
                pPlayer->Send(spawnMessage);
        }
    }
}

void CharacterService::OnCharacterInteriorCellChange(const CharacterInteriorCellChangeEvent& acEvent) const noexcept
{
    CharacterSpawnRequest spawnMessage;
    Serialize(m_world, acEvent.Entity, &spawnMessage);

    NotifyRemoveCharacter removeMessage;
    removeMessage.ServerId = World::ToInteger(acEvent.Entity);
    removeMessage.OutOfRange = true;

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (acEvent.Owner == pPlayer)
            continue;

        if (acEvent.NewCell == pPlayer->GetCellComponent().Cell)
        {
            if (!spawnMessage.WorldSpaceId && spawnMessage.CellId==acEvent.NewCell) pPlayer->Send(spawnMessage);
        }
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
    // Temporary template bases are session-local and cannot identify
    // a selected native encounter on another client.
    if(message.LeveledNpcPickId.ModId==0xffffffffu)message.LeveledNpcPickId={};

    // Check if id is the player
    if (!isCustom)
    {
        // Look for the character
        auto view = m_world.view<FormIdComponent, ActorValuesComponent, CharacterComponent, MovementComponent, CellIdComponent, OwnerComponent, InventoryComponent>();

        const auto itor = std::find_if(
            std::begin(view), std::end(view),
            [view, refId](auto entity)
            {
                const auto& formIdComponent = view.get<FormIdComponent>(entity);

                return formIdComponent.Id == refId;
            });

        if (itor != std::end(view))
        {
            spdlog::debug("FormId: {:x}:{:x} is already managed", refId.ModId, refId.BaseId);

            auto& ownerComponent = view.get<OwnerComponent>(*itor);
            auto& characterComponent = view.get<CharacterComponent>(*itor);
            const bool isOwner = ownerComponent.GetOwner() == acMessage.pPlayer;
            const bool transferToLeader = !isOwner && CanClaimOwnership(acMessage.pPlayer, *itor, ownerComponent.OwnershipEpoch, OwnershipTransferReason::LeaderAssignment);

            // A live instance is never invalidated by a different client's
            // local reset. Only its present simulator can report that reset.
            if (isOwner && !characterComponent.IsPlayerSummon() &&
                CanAcceptLeveledReset(characterComponent.LeveledGeneration,message.ResetLeveledGeneration,
                    !characterComponent.LeveledNpcPickId || static_cast<bool>(message.LeveledNpcPickId),message.CurrentActorData.IsDead))
            {
                const auto next=NextLeveledGeneration(characterComponent.LeveledGeneration);
                m_world.GetDispatcher().trigger(CharacterRemoveEvent(World::ToInteger(*itor)));
                m_retiredPlacedActors[refId.LogFormat()]={message.LeveledNpcPickId,next};
                CreateCharacter(acMessage);
                return;
            }
            if (!characterComponent.LeveledNpcPickId && message.LeveledNpcPickId != GameId{})
            {
                characterComponent.LeveledNpcPickId = FormIdComponent(message.LeveledNpcPickId);
                if (!characterComponent.IsPlayerSummon() && !characterComponent.LeveledGeneration) characterComponent.LeveledGeneration=1;
                spdlog::debug(
                    "Stored previously unknown leveled NPC pick {:x}:{:x} for FormId {:x}:{:x}",
                    message.LeveledNpcPickId.ModId,
                    message.LeveledNpcPickId.BaseId,
                    refId.ModId,
                    refId.BaseId);
            }

            auto& inventory=view.get<InventoryComponent>(*itor);
            const auto& location=view.get<CellIdComponent>(*itor);
            const bool savedCandidate=characterComponent.IsDead() && message.CurrentActorData.IsDead &&
                !characterComponent.IsPlayerSummon() && !message.IsPlayerSummon &&
                characterComponent.LeveledNpcPickId.Id==message.LeveledNpcPickId &&
                location.Cell==message.CellId && !message.ResetLeveledGeneration &&
                message.HasNativeInventory && message.HasSavedCorpseInventory;
            bool changed=false;
            bool unresolved=savedCandidate&&!KnownCorpseStock(message.CurrentActorData.InitialInventory);
            if (savedCandidate && !unresolved && inventory.CorpseInventoryBasis!=ObjectData::LiveInventory &&
                characterComponent.LeveledGeneration==1)
            {
                if (!KnownCorpseStock(inventory.Content,inventory.NativeInventoryKnown) ||
                    inventory.CorpseInventoryBasis==ObjectData::GeneratedInventory)
                {
                    inventory.Content=message.CurrentActorData.InitialInventory;
                    inventory.NativeInventoryKnown=true;
                    inventory.CorpseInventoryBasis=ObjectData::SavedInventory;
                    changed=true;
                }
                else
                {
                    const auto before=inventory.Content;
                    if (!MergeSavedCorpseInventory(inventory.Content,message.CurrentActorData.InitialInventory))
                        unresolved=true;
                    else changed=before!=inventory.Content;
                }
            }
            AssignCharacterResponse response{};
            response.Cookie = message.Cookie;
            response.Owner = isOwner;
            PopulateAssignmentResponse(*itor, response);
            if (savedCandidate)
            {
                response.RestoredCorpseInventory=true;
                if (unresolved || !inventory.NativeInventoryKnown)
                    response.CurrentInventory=message.CurrentActorData.InitialInventory;
            }
            const bool queued=SendAssignment(*acMessage.pPlayer,response,unresolved||!inventory.NativeInventoryKnown);
            if(!unresolved)PublishCorpseInventory(*itor,nullptr,acMessage.pPlayer);
            if (changed)
            {
                PublishCorpseInventory(*itor,acMessage.pPlayer);
            }

            // The assignment response establishes a remote component before the grant arrives.
            if (queued && transferToLeader && !unresolved)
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

    if (message.Reason == OwnershipReleaseReason::Relinquish && (message.WorldSpaceId || message.CellId))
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
        ownerComponent.InvalidOwners.clear();

    ownerComponent.InvalidOwners.push_back(acMessage.pPlayer);

    TransferToNextOwner(cEntity, OwnershipTransferReason::Relinquish);
}

void CharacterService::OnOwnershipTransferEvent(const OwnershipTransferEvent& acEvent) const noexcept
{
    // A disconnect starts a fresh search; previously unavailable clients may be ready now.
    const auto view = m_world.view<OwnerComponent>();
    if (const auto it = view.find(acEvent.Entity); it != view.end())
        view.get<OwnerComponent>(*it).InvalidOwners.clear();

    TransferToNextOwner(acEvent.Entity, OwnershipTransferReason::OwnerUnavailable);
}

bool CharacterService::PublishCorpseInventory(entt::entity entity,Player* origin,Player* only) const noexcept
{
    const auto* form=m_world.try_get<FormIdComponent>(entity);
    const auto* actor=m_world.try_get<CharacterComponent>(entity);
    const auto* location=m_world.try_get<CellIdComponent>(entity);
    const auto* inventory=m_world.try_get<InventoryComponent>(entity);
    const auto* owner=m_world.try_get<OwnerComponent>(entity);
    if(!form||!form->Id||form->Id.ModId==0xffffffffu||!actor||!actor->IsDead()||
        actor->IsPlayer()||actor->IsPlayerSummon()||!actor->LeveledGeneration||
        !location||!location->Cell||!inventory||
        !KnownCorpseStock(inventory->Content,inventory->NativeInventoryKnown)||!owner)return false;
    const auto pick=actor->LeveledNpcPickId.Id;
    if(pick.ModId==0xffffffffu)return false;
    NotifyInventorySnapshot snapshot{};
    snapshot.ServerId=World::ToInteger(entity);snapshot.OwnershipEpoch=owner->OwnershipEpoch;
    snapshot.CorpseRecovery=true;snapshot.CorpseReference=form->Id;snapshot.CorpseCell=location->Cell;
    snapshot.CorpsePick=pick;snapshot.CorpseGeneration=actor->LeveledGeneration;
    snapshot.CorpseBasis=inventory->CorpseInventoryBasis;
    snapshot.CurrentInventory=inventory->Content;
    if(only)only->Send(snapshot);
    else for(auto* peer:m_world.GetPlayerManager())if(peer&&peer!=origin)peer->Send(snapshot);
    return true;
}
void CharacterService::RefreshCorpseInventories(Player& player) const noexcept
{
    for(auto entity:m_world.view<FormIdComponent,CharacterComponent,InventoryComponent>())
        PublishCorpseInventory(entity,nullptr,&player);
    for(const auto& [id,data]:m_retiredPlacedActors)
    {
        if(!data.CorpseInventory||!KnownCorpseStock(*data.CorpseInventory)||
            !data.Cell||!data.Generation||data.Pick.ModId==0xffffffffu)continue;
        NotifyInventorySnapshot snapshot{};
        snapshot.CorpseRecovery=true;
        snapshot.CorpseReference=GameId(static_cast<uint32_t>(id>>32),static_cast<uint32_t>(id));
        snapshot.CorpseCell=data.Cell;snapshot.CorpsePick=data.Pick;snapshot.CorpseGeneration=data.Generation;
        snapshot.CorpseBasis=data.InventoryBasis;snapshot.CurrentInventory=*data.CorpseInventory;
        player.Send(snapshot);
    }
}
void CharacterService::OnCharacterRemoveEvent(const CharacterRemoveEvent& acEvent) const noexcept
{
    const auto view = m_world.view<OwnerComponent>();
    const auto it = view.find(static_cast<entt::entity>(acEvent.ServerId));
    if (it == view.end())
        return;

    // Native unload is not a reset. Keep the existing native lifetime,
    // selected pick and confirmed corpse's latest common inventory.
    const auto* form=m_world.try_get<FormIdComponent>(*it);
    const auto* character=m_world.try_get<CharacterComponent>(*it);
    if (form && form->Id && form->Id.ModId!=0xffffffffu && character && character->LeveledGeneration &&
        !character->IsPlayer() && !character->IsPlayerSummon())
    {
        RetiredPlacedActor retained{character->LeveledNpcPickId.Id,character->LeveledGeneration,{}};
        const auto* inventory=m_world.try_get<InventoryComponent>(*it);
        if (character->IsDead() && inventory &&
            KnownCorpseStock(inventory->Content,inventory->NativeInventoryKnown))
        {
            retained.CorpseInventory=inventory->Content; // empty is a known result too
            retained.InventoryBasis=inventory->CorpseInventoryBasis;
            if(const auto* location=m_world.try_get<CellIdComponent>(*it))retained.Cell=location->Cell;
        }
        m_retiredPlacedActors.insert_or_assign(form->Id.LogFormat(),std::move(retained));
    }
    if (character && character->TransientRef)
    {
        auto* source=view.get<OwnerComponent>(*it).GetOwner();
        if (source)
        {
            const auto binding=m_transientActors.find({source->GetId(),character->TransientRef});
            if (binding!=m_transientActors.end() && binding->second.Entity==*it)
                m_transientActors.erase(binding);
        }
        RuntimeDiagnostics::RecordLazy("temporary_retired",[&]{return fmt::format(
            "entity={} ref={}",acEvent.ServerId,character->TransientRef);});
    }
    GameServer::Get()->GetWorld().GetScriptService().HandleCharacterDestoy(*it);

    NotifyRemoveCharacter response;
    response.ServerId = acEvent.ServerId;

    for (auto pPlayer : m_world.GetPlayerManager())
        pPlayer->Send(response);

    m_world.destroy(*it);
    spdlog::debug("Character destroyed {:X}", acEvent.ServerId);
}

void CharacterService::OnOwnershipClaimRequest(const PacketEvent<RequestOwnershipClaim>& acMessage) const noexcept
{
    const auto& message = acMessage.Packet;
    const entt::entity cEntity = static_cast<entt::entity>(message.ServerId);

    if (!GuardReaction::ValidClaimFlags(message.NativeBrawl,message.NativeFollower,message.NativeGuard)) return;
    if (message.ExpectedOwnershipEpoch==RequestOwnershipClaim::ReplicaOnly)
    {
        if (message.NativeBrawl || message.NativeFollower || message.NativeGuard) return;
        const auto* owner=m_world.try_get<OwnerComponent>(cEntity);
        const auto* character=m_world.try_get<CharacterComponent>(cEntity);
        const auto* location=m_world.try_get<CellIdComponent>(cEntity);
        if (!owner || !owner->GetOwner() || owner->GetOwner()==acMessage.pPlayer ||
            !character || !location || !acMessage.pPlayer->GetCharacter() ||
            !location->IsInRange(acMessage.pPlayer->GetCellComponent(),character->IsDragon())) return;
        CharacterSpawnRequest spawn{};
        Serialize(m_world,cEntity,&spawn);
        acMessage.pPlayer->Send(spawn);
        return;
    }

    const auto reason=message.NativeBrawl?OwnershipTransferReason::NativeBrawl:
        message.NativeFollower?OwnershipTransferReason::NativeFollower:
        message.NativeGuard?OwnershipTransferReason::NativeGuard:OwnershipTransferReason::LeaderClaim;
    if (!CanClaimOwnership(acMessage.pPlayer, cEntity, message.ExpectedOwnershipEpoch, reason))
    {
        // A claim from an older epoch means the leader missed a transfer and would keep claiming with it.
        // Send it the current owner so it catches up and can claim again.
        const auto view = m_world.view<OwnerComponent, CharacterComponent>();
        const auto it = view.find(cEntity);
        if (it == view.end())
            return;

        const auto& ownerComponent = view.get<OwnerComponent>(*it);
        Player* const pOwner = ownerComponent.GetOwner();
        if (!pOwner || pOwner == acMessage.pPlayer || message.ExpectedOwnershipEpoch >= ownerComponent.OwnershipEpoch)
            return;

        SendOwnerCorrection(*acMessage.pPlayer,cEntity,ownerComponent);
        return;
    }

    TransferOwnership(acMessage.pPlayer, cEntity, reason);
}

bool CharacterService::SendOwnerCorrection(Player& player,entt::entity entity,const OwnerComponent& owner) const noexcept
{
    const auto& character=m_world.get<CharacterComponent>(entity);
    NotifyOwnershipTransfer notify{};
    notify.ServerId=World::ToInteger(entity);
    notify.OwnerPlayerId=owner.GetOwner()->GetId();
    notify.OwnershipEpoch=owner.OwnershipEpoch;
    notify.CurrentActorData=BuildActorData(entity);
    notify.LeveledNpcPickId=character.LeveledNpcPickId.Id;
    notify.LeveledGeneration=character.LeveledGeneration;
    notify.FactionsContent=character.FactionsContent;
    return player.Send(notify);
}

bool CharacterService::SendAssignment(Player& player,const AssignCharacterResponse& response,bool preserve) const noexcept
{
    if (player.Send(response)) return true;
    // Keep only the identity and the exceptional unresolved inventory.
    // Rebuild normal replies from live data, never recreate the actor.
    auto& retry=m_pendingAssignments[{player.GetId(),response.Cookie}];
    retry={response.ServerId,response.RestoredCorpseInventory,{}};
    if (preserve && response.RestoredCorpseInventory) retry.InventoryFallback=response.CurrentInventory;
    return false;
}

void CharacterService::ForgetCharacterMessages(uint32_t player) const noexcept
{
    const auto matches=[player](const auto& entry){return entry.first.first==player;};
    std::erase_if(m_pendingAssignments,matches);
    std::erase_if(m_pendingOwnershipNotices,matches);
}

void CharacterService::RetryCharacterMessages() const noexcept
{
    if (m_pendingAssignments.empty() && m_pendingOwnershipNotices.empty()) return;
    const auto now=std::chrono::steady_clock::now();
    if (now<m_retryCharacters) return;
    m_retryCharacters=now+std::chrono::seconds(1);
    std::erase_if(m_pendingAssignments,[this](const auto& entry){
        const auto [playerId,cookie]=entry.first;
        auto* player=m_world.GetPlayerManager().GetById(playerId);
        if (!player) return true;
        const auto& retry=entry.second;
        const auto entity=static_cast<entt::entity>(retry.ServerId);
        AssignCharacterResponse response{};
        response.Cookie=cookie;
        // A retired entity returns an empty cookie reply (epoch zero).
        // The client can then rediscover a still-loaded placed actor.
        if (m_world.valid(entity) && m_world.all_of<OwnerComponent,CharacterComponent>(entity))
        {
            response.Owner=m_world.get<OwnerComponent>(entity).GetOwner()==player;
            PopulateAssignmentResponse(entity,response);
            response.RestoredCorpseInventory=retry.Restored && response.IsDead;
            if (response.RestoredCorpseInventory && retry.InventoryFallback)
                response.CurrentInventory=*retry.InventoryFallback;
        }
        return player->Send(response);
    });
    std::erase_if(m_pendingOwnershipNotices,[this](const auto& entry){
        const auto [playerId,id]=entry.first;
        auto* player=m_world.GetPlayerManager().GetById(playerId);
        const auto entity=static_cast<entt::entity>(id);
        if (!player || !m_world.valid(entity) || !m_world.all_of<OwnerComponent,CharacterComponent>(entity)) return true;
        const auto& owner=m_world.get<OwnerComponent>(entity);
        return !owner.GetOwner() || owner.GetOwner()==player || owner.OwnershipEpoch!=entry.second ||
            SendOwnerCorrection(*player,entity,owner);
    });
}

void CharacterService::OnCharacterSpawned(const CharacterSpawnedEvent& acEvent) const noexcept
{
    CharacterSpawnRequest message;
    Serialize(m_world, acEvent.Entity, &message);

    const auto& ownerComp = m_world.get<OwnerComponent>(acEvent.Entity);
    RuntimeDiagnostics::RecordLazy("npc_server_spawn",[&]{return fmt::format(
        "entity={} epoch={} owner={} base={} mod={} cell={} cell_mod={} generation={} pick={} pick_mod={} dead={} player={}",
        message.ServerId,message.OwnershipEpoch,ownerComp.GetOwner()?ownerComp.GetOwner()->GetId():0,
        message.FormId.BaseId,message.FormId.ModId,message.CellId.BaseId,message.CellId.ModId,
        message.LeveledGeneration,message.LeveledNpcPickId.BaseId,message.LeveledNpcPickId.ModId,message.IsDead,message.IsPlayer);});
    if (!GameServer::Get()->SendToPlayersInRange(message, acEvent.Entity, ownerComp.GetOwner()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);

    GameServer::Get()->GetWorld().GetScriptService().HandleCharacterSpawn(acEvent.Entity);
}

void CharacterService::OnReferencesMoveRequest(const PacketEvent<ClientReferencesMoveRequest>& acMessage) const noexcept
{
    OwnerView<MovementComponent, CellIdComponent, CharacterComponent> view(m_world, acMessage.GetSender());

    auto& message = acMessage.Packet;

    // Relayed as soon as it arrives, with the owner's capture tick, so receivers can schedule it on the owner's timeline.
    // Snapshots can arrive out of order, receivers sort them out.
    Map<Player*, ServerReferencesMoveRequest> messages;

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

        auto& owner = m_world.get<OwnerComponent>(*itor);
        if (!owner.IsCurrentOwner(acMessage.pPlayer, movement.OwnershipEpoch))
            continue;

        if (characterComponent.IsPlayer())
        {
            const auto& playerCell=acMessage.pPlayer->GetCellComponent();
            if (movement.WorldSpaceId!=playerCell.WorldSpaceId ||
                (!movement.WorldSpaceId && movement.CellId!=playerCell.Cell)) continue;
        }

        // Delayed frames must not rewind the canonical cell or position. Old
        // frames in the same cell may still feed STR's interpolation buffer.
        const bool sameEpoch = movementComponent.LastMovementEpoch == movement.OwnershipEpoch;
        if (sameEpoch && message.Tick == movementComponent.LastMovementTick)
            continue;
        const bool historical = sameEpoch && message.Tick < movementComponent.LastMovementTick;
        if (historical && (cellIdComponent.Cell != movement.CellId || cellIdComponent.WorldSpaceId != movement.WorldSpaceId))
            continue;

        const auto previousLocation = cellIdComponent;
        const bool livingNpc=!characterComponent.IsDead()&&!characterComponent.IsPlayer()&&
            !characterComponent.IsMount()&&!characterComponent.IsPlayerSummon();
        // Only a current sample needs a follower-right lookup.
        const auto* form=historical?nullptr:m_world.try_get<FormIdComponent>(*itor);
        const auto right=form&&movement.NativeFollower?m_followerRights.find(form->Id.LogFormat()):m_followerRights.end();
        NormalizeNativePriorities(owner,movement,historical,livingNpc,
            form&&form->Id&&form->Id.ModId!=0xffffffffu,
            right!=m_followerRights.end()&&right->second.Confirmed&&right->second.Owner==acMessage.pPlayer->GetId());
        if (!historical)
        {
            // Door transitions invalidate the replay chain before Serialize
            // builds a spawn for observers on the other side. Crossing an
            // exterior grid line in the same world is continuous movement.
            if (!sameEpoch) movementComponent.LastPreviousAreaTick=0;
            if (previousLocation.WorldSpaceId!=movement.WorldSpaceId ||
                (!movement.WorldSpaceId && previousLocation.Cell!=movement.CellId))
            {
                if (sameEpoch) movementComponent.LastPreviousAreaTick=movementComponent.LastMovementTick;
                if (auto* animation=m_world.try_get<AnimationComponent>(entity))
                    animation->ActionsReplayCache.Clear();
            }
            movementComponent.LastMovementEpoch = movement.OwnershipEpoch;
            movementComponent.LastMovementTick = message.Tick;
            movementComponent.Tick = message.Tick;
            movementComponent.Position = movement.Position;
            movementComponent.Rotation = glm::vec3(movement.Rotation.x, 0.f, movement.Rotation.y);
            movementComponent.Variables = movement.Variables;
            movementComponent.Direction = movement.Direction;

            cellIdComponent.Cell = movement.CellId;
            cellIdComponent.WorldSpaceId = movement.WorldSpaceId;
            cellIdComponent.CenterCoords = GridCellCoords::CalculateGridCellCoords(movement.Position.x, movement.Position.y);
        }

        const bool changedArea = !historical &&
            (previousLocation.Cell != cellIdComponent.Cell || previousLocation.WorldSpaceId != cellIdComponent.WorldSpaceId ||
             previousLocation.CenterCoords != cellIdComponent.CenterCoords);
        std::optional<CharacterSpawnRequest> spawn;
        for (auto pPlayer : m_world.GetPlayerManager())
        {
            if (pPlayer == acMessage.pPlayer) continue;
            const bool inRange = cellIdComponent.IsInRange(pPlayer->GetCellComponent(), characterComponent.IsDragon());
            if (changedArea)
            {
                const bool wasInRange = previousLocation.IsInRange(pPlayer->GetCellComponent(), characterComponent.IsDragon());
                if (inRange && !wasInRange)
                {
                    if (!spawn) Serialize(m_world, entity, &spawn.emplace());
                    pPlayer->Send(*spawn);
                }
                else if (wasInRange && !inRange)
                {
                    NotifyRemoveCharacter remove{};
                    remove.ServerId = id;
                    remove.OutOfRange = true;
                    pPlayer->Send(remove);
                }
            }
            if (!inRange) continue;

            auto& relay = messages[pPlayer];
            relay.Tick = message.Tick;
            auto& outgoing=relay.Updates[id];
            outgoing=movement;
            outgoing.ConfirmedDead=!historical && !characterComponent.IsPlayer() &&
                characterComponent.IsDead() && movement.ConfirmedDead && !movement.BleedingOut;
            CopyNativePriorities(owner,outgoing);
        }
    }

    // Sent right away, Nagle would hold every relay back by up to 5 ms waiting for more to share the packet with
    for (auto& [pPlayer, relay] : messages)
        pPlayer->Send(relay, TiltedPhoques::kUnreliableNoNagle);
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

        const auto epoch = message.Epochs.find(id);
        const auto& owner = m_world.get<OwnerComponent>(*itor);
        if (epoch == message.Epochs.end() || !owner.IsCurrentOwner(acMessage.pPlayer, epoch->second)) continue;
        if (const auto* character=m_world.try_get<CharacterComponent>(*itor);
            character && !character->IsPlayer() && character->IsDead()) continue;
        NotifyActionEvents notify;
        notify.Epochs[id] = epoch->second;
        auto& acceptedActions = notify.Actions[id];
        const auto* motion=m_world.try_get<MovementComponent>(entity);
        const auto previous=motion && motion->LastMovementEpoch==epoch->second ? motion->LastPreviousAreaTick : 0;

        for (auto& action : actions)
        {
            if (previous && action.Tick<=previous) continue;
            auto [canceled, reason] = GameServer::Get()->GetWorld().GetScriptService().HandleCharacterMove(entity);
            if (!canceled)
                acceptedActions.push_back(action);
        }

        view.get<AnimationComponent>(*itor).ActionsReplayCache.AppendAll(acceptedActions);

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

        if (it == std::end(view) || view.get<OwnerComponent>(*it).GetOwner() != acMessage.pPlayer)
            continue;

        auto& characterComponent = view.get<CharacterComponent>(*it);
        characterComponent.FactionsContent = factions;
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

    const entt::entity cEntity = static_cast<entt::entity>(message.ActorId);
    const auto* owner = m_world.try_get<OwnerComponent>(cEntity);
    if (!owner || !owner->IsCurrentOwner(acMessage.pPlayer, message.OwnershipEpoch)) return;
    NotifyNewPackage notify;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.ActorId = message.ActorId;
    notify.PackageId = message.PackageId;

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
    (void)acMessage; // Legacy wire opcode retained; STM never relays XP.
}

void CharacterService::BroadcastFollower(const GameId& npc,uint32_t owner,bool occupied) const noexcept
{
    for (auto* peer:m_world.GetPlayerManager())
    {
        NotifyFollowerState state{}; state.Npc=npc;
        state.Kind=occupied && owner!=peer->GetId()?NotifyFollowerState::Busy:NotifyFollowerState::Free;
        peer->Send(state);
    }
}

void CharacterService::UpdateFollowerRights() const noexcept
{
    if (!m_world.GetPlayerManager().Count()) { m_followerRights.clear(); return; }
    const auto now=std::chrono::steady_clock::now();
    for (auto it=m_followerRights.begin();it!=m_followerRights.end();)
    {
        auto& right=it->second;
        if (!right.Confirmed && (now>=right.Deadline || !m_world.GetPlayerManager().GetById(right.Owner)))
        {
            BroadcastFollower(right.Npc,0,false);
            it=m_followerRights.erase(it);
            continue;
        }
        if (right.Confirmed && right.Owner && !m_world.GetPlayerManager().GetById(right.Owner))
        {
            right.Owner=0; // retain the claim, not the simulation or a stale connection id
            BroadcastFollower(right.Npc,0,true);
        }
        ++it;
    }
}

void CharacterService::OnFollowerState(const PacketEvent<RequestFollowerState>& event) const noexcept
{
    const auto& req=event.Packet;
    auto* player=event.pPlayer;
    const auto id=player->GetId();
    UpdateFollowerRights();
    if (req.Kind==RequestFollowerState::Teammate)
    {
        if(!req.Npc || req.Npc.ModId==0xffffffffu || req.Token>1)return;
        auto it=m_followerRights.find(req.Npc.LogFormat());
        if(!req.Token)
        {
            if(it==m_followerRights.end() || it->second.Owner!=id || !it->second.Extra)return;
            m_followerRights.erase(it);
            for(auto entity:m_world.view<FormIdComponent,OwnerComponent>())
                if(m_world.get<FormIdComponent>(entity).Id==req.Npc)
                    m_world.get<OwnerComponent>(entity).NativeFollower=false;
            BroadcastFollower(req.Npc,0,false);
        }
        else
        {
            if(it!=m_followerRights.end() && (!it->second.Confirmed ||
               (it->second.Owner && it->second.Owner!=id)))
            {
                NotifyFollowerState busy{};busy.Npc=req.Npc;busy.Kind=NotifyFollowerState::Busy;
                player->Send(busy);
                return;
            }
            m_followerRights.insert_or_assign(req.Npc.LogFormat(),FollowerRight{req.Npc,id,0,true,{},true});
            BroadcastFollower(req.Npc,id,true);
        }
        RuntimeDiagnostics::RecordLazy("follower_teammate_right",[&]{return fmt::format(
            "player={} mod={} form={} active={}",id,req.Npc.ModId,req.Npc.BaseId,req.Token);});
        return;
    }
    if (req.Kind==RequestFollowerState::Report)
    {
        if (req.Token) return;
        // An explicit native alias observation releases only this connection's
        // previous confirmed follower. An unresolved handle never sends a report.
        for (auto it=m_followerRights.begin();it!=m_followerRights.end();)
        {
            const auto& right=it->second;
            if (right.Owner==id && right.Confirmed && !right.Extra && right.Npc!=req.Npc)
            {
                // The native alias report removes this right now, not
                // after the simulator's next unreliable movement sample.
                for(auto entity:m_world.view<FormIdComponent,OwnerComponent>())
                    if(m_world.get<FormIdComponent>(entity).Id==right.Npc)
                        m_world.get<OwnerComponent>(entity).NativeFollower=false;
                BroadcastFollower(right.Npc,0,false);
                it=m_followerRights.erase(it);
            }
            else ++it;
        }
        if (req.Npc)
        {
            auto [it,inserted]=m_followerRights.try_emplace(req.Npc.LogFormat(),FollowerRight{req.Npc,id,0,true,{}});
            auto& right=it->second;
            if (inserted || right.Owner==id || (!right.Owner && right.Confirmed))
            {
                right.Owner=id; right.Confirmed=true; right.Token=0; right.Extra=false;
                BroadcastFollower(req.Npc,id,true);
            }
        }
        // Send existing live and detached rights to a newly reporting client.
        for (const auto& [key,right]:m_followerRights)
        {
            NotifyFollowerState state{}; state.Npc=right.Npc;
            state.Kind=right.Owner==id?NotifyFollowerState::Free:NotifyFollowerState::Busy;
            player->Send(state);
        }
        return;
    }
    if (!req.Npc || !req.Token) return;
    auto it=m_followerRights.find(req.Npc.LogFormat());
    if (req.Kind==RequestFollowerState::Cancel)
    {
        if (it!=m_followerRights.end() && !it->second.Confirmed && it->second.Owner==id && it->second.Token==req.Token)
        {
            m_followerRights.erase(it);
            BroadcastFollower(req.Npc,0,false);
        }
        return;
    }
    if (req.Kind!=RequestFollowerState::Reserve) return;
    NotifyFollowerState result{}; result.Npc=req.Npc; result.Token=req.Token; result.Kind=NotifyFollowerState::Denied;
    // A missing or unresolved initial alias is not a confirmed occupation.
    // Native conditions and known rights still decide this specific hire.
    bool available=it==m_followerRights.end();
    for (const auto& [key,right]:m_followerRights)
        if (right.Owner==id) available=false;
    // A native hire is only reserved for an existing nearby placed NPC.
    bool nearby=false;
    auto view=m_world.view<FormIdComponent,CharacterComponent,CellIdComponent>();
    for (auto entity:view)
    {
        const auto& actor=view.get<CharacterComponent>(entity);
        if (view.get<FormIdComponent>(entity).Id!=req.Npc || actor.IsPlayer() || actor.IsPlayerSummon() ||
            actor.IsMount() || actor.IsDead()) continue;
        nearby=view.get<CellIdComponent>(entity).IsInRange(player->GetCellComponent(),actor.IsDragon());
        break;
    }
    if (available && nearby)
    {
        m_followerRights.emplace(req.Npc.LogFormat(),FollowerRight{req.Npc,id,req.Token,false,std::chrono::steady_clock::now()+std::chrono::seconds(15)});
        BroadcastFollower(req.Npc,id,true);
        result.Kind=NotifyFollowerState::Granted;
    }
    player->Send(result);
}

void CharacterService::OnDialogueRequest(const PacketEvent<DialogueRequest>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;
    if (message.Interaction==DialogueRequest::Session)
    {
        auto* sender=acMessage.pPlayer;
        auto* party=m_world.GetPartyService().GetPlayerParty(sender);
        if (!party||party->Members.size()!=2||!message.ChoiceId||
            message.ScenePhase>DialogueRequest::SessionClose) return;
        if (message.ScenePhase==DialogueRequest::SessionChoice&&
            (message.SoundFilename.empty()||message.SoundFilename.size()>2048)) return;
        // Stateless HUD relay: no NPC lookup, ownership, permissions,
        // quest changes or server-side conversation history.
        NotifyDialogue notice{};
        notice.Interaction=NotifyDialogue::Session;notice.ScenePhase=message.ScenePhase;
        notice.ChoiceId=message.ChoiceId;notice.SpeakerPlayerId=sender->GetId();
        if (message.ScenePhase==DialogueRequest::SessionChoice) notice.SoundFilename=message.SoundFilename;
        for (auto* peer:party->Members) if (peer&&peer!=sender) peer->Send(notice);
        return;
    }
    if (message.Interaction)
    {
        auto* sender=acMessage.pPlayer;
        auto* party=m_world.GetPartyService().GetPlayerParty(sender);
        const auto entity=static_cast<entt::entity>(message.ServerId);
        const auto* actor=m_world.try_get<CharacterComponent>(entity);
        const auto* cell=m_world.try_get<CellIdComponent>(entity);
        const auto partyId=sender->GetParty().JoinedPartyId;
        if (!partyId || !party || !actor || actor->IsPlayer() || actor->IsPlayerSummon() ||
            !m_world.all_of<FormIdComponent>(entity) || !cell ||
            !cell->IsInRange(sender->GetCellComponent(),actor->IsDragon()) ||
            !message.ChoiceId || !message.TopicId || !message.QuestId) return;
        const auto now=std::chrono::steady_clock::now();
        if (message.Interaction==DialogueRequest::Choice)
        {
            if (message.Rank) return;
            m_dialogueChoices[sender->GetId()]={message.ServerId,message.ChoiceId,*partyId,message.QuestId,message.TopicId,now+std::chrono::seconds(300),0};
            return;
        }
        if (message.Interaction!=DialogueRequest::Outcome || message.Rank<1 || message.Rank>4) return;
        const auto it=m_dialogueChoices.find(sender->GetId());
        const auto matches=[&](const DialogueChoice& choice) {
            return now<choice.Expires && choice.Party==*partyId && choice.Actor==message.ServerId &&
                choice.Quest==message.QuestId && choice.Topic==message.TopicId;
        };
        if (it==m_dialogueChoices.end() || !matches(it->second) ||
            it->second.Nonce!=message.ChoiceId || it->second.Rank>=message.Rank) return;
        it->second.Rank=message.Rank;
        for (auto* peer:party->Members)
        {
            if (!peer || peer==sender || !cell->IsInRange(peer->GetCellComponent(),actor->IsDragon())) continue;
            const auto other=m_dialogueChoices.find(peer->GetId());
            if (other==m_dialogueChoices.end() || !matches(other->second)) continue;
            NotifyDialogue outcome{};
            outcome.ServerId=message.ServerId;
            outcome.Interaction=NotifyDialogue::Outcome;
            outcome.ChoiceId=other->second.Nonce;
            outcome.TopicId=message.TopicId;
            outcome.QuestId=message.QuestId;
            outcome.Rank=message.Rank;
            peer->Send(outcome);
        }
        return;
    }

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

    const auto isTemporary = gameId.ModId == std::numeric_limits<uint32_t>::max();
    // An ordinary temporary actor has one native source. Rediscovery can
    // overtake a cancelled assignment or a queued ownership release.
    const uint32_t transient=isTemporary && !message.IsMount && !message.IsPlayerSummon
        ? (0xff000000u | gameId.BaseId) : 0;
    const auto key=std::make_pair(acMessage.pPlayer->GetId(),transient);
    if (transient)
    {
        if (auto found=m_transientActors.find(key);found!=m_transientActors.end())
        {
            const auto prior=found->second;
            const auto* actor=m_world.try_get<CharacterComponent>(prior.Entity);
            const auto* owner=m_world.try_get<OwnerComponent>(prior.Entity);
            if (actor && actor->TransientRef==transient && owner && owner->GetOwner()==acMessage.pPlayer)
            {
                if (prior.Cookie==message.Cookie)
                {
                    AssignCharacterResponse reply{};
                    reply.Cookie=message.Cookie;
                    reply.Owner=true;
                    PopulateAssignmentResponse(prior.Entity,reply);
                    SendAssignment(*acMessage.pPlayer,reply,false);
                    return;
                }
                // A fresh cookie may indicate reuse of a local FF number.
                // Never let a late decline for the old ID affect its successor.
                m_world.GetDispatcher().trigger(CharacterRemoveEvent(World::ToInteger(prior.Entity)));
            }
        }
    }
    const auto cEntity = m_world.create();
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

    m_world.emplace<OwnerComponent>(cEntity, acMessage.pPlayer);

    auto& cellIdComponent = m_world.emplace<CellIdComponent>(cEntity, message.CellId);
    if (message.WorldSpaceId != GameId{})
    {
        cellIdComponent.WorldSpaceId = message.WorldSpaceId;
        cellIdComponent.CenterCoords = GridCellCoords::CalculateGridCellCoords(message.Position);
    }

    auto& characterComponent = m_world.emplace<CharacterComponent>(cEntity);
    characterComponent.ChangeFlags = message.ChangeFlags;
    characterComponent.SaveBuffer = std::move(message.AppearanceBuffer);
    characterComponent.BaseId = FormIdComponent(message.FormId);
    if (transient)
    {
        characterComponent.TransientRef=transient;
        m_transientActors.insert_or_assign(key,TransientBinding{cEntity,message.Cookie});
        RuntimeDiagnostics::RecordLazy("temporary_registered",[&]{return fmt::format(
            "entity={} source={} ref={} npc={} mod={} cookie={}",World::ToInteger(cEntity),
            key.first,transient,baseId.BaseId,baseId.ModId,message.Cookie);});
    }
    GameId selectedPick=message.LeveledNpcPickId;
    std::optional<Inventory> retainedInventory;
    bool unresolvedSavedCorpse=false;
    const bool placedCorpse=!isCustom&&!message.IsPlayerSummon&&message.CurrentActorData.IsDead;
    const bool knownCorpse=placedCorpse&&
        KnownCorpseStock(message.CurrentActorData.InitialInventory,message.HasNativeInventory);
    const bool savedCorpse=knownCorpse&&message.HasSavedCorpseInventory&&!message.ResetLeveledGeneration;
    uint8_t inventoryBasis=savedCorpse?ObjectData::SavedInventory:ObjectData::GeneratedInventory;
    if (!isCustom && !message.IsPlayerSummon)
    {
        if (const auto retired=m_retiredPlacedActors.find(gameId.LogFormat()); retired!=m_retiredPlacedActors.end())
        {
            const auto& prior=retired->second;
            characterComponent.LeveledGeneration=prior.Generation;
            const bool reset=CanAcceptLeveledReset(prior.Generation,message.ResetLeveledGeneration,
                !prior.Pick || static_cast<bool>(selectedPick),message.CurrentActorData.IsDead);
            if (reset) characterComponent.LeveledGeneration=NextLeveledGeneration(prior.Generation);
            else
            {
                // Both observations must refer to the same native corpse,
                // not an alive actor, different leveled base or reset.
                // The new local read may be unavailable. That does not
                // invalidate a previously confirmed stock in the same
                // cell/pick/cycle. Keep it until native readiness.
                if (prior.CorpseInventory && prior.Cell && prior.Cell==message.CellId &&
                    CanRestoreCorpseInventory(message.CurrentActorData.IsDead,
                        KnownCorpseStock(*prior.CorpseInventory),
                        prior.Pick==selectedPick,message.ResetLeveledGeneration))
                {
                    retainedInventory=std::move(retired->second.CorpseInventory);
                    inventoryBasis=prior.InventoryBasis;
                    if (savedCorpse && prior.Generation==1 && prior.InventoryBasis!=ObjectData::LiveInventory)
                    {
                        if (prior.InventoryBasis==ObjectData::GeneratedInventory)
                            retainedInventory=message.CurrentActorData.InitialInventory;
                        else if (!MergeSavedCorpseInventory(*retainedInventory,message.CurrentActorData.InitialInventory))
                            unresolvedSavedCorpse=true;
                        if(!unresolvedSavedCorpse)inventoryBasis=ObjectData::SavedInventory;
                    }
                }
                if (prior.Pick) selectedPick=prior.Pick;
            }
            m_retiredPlacedActors.erase(retired);
        }
        else characterComponent.LeveledGeneration=1;
    }
    if (selectedPick) characterComponent.LeveledNpcPickId=FormIdComponent(selectedPick);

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

    auto& inventoryComponent = m_world.emplace<InventoryComponent>(cEntity);
    inventoryComponent.Content = retainedInventory ? std::move(*retainedInventory) : message.CurrentActorData.InitialInventory;
    inventoryComponent.NativeInventoryKnown = retainedInventory.has_value() ||
        (placedCorpse?knownCorpse:message.HasNativeInventory);
    inventoryComponent.CorpseInventoryBasis=inventoryBasis;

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
    response.RestoredCorpseInventory = retainedInventory.has_value();
    PopulateAssignmentResponse(cEntity, response);
    if (unresolvedSavedCorpse)
        response.CurrentInventory=message.CurrentActorData.InitialInventory;

    SendAssignment(*acMessage.pPlayer,response,unresolvedSavedCorpse);

    auto& dispatcher = m_world.GetDispatcher();
    dispatcher.trigger(CharacterSpawnedEvent(cEntity));
    PublishCorpseInventory(cEntity,acMessage.pPlayer);
    if(!unresolvedSavedCorpse)PublishCorpseInventory(cEntity,nullptr,acMessage.pPlayer);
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
        aResponse.LeveledGeneration=pCharacterComponent->LeveledGeneration;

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
    case OwnershipTransferReason::LeaderAssignment:
        return "party leader assignment";
    case OwnershipTransferReason::LeaderClaim:
        return "party leader claim";
    case OwnershipTransferReason::NativeBrawl:
        return "native brawl participant";
    case OwnershipTransferReason::NativeFollower:
        return "native follower alias";
    case OwnershipTransferReason::NativeGuard:
        return "native guard reaction";
    case OwnershipTransferReason::Mount:
        return "mounting";
    case OwnershipTransferReason::Relinquish:
        return "owner relinquished control";
    case OwnershipTransferReason::OwnerUnavailable:
        return "owner became unavailable";
    }

    return "unknown reason";
}

bool CharacterService::CanClaimOwnership(Player* apPlayer, const entt::entity aEntity, const uint32_t aExpectedOwnershipEpoch, const OwnershipTransferReason aReason) const noexcept
{
    const uint32_t serverId = World::ToInteger(aEntity);
    const char* pReasonName = GetOwnershipTransferReasonName(aReason);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent, FormIdComponent>();
    const auto it = view.find(aEntity);
    if (it == view.end())
    {
        spdlog::debug("Rejected {} from player {:X} because actor {:X} is unavailable or temporary", pReasonName, apPlayer->GetId(), serverId);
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

    if (characterComponent.IsMount() || characterComponent.IsPlayer() || characterComponent.IsPlayerSummon())
        return reject("the actor cannot be claimed");
    if (characterComponent.IsDead() && (aReason==OwnershipTransferReason::NativeBrawl ||
        aReason==OwnershipTransferReason::NativeFollower || aReason==OwnershipTransferReason::NativeGuard))
        return reject("no living actor for a native interaction");
    const auto& form=view.get<FormIdComponent>(*it).Id;
    if (aReason==OwnershipTransferReason::NativeGuard&&
        (!form||form.ModId==0xffffffffu||characterComponent.IsDead()))
        return reject("no living placed actor for the guard reaction");
    const auto right=m_followerRights.find(form.LogFormat());
    if (aReason==OwnershipTransferReason::NativeFollower &&
        (right==m_followerRights.end() || !right->second.Confirmed || right->second.Owner!=apPlayer->GetId()))
        return reject("no confirmed native follower alias for this player");
    if (right!=m_followerRights.end() && right->second.Confirmed && right->second.Owner &&
        m_world.GetPlayerManager().GetById(right->second.Owner) && right->second.Owner!=apPlayer->GetId())
        return reject("another connected player has the native follower right");
    if (ownerComponent.NativeBrawl || (ownerComponent.NativeFollower && aReason!=OwnershipTransferReason::NativeFollower))
        return reject("the current simulator has native brawl/follower priority");
    if (GuardReaction::ProtectsOwner(ownerComponent.NativeGuard,
        aReason==OwnershipTransferReason::NativeBrawl,aReason==OwnershipTransferReason::NativeFollower))
        return reject("the current simulator has a native guard reaction");

    if (!apPlayer->GetCellComponent().IsInRange(cellIdComponent, characterComponent.IsDragon()))
        return reject("the actor is out of range");

    auto& partyService = m_world.GetPartyService();
    if (!partyService.IsPlayerInParty(apPlayer) ||
        (aReason!=OwnershipTransferReason::NativeBrawl && aReason!=OwnershipTransferReason::NativeFollower &&
         aReason!=OwnershipTransferReason::NativeGuard && !partyService.IsPlayerLeader(apPlayer)))
        return reject("the player is not the party leader or native participant");

    PartyService::Party* const pParty = partyService.GetPlayerParty(apPlayer);
    if (!pParty || std::find(pParty->Members.begin(), pParty->Members.end(), pCurrentOwner) == pParty->Members.end())
        return reject("the current owner is not in the party");
    if (aReason==OwnershipTransferReason::NativeGuard&&pParty->Members.size()!=2)
        return reject("the native guard reaction requires the existing duo");

    return true;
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

    auto& ownerComponent = view.get<OwnerComponent>(*it);
    Player* const pOldOwner = ownerComponent.GetOwner();
    if (pOldOwner == apPlayer)
        return true;

    const auto& character = view.get<CharacterComponent>(*it);
    const auto& location = view.get<CellIdComponent>(*it);
    const bool leaving = aReason == OwnershipTransferReason::Relinquish || aReason == OwnershipTransferReason::OwnerUnavailable ||
        aReason == OwnershipTransferReason::NativeBrawl || aReason == OwnershipTransferReason::NativeFollower ||
        aReason == OwnershipTransferReason::NativeGuard;
    if (leaving && !character.IsPlayer())
    {
        CharacterSpawnRequest snapshot{};
        Serialize(m_world, aEntity, &snapshot);
        if (!apPlayer->Send(snapshot)) return false;
    }
    const uint32_t oldOwnerId = pOldOwner ? pOldOwner->GetId() : 0;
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
    notify.LeveledGeneration=character.LeveledGeneration;
    notify.FactionsContent = character.FactionsContent;
    if (leaving && !character.IsPlayer() && !character.IsPlayerSummon() && (location.Cell || location.WorldSpaceId))
        if (const auto* movement = m_world.try_get<MovementComponent>(aEntity))
        {
            auto& target = notify.FinalPosition.emplace();
            target.CellId = location.Cell;
            target.WorldSpaceId = location.WorldSpaceId;
            target.Position = movement->Position;
        }

    // The target must have its snapshot and reliable grant queued before
    // the server changes epoch or tells the previous simulator to stop.
    if (!apPlayer->Send(notify)) return false;
    ownerComponent.SetOwner(apPlayer);
    ownerComponent.OwnershipEpoch = newEpoch;
    RuntimeDiagnostics::RecordLazy("npc_owner_server_transfer",[&]{return fmt::format(
        "entity={} old_player={} player={} old_epoch={} epoch={} reason={} generation={}",
        notify.ServerId,oldOwnerId,notify.OwnerPlayerId,oldEpoch,newEpoch,pReasonName,notify.LeveledGeneration);});
    ownerComponent.NativeBrawl=aReason==OwnershipTransferReason::NativeBrawl;
    ownerComponent.NativeFollower=aReason==OwnershipTransferReason::NativeFollower;
    ownerComponent.NativeGuard=aReason==OwnershipTransferReason::NativeGuard;
    if (auto* animation = m_world.try_get<AnimationComponent>(aEntity))
        animation->ActionsReplayCache.Clear();
    if (aResetInvalidOwners)
        ownerComponent.InvalidOwners.clear();

    // The recipient already got the grant. Include the old owner even
    // outside the cell, except when its world has already been torn down.
    for (auto* peer:m_world.GetPlayerManager())
    {
        if (peer==apPlayer || !peer->GetCharacter()) continue;
        if (peer!=pOldOwner && !location.IsInRange(peer->GetCellComponent(),character.IsDragon())) continue;
        if (!peer->Send(notify))
            m_pendingOwnershipNotices.insert_or_assign({peer->GetId(),notify.ServerId},newEpoch);
    }

    spdlog::debug(
        "Transferred ownership of actor {:X} from player {:X} to player {:X} for {} (epoch {} to {})",
        notify.ServerId, oldOwnerId, notify.OwnerPlayerId, pReasonName, oldEpoch, newEpoch);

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

    // Handing a temporary replica to another simulator makes it a second
    // original when the native source reappears. Retire only its network ID.
    if (characterComponent.TransientRef)
    {
        m_world.GetDispatcher().trigger(CharacterRemoveEvent(World::ToInteger(aEntity)));
        return;
    }

    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer == ownerComponent.GetOwner())
            continue;

        if (std::find(ownerComponent.InvalidOwners.begin(), ownerComponent.InvalidOwners.end(), pPlayer) != ownerComponent.InvalidOwners.end())
            continue;

        if (!pPlayer->GetCellComponent().IsInRange(cellIdComponent, characterComponent.IsDragon()))
            continue;

        // Retain every owner that declined this handoff chain so the actor cannot bounce between unloaded clients.
        if (TransferOwnership(pPlayer, aEntity, aReason, false))
            return;
    }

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
        if (!characterComponent.IsDirtyFactions())
            continue;

        for (auto pPlayer : m_world.GetPlayerManager())
        {
            if (pPlayer == ownerComponent.GetOwner())
                continue;

            if (!cellIdComponent.IsInRange(pPlayer->GetCellComponent(), characterComponent.IsDragon()))
                continue;

            auto& message = messages[pPlayer];
            // NotifyFactionsChanges rejects counts >= 0x400.
            if (message.Changes.size()==0x3ff)
            {
                pPlayer->Send(message);
                message.Changes.clear();
            }
            auto& change = message.Changes[World::ToInteger(entity)];

            change = characterComponent.FactionsContent;
        }

        characterComponent.SetDirtyFactions(false);
    }

    for (auto [pPlayer, message] : messages)
    {
        if (!message.Changes.empty())
            pPlayer->Send(message);
    }
}
