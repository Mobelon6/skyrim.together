#include "Forms/TESObjectCELL.h"
#include "Forms/TESWorldSpace.h"
#include "Services/PapyrusService.h"
#include <Services/PartyService.h>
#include <Services/PlayerService.h>

#include <Services/CharacterService.h>
#include <Services/DiscoveryService.h>
#include <Services/InventoryService.h>
#include <Services/QuestService.h>
#include <Services/TransportService.h>

#include <Games/References.h>
#include <Games/Misc/SubtitleManager.h>

#include <Forms/TESNPC.h>
#include <Interface/UI.h>
#include <Forms/TESQuest.h>

#include <BranchInfo.h>
#include <Components.h>

#include <Systems/InterpolationSystem.h>
#include <Systems/AnimationSystem.h>
#include <Systems/CacheSystem.h>
#include <Systems/FaceGenSystem.h>
#include <Systems/LeveledNpcSystem.h>
#include <Systems/OwnershipSystem.h>

#include <Events/ActorAddedEvent.h>
#include <Events/ActorRemovedEvent.h>
#include <Events/UpdateEvent.h>
#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/MountEvent.h>
#include <Events/InitPackageEvent.h>
#include <Events/BeastFormChangeEvent.h>
#include <Events/AddExperienceEvent.h>
#include <Events/DialogueEvent.h>
#include <Events/SubtitleEvent.h>
#include <Events/MoveActorEvent.h>
#include <Events/PartyJoinedEvent.h>

#include <Structs/ActionEvent.h>
#include <Messages/AssignCharacterRequest.h>
#include <Messages/AssignCharacterResponse.h>
#include <Messages/ServerReferencesMoveRequest.h>
#include <Messages/ClientReferencesMoveRequest.h>
#include <Messages/RequestActionEvents.h>
#include <Messages/NotifyActionEvents.h>
#include <Messages/CharacterSpawnRequest.h>
#include <Services/HomeInstance.h>
#include <HomeScope.h>
#include <Services/HomeResidentProjection.h>
#include <Messages/RequestFactionsChanges.h>
#include <Messages/NotifyFactionsChanges.h>
#include <Messages/NotifyRemoveCharacter.h>
#include <Messages/RequestOwnershipTransfer.h>
#include <Messages/NotifyOwnershipTransfer.h>
#include <Messages/RequestOwnershipClaim.h>
#include <Messages/RequestInventorySnapshot.h>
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
#include <Messages/SubtitleRequest.h>
#include <Messages/NotifySubtitle.h>
#include <Messages/NotifyActorTeleport.h>

#include <World.h>
#include <Games/TES.h>

namespace
{
struct HomeProjectedActor
{
    GameId Cell,Reference;
};
struct ResidentDisplay
{
    uint32_t Ref{},Base{},Cell{},Revision{},Handle{};
};
std::map<uint32_t,ResidentDisplay> residentDisplays;
uint32_t residentSlot{};
uint32_t residentCell{};
Actor* DisplayActor(const ResidentDisplay& display) noexcept
{
    auto* actor=Cast<Actor>(TESForm::GetById(display.Ref));
    if (!actor || !actor->IsTemporary() || !actor->baseForm || actor->baseForm->formID!=display.Base ||
        !display.Handle || actor->GetHandle().handle.iBits!=display.Handle ||
        !actor->GetExtension() || !actor->GetExtension()->IsRemote() ||
        actor->GetExtension()->IsPlayer()) return nullptr;
    return actor;
}
void DropResidentDisplay(uint32_t source) noexcept
{
    auto it=residentDisplays.find(source);
    if (it==residentDisplays.end()) return;
    auto* actor=DisplayActor(it->second);
    residentDisplays.erase(it);
    if (actor) {actor->Disable();actor->Delete();}
}
bool LiveResident(World& world,uint32_t slot,const GameId& reference) noexcept
{
    for (auto entity:world.view<HomeProjectedActor,RemoteComponent>())
    {
        const auto& projected=world.get<HomeProjectedActor>(entity);
        if (projected.Cell.ModId==(HomeRegistry::ScopePrefix|slot) && projected.Reference==reference) return true;
    }
    return false;
}
TESObjectCELL* CurrentActorCell() noexcept
{
    auto* player=PlayerCharacter::Get();
    return player?player->GetParentCellEx():nullptr;
}
bool AcceptHomeSpawn(World& world,const GameId& incoming) noexcept
{
    const auto* cell=CurrentActorCell();
    if (!cell) return false;
    const bool projection=HomeInstance::ProjectionForm(cell->formID)||HomeInstance::NativeGuestCell(cell->formID);
    GameId current{};
    if (!world.GetModSystem().GetServerModId(cell->formID,current))
        return !projection && !HomeInstance::PrivateCell(cell->formID) && !HomeScope::Private(incoming.ModId);
    return HomeScope::SpawnAllowed(current,incoming,projection);
}
TESObjectCELL* ReplicaCell(World& world,const GameId& id,const glm::vec3& position) noexcept
{
    auto* playerCell=CurrentActorCell();
    if (!playerCell) return nullptr;
    auto* cell=Cast<TESObjectCELL>(TESForm::GetById(world.GetModSystem().GetGameId(id)));
    if (!playerCell->worldspace) return playerCell==cell && cell->IsAttached()?cell:nullptr;
    if (cell) return cell->worldspace==playerCell->worldspace && cell->IsAttached()?cell:nullptr;

    // Temporary exterior cells may have no canonical form. Resolve the
    // authoritative coordinates within the client's current worldspace.
    const auto coords=GridCellCoords::CalculateGridCellCoords(position.x,position.y);
    cell=ModManager::Get()->GetCellFromCoordinates(coords.X,coords.Y,playerCell->worldspace,false);
    return cell && cell->IsAttached()?cell:nullptr;
}
bool InHomeProjection() noexcept
{
    const auto* cell=CurrentActorCell();
    return cell && (HomeInstance::ProjectionForm(cell->formID)||HomeInstance::NativeGuestCell(cell->formID));
}
// Use a static base supplied by the owner, never the visitor's placed actor.
// Actor::Create marks the new reference remote and sets its skip-save flag.
Actor* CreateProjectedActor(World& world,const CharacterSpawnRequest& spawn) noexcept
{
    const auto& base=spawn.LeveledNpcPickId!=GameId{}?spawn.LeveledNpcPickId:spawn.BaseId;
    if (!base || HomeInstance::Tagged(base.ModId)) return nullptr;
    auto* npc=Cast<TESNPC>(TESForm::GetById(world.GetModSystem().GetGameId(base)));
    if (!npc || npc->IsTemporary()) return nullptr;
    // Do not delete the frozen representation until creation succeeds.
    Actor* actor=Actor::Create(npc);
    if (actor) DropResidentDisplay(world.GetModSystem().GetGameId(spawn.FormId));
    return actor;
}
}
void HomeResidentProjection::Clear() noexcept
{
    while (!residentDisplays.empty()) DropResidentDisplay(residentDisplays.begin()->first);
    residentSlot=0;residentCell=0;
}
bool HomeResidentProjection::Sync(World& world,TESObjectCELL& cell,uint32_t slot,const std::vector<Entry>& entries)
{
    if (!slot || (!HomeInstance::ProjectionForm(cell.formID)&&!HomeInstance::NativeGuestCell(cell.formID)) || !cell.IsAttached()) return false;
    if (residentSlot!=slot || residentCell!=cell.formID)
    {Clear();residentSlot=slot;residentCell=cell.formID;}
    std::set<uint32_t> seen;
    for (const auto& e:entries)
    {
        GameId reference{};
        if (!e.Source || !e.Base || !seen.insert(e.Source).second ||
            !world.GetModSystem().GetServerModId(e.Source,reference) ||
            !e.Record.Value.Valid()) return false;
        auto* npc=Cast<TESNPC>(TESForm::GetById(e.Base));
        if (!npc || npc->IsTemporary()) return false;
        const auto& s=e.Record.Value;
        // Live network state wins while it exists. Otherwise show the last
        // committed observation, never the visitor's original reference.
        if (LiveResident(world,slot,reference) || s.Hidden())
        {DropResidentDisplay(e.Source);continue;}
        auto it=residentDisplays.find(e.Source);
        auto* actor=it==residentDisplays.end()?nullptr:DisplayActor(it->second);
        if (actor && actor->GetParentCellEx()==&cell && it->second.Revision==e.Record.Revision) continue;
        if (actor && actor->GetParentCellEx()!=&cell)
        {DropResidentDisplay(e.Source);actor=nullptr;}
        if (!actor)
        {
            DropResidentDisplay(e.Source);
            actor=Actor::Create(npc);
            if (!actor) return false;
            if (!actor->IsTemporary() || !actor->GetExtension() ||
                !actor->GetExtension()->IsRemote() || actor->GetExtension()->IsPlayer()) return false;
            const auto handle=actor->GetHandle().handle.iBits;
            if (!handle || actor->baseForm!=npc || actor->scale!=s.Scale)
            {actor->Disable();actor->Delete();return false;}
            residentDisplays.emplace(e.Source,ResidentDisplay{actor->formID,e.Base,cell.formID,0,handle});
        }
        if (actor->baseForm!=npc || actor->scale!=s.Scale)
        {DropResidentDisplay(e.Source);return false;}
        const auto v=[&](size_t n){return std::bit_cast<float>(s.Transform[n]);};
        actor->SetRotation(v(3),v(4),v(5));
        actor->MoveTo(&cell,glm::vec3{v(0),v(1),v(2)});
        if (actor->GetParentCellEx()!=&cell) {DropResidentDisplay(e.Source);return false;}
        const bool dead=(s.Flags&2u)!=0;
        if (actor->IsDead()!=dead)
        {
            if (dead) actor->Kill();
            else actor->RestoreRemoteLife();
        }
        if (actor->IsDead()!=dead) {DropResidentDisplay(e.Source);return false;}
        residentDisplays.at(e.Source).Revision=e.Record.Revision;
    }
    for (auto it=residentDisplays.begin();it!=residentDisplays.end();)
    {
        const auto source=it++->first;
        if (!seen.count(source)) DropResidentDisplay(source);
    }
    return true;
}

CharacterService::CharacterService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
    , m_transport(aTransport)
{
    m_referenceAddedConnection = m_dispatcher.sink<ActorAddedEvent>().connect<&CharacterService::OnActorAdded>(this);
    m_referenceRemovedConnection = m_dispatcher.sink<ActorRemovedEvent>().connect<&CharacterService::OnActorRemoved>(this);

    m_updateConnection = m_dispatcher.sink<UpdateEvent>().connect<&CharacterService::OnUpdate>(this);
    m_actionConnection = m_dispatcher.sink<ActionEvent>().connect<&CharacterService::OnActionEvent>(this);

    m_connectedConnection = m_dispatcher.sink<ConnectedEvent>().connect<&CharacterService::OnConnected>(this);
    m_disconnectedConnection = m_dispatcher.sink<DisconnectedEvent>().connect<&CharacterService::OnDisconnected>(this);

    m_assignCharacterConnection = m_dispatcher.sink<AssignCharacterResponse>().connect<&CharacterService::OnAssignCharacter>(this);
    m_characterSpawnConnection = m_dispatcher.sink<CharacterSpawnRequest>().connect<&CharacterService::OnCharacterSpawn>(this);
    m_referenceMovementSnapshotConnection = m_dispatcher.sink<ServerReferencesMoveRequest>().connect<&CharacterService::OnReferencesMoveRequest>(this);
    m_actionEventsConnection = m_dispatcher.sink<NotifyActionEvents>().connect<&CharacterService::OnNotifyActionEvents>(this);
    m_factionsConnection = m_dispatcher.sink<NotifyFactionsChanges>().connect<&CharacterService::OnFactionsChanges>(this);
    m_ownershipTransferConnection = m_dispatcher.sink<NotifyOwnershipTransfer>().connect<&CharacterService::OnOwnershipTransfer>(this);
    m_removeCharacterConnection = m_dispatcher.sink<NotifyRemoveCharacter>().connect<&CharacterService::OnRemoveCharacter>(this);

    m_mountConnection = m_dispatcher.sink<MountEvent>().connect<&CharacterService::OnMountEvent>(this);
    m_notifyMountConnection = m_dispatcher.sink<NotifyMount>().connect<&CharacterService::OnNotifyMount>(this);

    m_initPackageConnection = m_dispatcher.sink<InitPackageEvent>().connect<&CharacterService::OnInitPackageEvent>(this);
    m_newPackageConnection = m_dispatcher.sink<NotifyNewPackage>().connect<&CharacterService::OnNotifyNewPackage>(this);

    m_notifyRespawnConnection = m_dispatcher.sink<NotifyRespawn>().connect<&CharacterService::OnNotifyRespawn>(this);
    m_beastFormChangeConnection = m_dispatcher.sink<BeastFormChangeEvent>().connect<&CharacterService::OnBeastFormChange>(this);

    m_addExperienceEventConnection = m_dispatcher.sink<AddExperienceEvent>().connect<&CharacterService::OnAddExperienceEvent>(this);
    m_syncExperienceConnection = m_dispatcher.sink<NotifySyncExperience>().connect<&CharacterService::OnNotifySyncExperience>(this);

    m_dialogueEventConnection = m_dispatcher.sink<DialogueEvent>().connect<&CharacterService::OnDialogueEvent>(this);
    m_dialogueSyncConnection = m_dispatcher.sink<NotifyDialogue>().connect<&CharacterService::OnNotifyDialogue>(this);

    m_subtitleEventConnection = m_dispatcher.sink<SubtitleEvent>().connect<&CharacterService::OnSubtitleEvent>(this);
    m_subtitleSyncConnection = m_dispatcher.sink<NotifySubtitle>().connect<&CharacterService::OnNotifySubtitle>(this);

    m_actorTeleportConnection = m_dispatcher.sink<NotifyActorTeleport>().connect<&CharacterService::OnNotifyActorTeleport>(this);

    m_partyJoinedConnection = aDispatcher.sink<PartyJoinedEvent>().connect<&CharacterService::OnPartyJoinedEvent>(this);
}

void CharacterService::DeleteRemoteEntityComponents(entt::entity aEntity) const noexcept
{
    m_world.remove<FaceGenComponent, InterpolationComponent, RemoteAnimationComponent, RemoteComponent, CacheComponent, WaitingFor3D, PlayerComponent, HomeProjectedActor>(aEntity);
}

void CharacterService::DeclineOwnership(const uint32_t aServerId, const uint32_t aOwnershipEpoch) const noexcept
{
    RequestOwnershipTransfer request{};
    request.ServerId = aServerId;
    request.OwnershipEpoch = aOwnershipEpoch;
    request.Reason = OwnershipReleaseReason::DeclineGrant;
    m_transport.Send(request);
}

void CharacterService::ReconcileActorData(
    const entt::entity aEntity, Actor* apActor, const uint32_t aOwnershipEpoch, const ActorData& acActorData, const bool aApplyInventory, const bool aIsLocalOwner) noexcept
{
    auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(aEntity);
    if (pWaitingFor3D)
    {
        pWaitingFor3D->PendingDeathState.reset();
        pWaitingFor3D->SpawnRequest.InitialActorValues = acActorData.InitialActorValues;
        pWaitingFor3D->SpawnRequest.InventoryContent = acActorData.InitialInventory;
        pWaitingFor3D->SpawnRequest.IsDead = acActorData.IsDead;
        pWaitingFor3D->SpawnRequest.IsWeaponDrawn = acActorData.IsWeaponDrawn;
        pWaitingFor3D->SpawnRequest.OwnershipEpoch = aOwnershipEpoch;
        // The server's inventory already contains them
        pWaitingFor3D->PendingEquipmentChanges.clear();
    }

    if (!apActor)
        return;

    apActor->SetActorValues(acActorData.InitialActorValues);

    if (aApplyInventory)
    {
        const Inventory currentInventory = apActor->GetActorInventory();
        if (currentInventory.Entries != acActorData.InitialInventory.Entries || currentInventory.CurrentMagicEquipment != acActorData.InitialInventory.CurrentMagicEquipment)
            apActor->SetActorInventory(acActorData.InitialInventory);
    }

    if ((aIsLocalOwner || !pWaitingFor3D) && apActor->IsDead() != acActorData.IsDead)
    {
        if (acActorData.IsDead)
        {
            spdlog::info("Killing actor {:X} to match server state, local owner: {}", apActor->formID, aIsLocalOwner);
            apActor->Kill();
        }
        // Respawn resets the reference, which re-rolls leveled actors and reloads their 3D. The owner would
        // rediscover it as a new actor, so keep the local death and let the death state sync report it.
        else if (aIsLocalOwner && !OverlayService::NonlethalOpponent(apActor->formID))
            spdlog::warn("Keeping actor {:X} dead although the server has it alive", apActor->formID);
        else
        {
            spdlog::info("Respawning actor {:X} to match server state", apActor->formID);
            apActor->RestoreRemoteLife();
        }
    }

    if (aIsLocalOwner)
    {
        // A remote draw correction may still be queued when an ownership grant arrives.
        m_weaponDrawUpdates.erase(apActor->formID);

        if (apActor->actorState.IsWeaponDrawn() != acActorData.IsWeaponDrawn)
            apActor->SetWeaponDrawnEx(acActorData.IsWeaponDrawn);
    }
    else
        m_weaponDrawUpdates[apActor->formID] = {acActorData.IsWeaponDrawn};
}

bool CharacterService::RequestOwnership(const uint32_t aFormId, const uint32_t aServerId, const entt::entity aEntity) const noexcept
{
    Actor* pActor = Cast<Actor>(TESForm::GetById(aFormId));
    if (!pActor)
    {
        spdlog::warn("Cannot request ownership of actor {:X} because its form {:X} is unavailable", aServerId, aFormId);
        return false;
    }

    ActorExtension* pExtension = pActor->GetExtension();
    if (pExtension->IsRemotePlayer())
    {
        spdlog::warn("Cannot request ownership of remote player actor {:X}", aServerId);
        return false;
    }

    if (pActor->IsPlayerSummon())
    {
        spdlog::warn("Cannot request ownership of remote player summon {:X}", aServerId);
        return false;
    }

    const auto* pRemoteComponent = m_world.try_get<RemoteComponent>(aEntity);
    if (!pRemoteComponent || pRemoteComponent->Id != aServerId || pRemoteComponent->OwnershipEpoch == 0)
        return false;

    RequestOwnershipClaim request;
    request.ServerId = aServerId;
    request.ExpectedOwnershipEpoch = pRemoteComponent->OwnershipEpoch;

    if (!m_transport.Send(request))
        return false;

    return true;
}

void CharacterService::DeleteTempActor(const uint32_t aFormId) noexcept
{
    Actor* pActor = Cast<Actor>(TESForm::GetById(aFormId));
    if (pActor && ((pActor->formID & 0xFF000000) == 0xFF000000))
    {
        pActor->Delete();
        spdlog::info("\tDeleted actor {:X}", aFormId);
    }
}

void CharacterService::OnActorAdded(const ActorAddedEvent& acEvent) noexcept
{
    Actor* pActor = Cast<Actor>(TESForm::GetById(acEvent.FormId));

    if (acEvent.FormId == 0x14)
    {
        pActor->GetExtension()->SetPlayer(true);
    }

    entt::entity entity;

    const auto view = m_world.view<RemoteComponent>();
    const auto it = std::find_if(
        std::begin(view), std::end(view),
        [&acEvent, view](entt::entity entity)
        {
            auto& remoteComponent = view.get<RemoteComponent>(entity);
            return remoteComponent.CachedRefId == acEvent.FormId;
        });

    if (it != std::end(view))
    {
        Actor* pActor = Cast<Actor>(TESForm::GetById(acEvent.FormId));
        pActor->GetExtension()->SetRemote(true);

        entity = *it;
    }
    else
        entity = m_world.create();

    m_world.emplace_or_replace<FormIdComponent>(entity, acEvent.FormId);
    m_world.emplace_or_replace<EarlyAnimationBufferComponent>(entity);

    ProcessNewEntity(entity);
}

void CharacterService::OnActorRemoved(const ActorRemovedEvent& acEvent) noexcept
{
    if (auto* pActor = Cast<Actor>(TESForm::GetById(acEvent.FormId)))
        pActor->GetExtension()->Reconciliation = ActorExtension::ReconciliationStage::None;

    m_pendingLeveledConforms.erase(acEvent.FormId);

    auto view = m_world.view<FormIdComponent>();
    const auto entityIt = std::find_if(view.begin(), view.end(), [view, formId = acEvent.FormId](auto aEntity) { return view.get<FormIdComponent>(aEntity).Id == formId; });

    if (entityIt == view.end())
    {
        spdlog::error("Actor to remove not found in form ids map {:X}", acEvent.FormId);
        return;
    }

    const auto cId = *entityIt;

    auto& formIdComponent = view.get<FormIdComponent>(cId);
    CancelServerAssignment(*entityIt, formIdComponent.Id);

    m_world.remove<EarlyAnimationBufferComponent>(cId);

    if (m_world.all_of<FormIdComponent>(cId))
        m_world.remove<FormIdComponent>(cId);

    if (m_world.orphan(cId))
        m_world.destroy(cId);

    spdlog::info("Actor removed, form id: {:X}", acEvent.FormId);
}

void CharacterService::OnUpdate(const UpdateEvent& acUpdateEvent) noexcept
{
    RunSpawnUpdates();
    RunLocalUpdates();
    RunFactionsUpdates();
    RunRemoteUpdates();
    RunExperienceUpdates();
    ApplyCachedWeaponDraws(acUpdateEvent);
    ProcessLeveledConforms();
}

void CharacterService::OnConnected(const ConnectedEvent& acConnectedEvent) const noexcept
{
    // Go through all the forms that were previously detected
    auto view = m_world.view<FormIdComponent>(entt::exclude<ObjectComponent>);
    Vector<entt::entity> entities(view.begin(), view.end());

    for (auto entity : entities)
    {
        auto& formIdComponent = m_world.get<FormIdComponent>(entity);
        // Delete all temporary actors on connect
        if (formIdComponent.Id > 0xFF000000)
        {
            Actor* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
            if (pActor)
                pActor->Delete();

            continue;
        }

        ProcessNewEntity(entity);
    }
}

void CharacterService::OnDisconnected(const DisconnectedEvent& acDisconnectedEvent) const noexcept
{
    m_pendingCellSpawns.clear();
    m_replicaRequests.clear();
    HomeResidentProjection::Clear();
    Vector<uint32_t> projected;
    for (auto entity:m_world.view<HomeProjectedActor,RemoteComponent>())
        projected.push_back(m_world.get<RemoteComponent>(entity).Id);
    for (auto id:projected)
    {
        NotifyRemoveCharacter remove{};remove.ServerId=id;OnRemoveCharacter(remove);
    }
    auto remoteView = m_world.view<FormIdComponent, RemoteComponent>();
    for (auto entity : remoteView)
    {
        auto& formIdComponent = remoteView.get<FormIdComponent>(entity);

        auto pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
        if (!pActor)
            continue;

        if (pActor->GetExtension()->IsRemotePlayer())
            pActor->Delete();
        else
            pActor->GetExtension()->SetRemote(false);
    }

    m_world.clear<WaitingForAssignmentComponent, LocalComponent, RemoteComponent>();

    for (const auto& [formId, pickFormId] : m_pendingLeveledConforms)
    {
        if (auto* pActor = Cast<Actor>(TESForm::GetById(formId)))
        {
            auto& stage = pActor->GetExtension()->Reconciliation;
            // Don't leave the actor disabled if we disconnect before re-enabling it.
            if (stage == ActorExtension::ReconciliationStage::WaitingForDisable && !pActor->IsDeleted())
                pActor->EnableImpl();

            stage = ActorExtension::ReconciliationStage::None;
        }
    }

    m_pendingLeveledConforms.clear();
}

void CharacterService::OnAssignCharacter(const AssignCharacterResponse& acMessage) noexcept
{
    spdlog::info("Received for cookie {:X}, server id {:X}", acMessage.Cookie, acMessage.ServerId);

    auto view = m_world.view<WaitingForAssignmentComponent>();
    const auto itor = std::find_if(std::begin(view), std::end(view), [view, cookie = acMessage.Cookie](auto entity) { return view.get<WaitingForAssignmentComponent>(entity).Cookie == cookie; });

    if (itor == std::end(view))
    {
        spdlog::warn("Never found requested cookie: {}", acMessage.Cookie);
        return;
    }

    const auto cEntity = *itor;
    const bool isCancelled = view.get<WaitingForAssignmentComponent>(cEntity).Cancelled;

    m_world.remove<WaitingForAssignmentComponent>(cEntity);
#if (!IS_MASTER)
    m_world.remove<ReplayedActionsDebugComponent>(cEntity);
#endif

    if (isCancelled)
    {
        if (acMessage.Owner)
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);

        if (m_world.valid(cEntity))
            m_world.destroy(cEntity);

        return;
    }

    if (acMessage.OwnershipEpoch == 0)
    {
        spdlog::warn("Ignored assignment for actor {:X} because the server returned an invalid ownership epoch", acMessage.ServerId);
        return;
    }

    const auto formIdComponent = m_world.try_get<FormIdComponent>(cEntity);
    if (!formIdComponent)
    {
        if (acMessage.Owner)
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);

        if (m_world.valid(cEntity))
            m_world.destroy(cEntity);

        spdlog::warn("Discarded assignment for actor {:X} because the local entity no longer has a form", acMessage.ServerId);
        return;
    }

    Actor* pActor = Cast<Actor>(TESForm::GetById(formIdComponent->Id));
    if (!pActor)
    {
        if (acMessage.Owner)
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);

        spdlog::warn("Discarded assignment for actor {:X} because form {:X} is unavailable", acMessage.ServerId, formIdComponent->Id);
        m_world.destroy(cEntity);
        return;
    }

    // TODO: how could this possibly trigger?
    // it's kinda interfering with my WaitingFor3D code
    if (acMessage.PlayerId != 0)
        m_world.emplace_or_replace<PlayerComponent>(cEntity, acMessage.PlayerId);

    ActorData actorData{};
    actorData.InitialActorValues = acMessage.AllActorValues;
    actorData.InitialInventory = acMessage.CurrentInventory;
    actorData.IsDead = acMessage.IsDead;
    actorData.IsWeaponDrawn = acMessage.IsWeaponDrawn;

    if (acMessage.Owner)
    {
        spdlog::info("Received local actor, form id: {:X}", pActor->formID);

        // We are the authority, and the server's data is only an echo of our own request snapshot, which can already be stale.
        // Applying it would e.g. Respawn() (Resurrect + Reset) an actor that was killed while the request was in flight,
        // which re-rolls leveled temporary actors, removes them, and makes them get rediscovered as new entities endlessly.
        // Any local change since the request (e.g. death) is picked up by the usual LocalComponent diffing instead.
        if (pActor->IsDead() != acMessage.IsDead)
            spdlog::info("Local actor {:X} death state changed while its assignment was in flight (server: {}, local: {}), keeping local state", pActor->formID, acMessage.IsDead, pActor->IsDead());

        m_weaponDrawUpdates.erase(pActor->formID);

        auto& localAnimationComponent = m_world.emplace_or_replace<LocalAnimationComponent>(cEntity);

        if (auto* pEarlyAnimComponent = m_world.try_get<EarlyAnimationBufferComponent>(cEntity))
        {
            for (const auto& action : pEarlyAnimComponent->Actions)
            {
                localAnimationComponent.Append(action);
            }
        }
        m_world.remove<EarlyAnimationBufferComponent>(cEntity);

        auto& localComponent = m_world.emplace_or_replace<LocalComponent>(cEntity, acMessage.ServerId, acMessage.OwnershipEpoch);
        localComponent.IsDead = acMessage.IsDead;
        localComponent.IsWeaponDrawn = acMessage.IsWeaponDrawn;
        pActor->GetExtension()->SetRemote(false);

        // The hooks can't send inventory changes without a LocalComponent, so anything that changed while the request was
        // in flight (e.g. the outfit being equipped as the actor loads) is missing on the server. Send the whole inventory.
        const Inventory currentInventory = pActor->GetActorInventory();
        if (currentInventory.Entries != acMessage.CurrentInventory.Entries || currentInventory.CurrentMagicEquipment != acMessage.CurrentInventory.CurrentMagicEquipment)
        {
            spdlog::info("Inventory of local actor {:X} changed while its assignment was in flight, sending it to the server", pActor->formID);

            RequestInventorySnapshot request{};
            request.ServerId = acMessage.ServerId;
            request.OwnershipEpoch = acMessage.OwnershipEpoch;
            request.CurrentInventory = currentInventory;
            m_transport.Send(request);
        }
    }
    else
    {
        spdlog::info("Received remote actor, form id: {:X}, isweapondrawn: {}", pActor->formID, acMessage.IsWeaponDrawn);

        m_world.emplace_or_replace<RemoteComponent>(cEntity, acMessage.ServerId, formIdComponent->Id, acMessage.OwnershipEpoch);

        pActor->GetExtension()->SetRemote(true);

        m_world.remove<EarlyAnimationBufferComponent>(cEntity);
        InterpolationSystem::Setup(m_world, cEntity);
        AnimationSystem::Setup(m_world, cEntity);
        AnimationSystem::AddActionsForReplay(m_world.get<RemoteAnimationComponent>(cEntity), acMessage.ActionsToReplay);

#if (!IS_MASTER)
        m_world.emplace_or_replace<ReplayedActionsDebugComponent>(cEntity, acMessage.ActionsToReplay);
#endif

        ApplyFactionSnapshot(cEntity, pActor, acMessage.FactionsContent);
        ReconcileActorData(cEntity, pActor, acMessage.OwnershipEpoch, actorData, true, false);

        MoveActor(pActor, acMessage.WorldSpaceId, acMessage.CellId, acMessage.Position);

        // The owner's leveled pick rides the assignment response for actors we discovered ourselves
        ApplyLeveledNpcPick(pActor, acMessage.LeveledNpcPickId);
    }
}

void CharacterService::OnCharacterSpawn(const CharacterSpawnRequest& acMessage) const noexcept
{
    // Legacy home routing remains intact; campaign scopes also match the root.
    if (!acMessage.IsPlayer && HomeInstance::Foreign(acMessage.CellId.ModId)) return;
    if (!AcceptHomeSpawn(m_world,acMessage.CellId)) return;
    const bool projectedNpc=!acMessage.IsPlayer && InHomeProjection();
    if (projectedNpc&&HomeInstance::NativeGuestActive()&&
        !HomeInstance::NativeGuestResident(m_world.GetModSystem().GetGameId(acMessage.FormId),
            m_world.GetModSystem().GetGameId(acMessage.LeveledNpcPickId!=GameId{}?acMessage.LeveledNpcPickId:acMessage.BaseId))) return;
    if (acMessage.OwnershipEpoch == 0)
    {
        spdlog::warn("Ignored spawn for actor {:X} because the ownership epoch is invalid", acMessage.ServerId);
        return;
    }

    auto* spawnCell=ReplicaCell(m_world,acMessage.CellId,acMessage.Position);
    if (!spawnCell)
    {
        m_pendingCellSpawns.insert_or_assign(acMessage.ServerId,PendingCellSpawn{acMessage,m_world.GetTick()+5000});
        return;
    }
    m_pendingCellSpawns.erase(acMessage.ServerId);

    auto remoteView = m_world.view<RemoteComponent>();
    const auto remoteItor = std::find_if(std::begin(remoteView), std::end(remoteView), [remoteView, Id = acMessage.ServerId](auto entity) { return remoteView.get<RemoteComponent>(entity).Id == Id; });

    if (remoteItor != std::end(remoteView))
    {
        const auto* projected=m_world.try_get<HomeProjectedActor>(*remoteItor);
        if (projectedNpc != (projected!=nullptr) || (projected && projected->Cell!=acMessage.CellId)) return;
        auto& remoteComponent = remoteView.get<RemoteComponent>(*remoteItor);
        if (acMessage.OwnershipEpoch <= remoteComponent.OwnershipEpoch)
        {
            spdlog::warn("Character with remote id {:X} is already spawned.", acMessage.ServerId);
            return;
        }

        // A transfer was missed, so the updates relayed since then were dropped as stale. Catch up from the spawn state.
        spdlog::info("Adopting ownership epoch {} for spawned actor {:X}, the transfer from epoch {} was missed", acMessage.OwnershipEpoch, acMessage.ServerId, remoteComponent.OwnershipEpoch);
        remoteComponent.OwnershipEpoch = acMessage.OwnershipEpoch;

        const auto* pForm = m_world.try_get<FormIdComponent>(*remoteItor);
        Actor* pRemoteActor = pForm ? Cast<Actor>(TESForm::GetById(pForm->Id)) : nullptr;
        ApplyFactionSnapshot(*remoteItor, pRemoteActor, acMessage.FactionsContent);
        InventoryService::ApplyRemoteInventory(m_world, *remoteItor, acMessage.InventoryContent);

        if (auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(*remoteItor))
        {
            pWaitingFor3D->PendingDeathState.reset();
            pWaitingFor3D->SpawnRequest.InitialActorValues = acMessage.InitialActorValues;
            pWaitingFor3D->SpawnRequest.IsDead = acMessage.IsDead;
            pWaitingFor3D->SpawnRequest.OwnershipEpoch = acMessage.OwnershipEpoch;
        }
        else if (const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(*remoteItor))
        {
            if (Actor* pActor = Cast<Actor>(TESForm::GetById(pFormIdComponent->Id)))
            {
                pActor->SetActorValues(acMessage.InitialActorValues);
                if (!acMessage.IsPlayer && pActor->IsDead() != acMessage.IsDead)
                    acMessage.IsDead ? pActor->Kill() : pActor->RestoreRemoteLife();
            }
        }

        return;
    }

    Actor* pActor = nullptr;

    std::optional<entt::entity> entity;

    // A placed resident in another player's home must be a separate reference.
    if (projectedNpc && acMessage.FormId!=GameId{})
    {
        if (LiveResident(m_world,acMessage.CellId.ModId&0xFFFFu,acMessage.FormId)) return;
        pActor=CreateProjectedActor(m_world,acMessage);
        if (!pActor) return;
        entity=m_world.create();
    }
    else if (acMessage.FormId == GameId{})
    {
        TESNPC* pNpc = nullptr;

        entity = m_world.create();

        if (acMessage.BaseId != GameId{})
        {
            // Prefer the owner's resolved leveled pick over the lossy template base
            if (acMessage.LeveledNpcPickId != GameId{})
                pNpc = Cast<TESNPC>(TESForm::GetById(m_world.GetModSystem().GetGameId(acMessage.LeveledNpcPickId)));

            if (!pNpc)
                pNpc = Cast<TESNPC>(TESForm::GetById(m_world.GetModSystem().GetGameId(acMessage.BaseId)));

            if (!pNpc)
            {
                spdlog::error("Failed to retrieve NPC, it will not be spawned, possibly missing mod, base: {:X}:{:X}, form: {:X}:{:X}", acMessage.BaseId.BaseId, acMessage.BaseId.ModId, acMessage.FormId.BaseId, acMessage.FormId.ModId);
                return;
            }

            if (!projectedNpc) pNpc->Deserialize(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
        }
        else
        {
            // Players and npcs with temporary ref ids and base ids (usually random events)
            pNpc = TESNPC::Create(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
            FaceGenSystem::Setup(m_world, *entity, acMessage.FaceTints);
        }

        pActor = Actor::Create(pNpc);
    }
    else
    {
        const uint32_t cActorId = World::Get().GetModSystem().GetGameId(acMessage.FormId);

        auto waitingView = m_world.view<FormIdComponent, WaitingForAssignmentComponent>();
        const auto waitingItor = std::find_if(std::begin(waitingView), std::end(waitingView), [waitingView, cActorId](auto entity) { return waitingView.get<FormIdComponent>(entity).Id == cActorId; });

        if (waitingItor != std::end(waitingView))
        {
            spdlog::info("Character with form id {:X} already has a spawn request in progress.", cActorId);
            return;
        }

        auto* const pForm = TESForm::GetById(cActorId);
        pActor = Cast<Actor>(pForm);

        if (!pActor)
        {
            spdlog::error("Failed to retrieve Actor {:X}, it will not be spawned, possibly missing mod", cActorId);
            spdlog::error("\tForm : {:X}", pForm ? pForm->formID : 0);
            return;
        }

        const auto* actorCell=pActor->GetParentCellEx();
        if ((actorCell && (HomeInstance::ProjectionForm(actorCell->formID)||HomeInstance::NativeGuestCell(actorCell->formID))) ||
            (HomeScope::Private(acMessage.CellId.ModId) && actorCell!=CurrentActorCell()) ||
            (actorCell && HomeInstance::PrivateCell(actorCell->formID) && !HomeInstance::Tagged(acMessage.CellId.ModId))) return;
        // Moving an uninitialized reference crashes (e.g. null race); discovery will request its assignment once it loads
        if (pActor->IsStillLoading())
        {
            spdlog::info("Skipped spawn for actor {:X} because it is still loading, server id: {:X}", cActorId, acMessage.ServerId);
            return;
        }

        const auto view = m_world.view<FormIdComponent>();
        const auto itor = std::find_if(std::begin(view), std::end(view), [cActorId, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == cActorId; });

        if (itor != std::end(view))
            entity = *itor;
        else
            entity = m_world.create();
    }

    if (!pActor)
    {
        spdlog::error("Actor object {:X} could not be created.", acMessage.ServerId);
        return;
    }
    if (projectedNpc)
    {
        if (!pActor->IsTemporary()) return;
        m_world.emplace_or_replace<HomeProjectedActor>(*entity,HomeProjectedActor{acMessage.CellId,acMessage.FormId});
    }

    spdlog::info("CharacterSpawnRequest, server id: {:X}, form id: {:X}, dead: {}", acMessage.ServerId, pActor->formID, acMessage.IsDead);

    // Pending reconciliation re-enables the actor after applying the owner's pick.
    if (pActor->IsDisabled() && pActor->GetExtension()->Reconciliation != ActorExtension::ReconciliationStage::WaitingForDisable)
    {
        spdlog::warn("Disabled actor is being re-enabled: {:X}", pActor->formID);
        pActor->EnableImpl();
    }

    pActor->GetExtension()->SetRemote(true);

    pActor->rotation.x = acMessage.Rotation.x;
    pActor->rotation.z = acMessage.Rotation.y;
    pActor->MoveTo(spawnCell, acMessage.Position);
    pActor->SetActorValues(acMessage.InitialActorValues);

    pActor->GetExtension()->SetPlayer(acMessage.IsPlayer);
    if (acMessage.IsPlayer)
    {
        if (!acMessage.IsDead && !m_world.ctx().at<PlayerService>().IsFallenPeer(acMessage.PlayerId))
            pActor->GetExtension()->Pose.Observe(ReplicaPose::Standing,m_world.GetTick());
        pActor->SetIgnoreFriendlyHit(true);
        pActor->SetPlayerRespawnMode();
        m_world.emplace_or_replace<PlayerComponent>(*entity, acMessage.PlayerId);
    }

    if (pActor->IsDead() != acMessage.IsDead)
        acMessage.IsDead ? pActor->Kill() : pActor->RestoreRemoteLife();

    spdlog::info("Spawn Request Is summon {}", acMessage.IsPlayerSummon);

    if (acMessage.IsPlayerSummon)
    {
        // Prevents remote summons agroing other players.
        pActor->SetCommandingActor(PlayerCharacter::Get()->GetHandle());
    }

    // Static references arrive with their own locally rolled leveled pick; conform to the owner's.
    if (!projectedNpc && acMessage.FormId != GameId{})
        ApplyLeveledNpcPick(pActor, acMessage.LeveledNpcPickId);

    m_world.emplace_or_replace<RemoteComponent>(*entity, acMessage.ServerId, pActor->formID, acMessage.OwnershipEpoch);

    auto& interpolationComponent = InterpolationSystem::Setup(m_world, *entity);
    interpolationComponent.Position = acMessage.Position;

    AnimationSystem::Setup(m_world, *entity);

    m_world.emplace_or_replace<WaitingFor3D>(*entity, acMessage);

    auto& remoteAnimationComponent = m_world.get<RemoteAnimationComponent>(*entity);

    AnimationSystem::AddActionsForReplay(remoteAnimationComponent, acMessage.ActionsToReplay);

#if (!IS_MASTER)
    m_world.emplace_or_replace<ReplayedActionsDebugComponent>(*entity, acMessage.ActionsToReplay);
#endif
}

void CharacterService::OnReferencesMoveRequest(const ServerReferencesMoveRequest& acMessage) const noexcept
{
    // When it came off the network, not when this frame got to it. Otherwise a long frame on our side would look like
    // network jitter and make every remote actor play further behind for seconds.
    const double cArrivalTime = m_transport.GetMessageReceiveTime();

    auto view = m_world.view<RemoteComponent, InterpolationComponent>();

    for (const auto& [serverId, movement] : acMessage.Updates)
    {
        if (!AcceptHomeSpawn(m_world,movement.CellId)) continue;
        auto itor = std::find_if(std::begin(view), std::end(view), [serverId = serverId, view](entt::entity entity) { return view.get<RemoteComponent>(entity).Id == serverId; });

        if (itor == std::end(view))
        {
            // Dropping the native reference on a grid change is allowed.
            // Movement for a missing replica must be able to recover it even
            // when neither player crosses another cell boundary.
            const auto actor=Utils::FindEntityByServerId(serverId);
            if (movement.OwnershipEpoch && (!actor || !m_world.all_of<LocalComponent>(*actor)) &&
                !m_pendingCellSpawns.contains(serverId) && !m_replicaRequests.contains(serverId) &&
                m_replicaRequests.size()<256 && ReplicaCell(m_world,movement.CellId,movement.Position))
            {
                RequestOwnershipClaim request{};
                request.ServerId=serverId;
                request.ExpectedOwnershipEpoch=RequestOwnershipClaim::ReplicaOnly;
                if (m_transport.Send(request))
                    m_replicaRequests.emplace(serverId,m_world.GetTick()+1000);
            }
            continue;
        }

        auto& interpolationComponent = view.get<InterpolationComponent>(*itor);

        InterpolationComponent::TimePoint point;
        auto& remote = view.get<RemoteComponent>(*itor);
        if (!movement.OwnershipEpoch||remote.OwnershipEpoch!=movement.OwnershipEpoch) continue;
        if (movement.CombatMode && movement.CombatEpoch == remote.OwnershipEpoch && acMessage.Tick > remote.LastCombatTick)
        {
            remote.LastCombatTick = acMessage.Tick;
            const auto* ref = m_world.try_get<FormIdComponent>(*itor);
            if (ref && !m_world.try_get<PlayerComponent>(*itor) && m_world.GetPartyService().IsInParty())
            {
                if (movement.CombatMode == 2 && remote.CombatMode != 2) OverlayService::ObservePartyCombat(ref->Id);
                if (movement.CombatMode == 1 && remote.CombatMode == 2)
                    OverlayService::BeginCombatSettlement(ref->Id);
                if (movement.CombatMode != 1 && remote.CombatMode == 1)
                    OverlayService::CancelCombatSettlement(ref->Id);
            }
            // Targetless combat during surrender is still part of the previous encounter.
            if (movement.CombatMode != 3 || remote.CombatMode != 2)
                remote.CombatMode = movement.CombatMode;
        }
        if (auto* waiting=m_world.try_get<WaitingFor3D>(*itor);
            waiting && (interpolationComponent.TimePoints.empty() ||
                acMessage.Tick>=interpolationComponent.TimePoints.back().Tick))
            waiting->SpawnRequest.CellId=movement.CellId;
        point.Tick = acMessage.Tick;
        point.Position = movement.Position;
        point.Rotation = {movement.Rotation.x, 0.f, movement.Rotation.y};
        point.Variables = movement.Variables;
        point.Direction = movement.Direction;
        point.HasLookAt = movement.HasLookAt;
        point.LookOffset = movement.LookOffset;

        InterpolationSystem::AddPoint(interpolationComponent, std::move(point), cArrivalTime);
    }
}

void CharacterService::OnNotifyActionEvents(const NotifyActionEvents& acMessage) const noexcept
{
    auto view = m_world.view<RemoteComponent, RemoteAnimationComponent>();

    for (const auto& [serverId, actions] : acMessage.Actions)
    {
        auto itor = std::find_if(std::begin(view), std::end(view), [serverId = serverId, view](entt::entity entity) { return view.get<RemoteComponent>(entity).Id == serverId; });

        if (itor == std::end(view))
            continue;

        auto& animationComponent = view.get<RemoteAnimationComponent>(*itor);

        // Played once the actor's playback clock reaches their tick, in step with its movement
        for (const auto& action : actions)
        {
            animationComponent.TimePoints.push_back(action);
        }
    }
}

void CharacterService::OnActionEvent(const ActionEvent& acActionEvent) const noexcept
{
    auto view = m_world.view<LocalAnimationComponent, FormIdComponent>();
    const auto itor = std::find_if(std::begin(view), std::end(view), [id = acActionEvent.ActorId, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (itor != std::end(view))
    {
        auto& localComponent = view.get<LocalAnimationComponent>(*itor);

        localComponent.Append(acActionEvent);
    }
    else if (m_transport.IsOnline())
    {
        // A `LocalAnimationComponent` is not attached yet, but the actor already exists and is running animations

        auto view = m_world.view<FormIdComponent, EarlyAnimationBufferComponent>();
        const auto itor = std::find_if(std::begin(view), std::end(view), [id = acActionEvent.ActorId, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == id; });

        if (itor != std::end(view))
        {
            view.get<EarlyAnimationBufferComponent>(*itor).Actions.push_back(acActionEvent);
        }
    }
}

void CharacterService::ApplyFactionSnapshot(const entt::entity aEntity, Actor* apActor, const Factions& acFactions) const noexcept
{
    if (auto* pWaiting = m_world.try_get<WaitingFor3D>(aEntity))
        pWaiting->SpawnRequest.FactionsContent = acFactions;

    if (!apActor)
        return;

    apActor->SetFactions(acFactions);

    if (auto* pCache = m_world.try_get<CacheComponent>(aEntity))
        pCache->FactionsContent = acFactions;
}

void CharacterService::OnFactionsChanges(const NotifyFactionsChanges& acEvent) const noexcept
{
    for (const auto& [id, factions] : acEvent.Changes)
    {
        // A delta cannot reconstruct a missed ownership transfer. The full snapshot
        // for a new epoch arrives on the reliable assignment/transfer path.
        const auto entity = Utils::FindEntityByServerId(id);
        const auto* pRemote = entity ? m_world.try_get<RemoteComponent>(*entity) : nullptr;
        if (!pRemote || pRemote->OwnershipEpoch != factions.OwnershipEpoch || m_world.any_of<LocalComponent>(*entity))
            continue;

        const auto* pForm = m_world.try_get<FormIdComponent>(*entity);
        Actor* pActor = pForm ? Cast<Actor>(TESForm::GetById(pForm->Id)) : nullptr;
        ApplyFactionSnapshot(*entity, pActor, factions.Content);
    }
}

void CharacterService::OnOwnershipTransfer(const NotifyOwnershipTransfer& acMessage) noexcept
{
    if (acMessage.OwnershipEpoch == 0)
    {
        spdlog::warn("Ignored ownership update for actor {:X} because the epoch is invalid", acMessage.ServerId);
        return;
    }

    auto entity = Utils::FindEntityByServerId(acMessage.ServerId);
    if (entity && !m_world.any_of<LocalComponent, RemoteComponent>(*entity))
        entity.reset();

    const uint32_t currentEpoch = entity ? OwnershipSystem::GetOwnershipEpoch(m_world, *entity) : 0;

    if (currentEpoch != 0 && acMessage.OwnershipEpoch <= currentEpoch)
    {
        spdlog::debug("Ignored stale ownership update for actor {:X} at epoch {}; current epoch is {}", acMessage.ServerId, acMessage.OwnershipEpoch, currentEpoch);
        return;
    }

    const bool isLocalOwner = acMessage.OwnerPlayerId == m_transport.GetLocalPlayerId();
    if (!entity)
    {
        // A transfer does not contain enough form data to recreate an unknown actor. Decline so the server can try another loaded client.
        if (isLocalOwner)
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);
        else
            spdlog::debug("Ignored ownership update for unknown actor {:X} at epoch {}", acMessage.ServerId, acMessage.OwnershipEpoch);
        return;
    }

    const entt::entity cEntity = *entity;
    if (isLocalOwner && m_world.all_of<HomeProjectedActor>(cEntity))
    {
        DeclineOwnership(acMessage.ServerId,acMessage.OwnershipEpoch);
        return;
    }
    const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(cEntity);
    Actor* pActor = pFormIdComponent ? Cast<Actor>(TESForm::GetById(pFormIdComponent->Id)) : nullptr;

    // Preserve the accepted epoch's pick for actors that still need to be created.
    if (auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(cEntity))
        pWaitingFor3D->SpawnRequest.LeveledNpcPickId = acMessage.LeveledNpcPickId;

    if (isLocalOwner)
    {
        if (!pFormIdComponent || !pActor || !pActor->GetNiNode())
        {
            uint32_t cachedRefId = pFormIdComponent ? pFormIdComponent->Id : 0;
            if (const auto* pRemoteComponent = m_world.try_get<RemoteComponent>(cEntity))
                cachedRefId = pRemoteComponent->CachedRefId;

            if (pActor)
                pActor->GetExtension()->SetRemote(true);

            m_world.remove<LocalAnimationComponent, LocalComponent>(cEntity);
            if (m_world.all_of<RemoteComponent>(cEntity))
                m_world.get<RemoteComponent>(cEntity).OwnershipEpoch = acMessage.OwnershipEpoch;
            else if (cachedRefId != 0)
                m_world.emplace<RemoteComponent>(cEntity, acMessage.ServerId, cachedRefId, acMessage.OwnershipEpoch);

            if (auto* pWaiting = m_world.try_get<WaitingFor3D>(cEntity))
                pWaiting->SpawnRequest.FactionsContent = acMessage.FactionsContent;

            spdlog::warn("Declined ownership of actor {:X} at epoch {} because the actor is not ready", acMessage.ServerId, acMessage.OwnershipEpoch);
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);
            return;
        }

        // Reconcile while hooks still treat the actor as remote/non-authoritative.
        pActor->GetExtension()->SetRemote(true);
        m_world.remove<LocalAnimationComponent, LocalComponent>(cEntity);
        m_world.emplace_or_replace<RemoteComponent>(cEntity, acMessage.ServerId, pFormIdComponent->Id, acMessage.OwnershipEpoch);

        ApplyFactionSnapshot(cEntity, pActor, acMessage.FactionsContent);
        ReconcileActorData(cEntity, pActor, acMessage.OwnershipEpoch, acMessage.CurrentActorData, true, true);
        ApplyLeveledNpcPick(pActor, acMessage.LeveledNpcPickId);

        DeleteRemoteEntityComponents(cEntity);
        CacheSystem::Setup(m_world, cEntity, pActor);
        m_world.emplace_or_replace<LocalAnimationComponent>(cEntity);
        auto& localComponent = m_world.emplace_or_replace<LocalComponent>(cEntity, acMessage.ServerId, acMessage.OwnershipEpoch);
        localComponent.IsDead = acMessage.CurrentActorData.IsDead;
        localComponent.IsWeaponDrawn = acMessage.CurrentActorData.IsWeaponDrawn;

        // LocalComponent is installed only after canonical reconciliation is complete.
        pActor->GetExtension()->SetRemote(false);
        spdlog::info("Gained ownership of actor {:X} at epoch {}", acMessage.ServerId, acMessage.OwnershipEpoch);
        return;
    }

    if (pActor)
        pActor->GetExtension()->SetRemote(true);

    m_world.remove<LocalAnimationComponent, LocalComponent>(cEntity);

    if (pFormIdComponent)
    {
        m_world.emplace_or_replace<RemoteComponent>(cEntity, acMessage.ServerId, pFormIdComponent->Id, acMessage.OwnershipEpoch);

        // The new owner carries on from its own, older view of the actor and stamps snapshots with its own clock, so the
        // previous owner's snapshots and timing estimates would only drag the actor back. Start over from where it is now.
        const auto* pOldInterpolationComponent = m_world.try_get<InterpolationComponent>(cEntity);
        const glm::vec3 cPosition = pActor ? pActor->position : (pOldInterpolationComponent ? pOldInterpolationComponent->Position : glm::vec3{});
        InterpolationSystem::Setup(m_world, cEntity).Position = cPosition;

        if (!m_world.all_of<RemoteAnimationComponent>(cEntity))
            AnimationSystem::Setup(m_world, cEntity);
    }
    else if (auto* pRemoteComponent = m_world.try_get<RemoteComponent>(cEntity))
    {
        pRemoteComponent->OwnershipEpoch = acMessage.OwnershipEpoch;
    }

    ApplyFactionSnapshot(cEntity, pActor, acMessage.FactionsContent);
    ReconcileActorData(cEntity, pActor, acMessage.OwnershipEpoch, acMessage.CurrentActorData, pActor && pActor->GetNiNode(), false);
    if (pActor && !m_world.all_of<HomeProjectedActor>(cEntity))
        ApplyLeveledNpcPick(pActor, acMessage.LeveledNpcPickId);

    spdlog::info("Actor {:X} is now owned by player {:X} at epoch {}", acMessage.ServerId, acMessage.OwnerPlayerId, acMessage.OwnershipEpoch);

    // The leader owns every actor it has loaded. It gets here when an actor went to someone else while the leader wasn't
    // ready for it, or when a stale claim was answered with the current owner. Without 3D the grant would only be declined.
    if (pFormIdComponent && pActor && pActor->GetNiNode() && !m_world.all_of<WaitingFor3D>(cEntity))
        ProcessNewEntity(cEntity);
}

void CharacterService::OnRemoveCharacter(const NotifyRemoveCharacter& acMessage) const noexcept
{
    m_pendingCellSpawns.erase(acMessage.ServerId);
    m_replicaRequests.erase(acMessage.ServerId);
    const auto entity = Utils::FindEntityByServerId(acMessage.ServerId);
    if (!entity || !m_world.any_of<LocalComponent, RemoteComponent>(*entity))
        return;

    const entt::entity cEntity = *entity;
    if (m_world.all_of<HomeProjectedActor>(cEntity))
    {
        const auto* remote=m_world.try_get<RemoteComponent>(cEntity);
        const auto clone=remote?remote->CachedRefId:0;
        // Clear network identity before deletion can deliver ActorRemoved.
        DeleteRemoteEntityComponents(cEntity);
        if (clone) CharacterService::DeleteTempActor(clone);
        if (m_world.valid(cEntity) && m_world.orphan(cEntity)) m_world.destroy(cEntity);
        return;
    }
    const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(cEntity);
    Actor* pActor = pFormIdComponent ? Cast<Actor>(TESForm::GetById(pFormIdComponent->Id)) : nullptr;

    if (m_world.all_of<LocalComponent>(cEntity))
    {
        // The server only drops an actor once nobody accepts it, so we can still be holding it as local when our assignment
        // request was answered after we had declined the same grant. Streaming it under the old id would sync nothing.
        spdlog::warn("Server removed actor {:X} while it is still owned locally", acMessage.ServerId);
        m_world.remove<LocalAnimationComponent, LocalComponent>(cEntity);
    }
    else
    {
        if (pActor && pActor->IsTemporary())
        {
            CharacterService::DeleteTempActor(pActor->formID);
            pActor = nullptr;
        }
        else if (pActor)
            pActor->GetExtension()->SetRemote(false);

        DeleteRemoteEntityComponents(cEntity);
    }

    // Nobody owns the actor on the server anymore, so if it is still loaded here, ask for it instead of running it unsynced.
    if (pActor && pActor->GetNiNode() && !pActor->GetExtension()->IsPlayer())
    {
        spdlog::info("Requesting assignment of actor {:X} after the server removed it, server id: {:X}", pActor->formID, acMessage.ServerId);
        ProcessNewEntity(cEntity);
    }
}

void CharacterService::OnNotifyRespawn(const NotifyRespawn& acMessage) const noexcept
{
    auto view = m_world.view<FormIdComponent, RemoteComponent>();
    const auto entityIt = std::find_if(view.begin(), view.end(), [view, id = acMessage.ActorId](auto aEntity) { return view.get<RemoteComponent>(aEntity).Id == id; });

    if (entityIt == view.end())
    {
        spdlog::error("Actor to respawn not found in: {:X}", acMessage.ActorId);
        return;
    }

    const auto cId = *entityIt;

    auto& formIdComponent = view.get<FormIdComponent>(cId);
    CancelServerAssignment(*entityIt, formIdComponent.Id);

    m_world.remove<EarlyAnimationBufferComponent>(cId);

    if (m_world.all_of<FormIdComponent>(cId))
        m_world.remove<FormIdComponent>(cId);

    if (m_world.orphan(cId))
        m_world.destroy(cId);

    RequestRespawn request;
    request.ActorId = acMessage.ActorId;

    m_transport.Send(request);
}

void CharacterService::OnBeastFormChange(const BeastFormChangeEvent& acEvent) const noexcept
{
    auto view = m_world.view<FormIdComponent>();

    const auto it = std::find_if(view.begin(), view.end(), [view](auto entity) { return view.get<FormIdComponent>(entity).Id == 0x14; });

    std::optional<uint32_t> serverIdRes = Utils::GetServerId(*it);
    if (!serverIdRes.has_value())
    {
        spdlog::error("{}: failed to find server id", __FUNCTION__);
        return;
    }

    uint32_t serverId = serverIdRes.value();

    RequestRespawn request;
    request.ActorId = serverId;

    Actor* pActor = Utils::GetByServerId<Actor>(serverId);
    if (!pActor)
    {
        spdlog::warn(__FUNCTION__ ": could not find actor for server id {:X}", serverId);
        return;
    }

    TESNPC* pNpc = Cast<TESNPC>(pActor->baseForm);
    if (!pNpc)
    {
        spdlog::warn(__FUNCTION__ ": could not find actor baseform for server id {:X}", serverId);
        return;
    }

    pNpc->Serialize(&request.AppearanceBuffer);
    request.ChangeFlags = pNpc->GetChangeFlags();

    m_transport.Send(request);
}

void CharacterService::OnMountEvent(const MountEvent& acEvent) const noexcept
{
    auto view = m_world.view<FormIdComponent>();

    const auto riderIt = std::find_if(std::begin(view), std::end(view), [id = acEvent.RiderID, view](auto entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (riderIt == std::end(view))
    {
        spdlog::warn("Rider not found, form id: {:X}", acEvent.RiderID);
        return;
    }

    const entt::entity cRiderEntity = *riderIt;
    const auto* pRiderLocalComponent = m_world.try_get<LocalComponent>(cRiderEntity);
    if (!pRiderLocalComponent)
        return;

    const auto mountIt = std::find_if(std::begin(view), std::end(view), [id = acEvent.MountID, view](auto entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (mountIt == std::end(view))
    {
        spdlog::warn("Mount not found, form id: {:X}", acEvent.MountID);
        return;
    }

    const entt::entity cMountEntity = *mountIt;

    uint32_t mountServerId = 0;
    uint32_t mountOwnershipEpoch = 0;
    if (const auto* pMountLocalComponent = m_world.try_get<LocalComponent>(cMountEntity))
    {
        mountServerId = pMountLocalComponent->Id;
        mountOwnershipEpoch = pMountLocalComponent->OwnershipEpoch;
    }
    else if (const auto* pMountRemoteComponent = m_world.try_get<RemoteComponent>(cMountEntity))
    {
        mountServerId = pMountRemoteComponent->Id;
        mountOwnershipEpoch = pMountRemoteComponent->OwnershipEpoch;
    }
    else
        return;

    MountRequest request{};
    request.RiderId = pRiderLocalComponent->Id;
    request.RiderOwnershipEpoch = pRiderLocalComponent->OwnershipEpoch;
    request.MountId = mountServerId;
    request.MountOwnershipEpoch = mountOwnershipEpoch;

    m_transport.Send(request);
}

void CharacterService::OnNotifyMount(const NotifyMount& acMessage) const noexcept
{
    auto remoteView = m_world.view<RemoteComponent, FormIdComponent>();

    const auto riderIt = std::find_if(std::begin(remoteView), std::end(remoteView), [remoteView, Id = acMessage.RiderId](auto entity) { return remoteView.get<RemoteComponent>(entity).Id == Id; });

    if (riderIt == std::end(remoteView))
    {
        spdlog::warn("Rider with remote id {:X} not found.", acMessage.RiderId);
        return;
    }

    auto& riderFormIdComponent = remoteView.get<FormIdComponent>(*riderIt);
    TESForm* pRiderForm = TESForm::GetById(riderFormIdComponent.Id);
    Actor* pRider = Cast<Actor>(pRiderForm);
    if (!pRider)
        return;

    const auto mountIt = std::find_if(std::begin(remoteView), std::end(remoteView), [remoteView, Id = acMessage.MountId](auto entity) { return remoteView.get<RemoteComponent>(entity).Id == Id; });
    if (mountIt == std::end(remoteView))
    {
        spdlog::warn("Cannot apply mount update because mount {:X} is unavailable", acMessage.MountId);
        return;
    }

    const auto& mountFormIdComponent = remoteView.get<FormIdComponent>(*mountIt);
    Actor* pMount = Cast<Actor>(TESForm::GetById(mountFormIdComponent.Id));
    if (!pMount)
        return;

    pRider->InitiateMountPackage(pMount);
}

void CharacterService::OnInitPackageEvent(const InitPackageEvent& acEvent) const noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>();

    const auto actorIt = std::find_if(std::begin(view), std::end(view), [id = acEvent.ActorId, view](auto entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (actorIt == std::end(view))
        return;

    const entt::entity cActorEntity = *actorIt;

    std::optional<uint32_t> actorServerIdRes = Utils::GetServerId(cActorEntity);
    if (!actorServerIdRes.has_value())
    {
        spdlog::error("{}: failed to find server id", __FUNCTION__);
        return;
    }

    NewPackageRequest request;
    request.ActorId = actorServerIdRes.value();
    if (!m_world.GetModSystem().GetServerModId(acEvent.PackageId, request.PackageId.ModId, request.PackageId.BaseId))
        return;

    m_transport.Send(request);
}

void CharacterService::OnNotifyNewPackage(const NotifyNewPackage& acMessage) const noexcept
{
    auto remoteView = m_world.view<RemoteComponent, FormIdComponent>();
    const auto remoteIt = std::find_if(std::begin(remoteView), std::end(remoteView), [remoteView, Id = acMessage.ActorId](auto entity) { return remoteView.get<RemoteComponent>(entity).Id == Id; });

    if (remoteIt == std::end(remoteView))
    {
        spdlog::warn("Actor for package with remote id {:X} not found.", acMessage.ActorId);
        return;
    }

    auto formIdComponent = remoteView.get<FormIdComponent>(*remoteIt);

    const TESForm* pForm = TESForm::GetById(formIdComponent.Id);
    Actor* pActor = Cast<Actor>(pForm);

    const uint32_t cPackageFormId = World::Get().GetModSystem().GetGameId(acMessage.PackageId);
    const TESForm* pPackageForm = TESForm::GetById(cPackageFormId);
    if (!pPackageForm)
    {
        spdlog::warn("Actor package not found, base id: {:X}, mod id: {:X}", acMessage.PackageId.BaseId, acMessage.PackageId.ModId);
        return;
    }

    TESPackage* pPackage = Cast<TESPackage>(pPackageForm);

    pActor->SetPackage(pPackage);
}

void CharacterService::OnAddExperienceEvent(const AddExperienceEvent& acEvent) noexcept
{
    m_cachedExperience += acEvent.Experience;
}

void CharacterService::OnNotifySyncExperience(const NotifySyncExperience& acMessage) noexcept
{
    PlayerCharacter* pPlayer = PlayerCharacter::Get();

    if (PlayerCharacter::LastUsedCombatSkill == -1)
        return;

    pPlayer->AddSkillExperience(PlayerCharacter::LastUsedCombatSkill, acMessage.Experience);
}

// Whether the phase waits on a package of an NPC remote here. Packages only complete on the client running the NPC's AI,
// so this copy of the scene can't get past the phase on its own.
static bool IsPhaseStuckOnRemotePackage(BGSScene* apScene, uint32_t aPhaseIndex) noexcept
{
    // A phase with completion conditions ends once they pass, even mid-action, so this copy catches up within milliseconds.
    const BGSScenePhase* pPhase = apScene->phases[aPhaseIndex];
    if (!pPhase || pPhase->HasCompletionConditions())
        return false;

    for (BGSSceneAction* pAction : apScene->actions)
    {
        if (!pAction || pAction->GetType() != BGSSceneAction::Type::kPackage || !pAction->BlocksPhase(aPhaseIndex))
            continue;

        Actor* pActor = Cast<Actor>(apScene->owningQuest ? apScene->owningQuest->GetAliasedRef(pAction->actorId) : nullptr);
        ActorExtension* pExtension = pActor ? pActor->GetExtension() : nullptr;
        if (pExtension && pExtension->IsRemote())
            return true;
    }

    return false;
}

// Whether the local copy of the line's scene voices it itself or already did, so the sender's would cut it off and end the
// phase early. A copy stuck in an earlier phase on a remote NPC's package never reaches the line, so it plays the sender's.
static bool IsLineVoicedByLocalScene(Actor* apActor, const GameId& acSceneId, uint32_t aScenePhase) noexcept
{
    BGSScene* pScene = apActor->GetCurrentScene();
    if (!acSceneId || !pScene || !pScene->isPlaying || pScene->formID != World::Get().GetModSystem().GetGameId(acSceneId))
        return false;

    // At or past the sender's phase. A phase index past the end means the scene is starting or ending here.
    const uint32_t cPhase = pScene->currentPhaseIndex;
    if (cPhase >= aScenePhase || cPhase >= pScene->phases.length)
        return true;

    return !IsPhaseStuckOnRemotePackage(pScene, cPhase);
}

void CharacterService::OnDialogueEvent(const DialogueEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>(entt::exclude<ObjectComponent>);
    auto entityIt = std::find_if(view.begin(), view.end(), [view, formId = acEvent.ActorID](auto entity) { return view.get<FormIdComponent>(entity).Id == formId; });

    if (entityIt == view.end())
        return;

    auto serverIdRes = Utils::GetServerId(*entityIt);
    if (!serverIdRes)
    {
        spdlog::error("{}: server id not found for form id {:X}", __FUNCTION__, acEvent.ActorID);
        return;
    }

    DialogueRequest request{};
    request.ServerId = serverIdRes.value();
    request.SoundFilename = acEvent.VoiceFile;
    if (acEvent.SceneID && m_world.GetModSystem().GetServerModId(acEvent.SceneID, request.SceneId))
        request.ScenePhase = acEvent.ScenePhase;

    m_transport.Send(request);
}

void CharacterService::OnNotifyDialogue(const NotifyDialogue& acMessage) noexcept
{
    // A member can initiate dialogue with an NPC owned by this client.
    Actor* pActor = Utils::GetByServerId<Actor>(acMessage.ServerId);
    if (!pActor)
        return;

    // Every client plays scenes itself, the local copy usually voices the line. Menu and other-scene lines still play.
    if (IsLineVoicedByLocalScene(pActor, acMessage.SceneId, acMessage.ScenePhase))
    {
        spdlog::info(
            "Skipping remote dialogue for actor {:X}, sender's phase {}, it plays the same scene {:X} here, file: {}", pActor->formID, acMessage.ScenePhase,
            pActor->GetCurrentScene()->formID, acMessage.SoundFilename);
        return;
    }

    pActor->StopCurrentDialogue(true);
    pActor->SpeakSound(acMessage.SoundFilename.c_str());
}

void CharacterService::OnSubtitleEvent(const SubtitleEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>(entt::exclude<ObjectComponent>);
    auto entityIt = std::find_if(view.begin(), view.end(), [view, formId = acEvent.SpeakerID](auto entity) { return view.get<FormIdComponent>(entity).Id == formId; });

    if (entityIt == view.end())
        return;

    auto serverIdRes = Utils::GetServerId(*entityIt);
    if (!serverIdRes)
    {
        spdlog::error("{}: server id not found for form id {:X}", __FUNCTION__, acEvent.SpeakerID);
        return;
    }

    SubtitleRequest request{};
    request.ServerId = serverIdRes.value();
    request.Text = acEvent.Text;
    request.TopicFormId = acEvent.TopicFormID;
    if (acEvent.SceneID && m_world.GetModSystem().GetServerModId(acEvent.SceneID, request.SceneId))
        request.ScenePhase = acEvent.ScenePhase;

    m_transport.Send(request);
}

void CharacterService::OnNotifySubtitle(const NotifySubtitle& acMessage) noexcept
{
    Actor* pActor = Utils::GetByServerId<Actor>(acMessage.ServerId);
    if (!pActor)
        return;

    if (m_world.GetOverlayService().CaptionForObserver(pActor->formID, pActor->baseForm ? pActor->baseForm->GetName() : "", acMessage.Text.c_str()))
        return;
    // The local copy of the scene shows its own subtitle, see OnNotifyDialogue. Only the actor's own voice line ending
    // hides a subtitle, so a remote one arriving after the local line has finished would stay on screen.
    if (IsLineVoicedByLocalScene(pActor, acMessage.SceneId, acMessage.ScenePhase))
        return;

    // This is only for fallout 4
    TESTopicInfo* pInfo = nullptr;
    pInfo = Cast<TESTopicInfo>(TESForm::GetById(acMessage.TopicFormId));

    SubtitleManager::Get()->ShowSubtitle(pActor, acMessage.Text.c_str(), pInfo);
}

void CharacterService::OnNotifyActorTeleport(const NotifyActorTeleport& acMessage) noexcept
{
    auto& modSystem = m_world.GetModSystem();

    const uint32_t cActorId = World::Get().GetModSystem().GetGameId(acMessage.FormId);
    Actor* pActor = Cast<Actor>(TESForm::GetById(cActorId));
    if (!pActor)
    {
        spdlog::error(__FUNCTION__ ": failed to retrieve actor to teleport.");
        return;
    }

    // This notification describes a previous simulator's relinquished
    // reference, not a native teleport requested by the follower's hirer.
    // The local DialogueFollower alias owns the actual follow/package move.
    // Do not drag that follower back to the other client's last cell.
    if (auto* quest=Cast<TESQuest>(TESForm::GetById(0x750BA));
        quest && quest->GetAliasedRef(0)==pActor)
        return;

    if (HomeScope::Private(acMessage.CellId.ModId)) return;
    if (const auto* cell=pActor->GetParentCellEx();cell &&
        (HomeInstance::PrivateCell(cell->formID) || HomeInstance::ProjectionForm(cell->formID))) return;
    MoveActor(pActor, acMessage.WorldSpaceId, acMessage.CellId, acMessage.Position);

    spdlog::info("Successfully teleported actor, form id: {:X}, world space: {:X}, cell: {:X}, position: ({}, {}, {})", pActor->formID, acMessage.WorldSpaceId.BaseId, acMessage.CellId.BaseId, acMessage.Position.x, acMessage.Position.y, acMessage.Position.z);
}

void CharacterService::OnPartyJoinedEvent(const PartyJoinedEvent& acEvent) noexcept
{
    // Takes ownership of all actors
    if (acEvent.IsLeader)
    {
        auto view = m_world.view<FormIdComponent>(entt::exclude<ObjectComponent>);
        Vector<entt::entity> entities(view.begin(), view.end());

        for (auto entity : entities)
            ProcessNewEntity(entity);
    }
}

void CharacterService::MoveActor(const Actor* apActor, const GameId& acWorldSpaceId, const GameId& acCellId, const Vector3_NetQuantize& acPosition) const noexcept
{
    TESObjectCELL* pCell = nullptr;
    if (!acWorldSpaceId)
    {
        const uint32_t cCellId = m_world.GetModSystem().GetGameId(acCellId);
        pCell = Cast<TESObjectCELL>(TESForm::GetById(cCellId));
    }
    // In case of lazy-loading of exterior cells
    else
    {
        const uint32_t cWorldSpaceId = m_world.GetModSystem().GetGameId(acWorldSpaceId);
        TESWorldSpace* const pWorldSpace = Cast<TESWorldSpace>(TESForm::GetById(cWorldSpaceId));
        if (pWorldSpace)
        {
            GridCellCoords coordinates = GridCellCoords::CalculateGridCellCoords(acPosition);
            pCell = pWorldSpace->LoadCell(coordinates.X, coordinates.Y);
        }
    }

    if (!pCell)
    {
        spdlog::error(__FUNCTION__ ": failed to fetch cell to teleport, actor: {:X}, worldspace: {:X}, cell: {:X}, position: {}, {}, {}", apActor->formID, acWorldSpaceId.BaseId, acCellId.BaseId, acPosition.x, acPosition.y, acPosition.z);
        return;
    }

    if (apActor->GetParentCellEx()!=pCell ||
        glm::distance(static_cast<const glm::vec3&>(apActor->position),static_cast<glm::vec3>(acPosition))>1.f)
        apActor->MoveTo(pCell, acPosition);
}

void CharacterService::ProcessNewEntity(entt::entity aEntity) const noexcept
{
    if (!m_transport.IsOnline())
        return;

    auto& formIdComponent = m_world.get<FormIdComponent>(aEntity);

    Actor* const pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
    if (!pActor)
    {
        spdlog::warn(__FUNCTION__ ": actor for new entity not found, form id: {:X}", formIdComponent.Id);
        return;
    }

    OverlayService::InstallReplicaLifeGuard(pActor);

    if (auto* pRemoteComponent = m_world.try_get<RemoteComponent>(aEntity); pRemoteComponent)
    {
        // TODO(cosideci): don't just take all actors (i.e. from other parties),
        // maybe check it server side, add a variable to the request.
        if (m_world.GetPartyService().IsLeader() && !pActor->IsTemporary() && !pActor->IsMount())
        {
            spdlog::info("Sending ownership claim for actor {:X} with server id {:X}", pActor->formID, pRemoteComponent->Id);

            RequestOwnership(pActor->formID, pRemoteComponent->Id, aEntity);
        }
        else
            spdlog::info("New entity remotely managed, form id: {:X}, server id: {:X}", pActor->formID, pRemoteComponent->Id);

        return;
    }

    if (m_world.any_of<RemoteComponent, LocalComponent, WaitingForAssignmentComponent>(aEntity))
        return;

    CacheSystem::Setup(World::Get(), aEntity, pActor);

    RequestServerAssignment(aEntity);
}

void CharacterService::RequestServerAssignment(const entt::entity aEntity) const noexcept
{
    if (!m_transport.IsOnline())
        return;

    static uint32_t sCookieSeed = 0;

    const auto& formIdComponent = m_world.get<FormIdComponent>(aEntity);

    auto* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
    if (!pActor || !pActor->parentCell)
        return;
    if (formIdComponent.Id!=0x14 && (HomeInstance::ProjectionForm(pActor->parentCell->formID) ||
        HomeInstance::NativeGuestCell(pActor->parentCell->formID)))
        return;

    TESNPC* pNpc = Cast<TESNPC>(pActor->baseForm);
    if (!pNpc)
        return;

    AssignCharacterRequest message{};

    message.Cookie = sCookieSeed;

    if (!m_world.GetModSystem().GetServerModId(formIdComponent.Id, message.ReferenceId))
    {
        spdlog::error("Server reference id not found for form id {:X}", formIdComponent.Id);
        return;
    }

    if (!m_world.GetModSystem().GetServerModId(pActor->parentCell->formID, message.CellId))
    {
        spdlog::error("Server cell id not found for cell id {:X}", pActor->parentCell->formID);
        return;
    }

    if (const auto pWorldSpace = pActor->GetWorldSpace())
    {
        if (!m_world.GetModSystem().GetServerModId(pWorldSpace->formID, message.WorldSpaceId))
            return;
    }

    message.Position = pActor->position;
    message.Rotation.x = pActor->rotation.x;
    message.Rotation.y = pActor->rotation.z;

    // Serialize the base form
    const auto isPlayer = (formIdComponent.Id == 0x14);
    const auto isTemporary = pActor->formID >= 0xFF000000;

    if (isPlayer)
    {
        pNpc->MarkChanged(0x2000800);
    }

    const auto changeFlags = pNpc->GetChangeFlags();

    if (isPlayer || changeFlags != 0)
    {
        message.ChangeFlags = changeFlags;
        pNpc->Serialize(&message.AppearanceBuffer);
    }

    if (isPlayer)
    {
        auto& entries = message.FaceTints.Entries;

        const auto& tints = PlayerCharacter::Get()->GetTints();

        entries.resize(tints.length);

        for (auto i = 0u; i < tints.length; ++i)
        {
            entries[i].Alpha = tints[i]->alpha;
            entries[i].Color = tints[i]->color;
            entries[i].Type = tints[i]->type;

            if (tints[i]->texture)
                entries[i].Name = tints[i]->texture->name.AsAscii();
        }
    }

    if (isPlayer)
    {
        auto& questLog = message.QuestContent.Entries;
        auto& modSystem = m_world.GetModSystem();

        for (const auto& objective : PlayerCharacter::Get()->objectives)
        {
            auto* pQuest = objective.instance->quest;
            if (!pQuest)
                continue;

            if (!QuestService::IsNonSyncableQuest(pQuest))
            {
                GameId id{};

                if (modSystem.GetServerModId(pQuest->formID, id))
                {
                    auto& entry = questLog.emplace_back();
                    entry.Stage = pQuest->currentStage;
                    entry.Id = id;
                }
            }
        }

        // remove duplicates
        const auto ip = std::unique(questLog.begin(), questLog.end());
        questLog.resize(std::distance(questLog.begin(), ip));
    }

    message.CurrentActorData = BuildActorData(pActor);

    message.FactionsContent = pActor->GetFactions();
    message.IsDragon = pActor->IsDragon();
    message.IsMount = pActor->IsMount();
    message.IsPlayerSummon = pActor->GetCommandingActor() && pActor->GetCommandingActor()->formID == 0x14;

    if (const TESNPC* pPick = pActor->GetLeveledPick())
    {
        const uint32_t pickFormId = pPick->formID;
        if (m_world.GetModSystem().GetServerModId(pickFormId, message.LeveledNpcPickId))
            spdlog::info("Captured leveled NPC pick {:X} for actor {:X} (base {:X})", pickFormId, pActor->formID, pNpc->formID);
        else
            spdlog::warn("Leveled NPC pick {:X} has no server id, identity sync skipped", pickFormId);
    }
    else if (pNpc->IsTemporary())
    {
        spdlog::info("No leveled pick recoverable for temp base {:X} (actor {:X}), identity sync unavailable", pNpc->formID, pActor->formID);
    }

    if (pNpc->IsTemporary())
        pNpc = pNpc->GetTemplateBase();

    if (!isPlayer && !isTemporary && HomeScope::Private(message.CellId.ModId))
    {
        // Existing FormId field carries the NPC base, while ReferenceId
        // continues to identify the placed actor on the server.
        if (pNpc && !pNpc->IsTemporary())
            m_world.GetModSystem().GetServerModId(pNpc->formID,message.FormId);
    }
    if (isTemporary)
    {
        if (pNpc && !m_world.GetModSystem().GetServerModId(pNpc->formID, message.FormId))
        {
            spdlog::error("Server NPC form id not found for form id {:X}", pNpc->formID);
            return;
        }
    }

    // Serialize actions
    auto* const pExtension = pActor->GetExtension();

    message.LatestAction = pExtension->LatestAnimation;
    pActor->SaveAnimationVariables(message.LatestAction.Variables);

    spdlog::info("Request id: {:X}, cookie: {:X}, entity: {:X}", formIdComponent.Id, sCookieSeed, to_integral(aEntity));

    if (m_transport.Send(message))
    {
        m_world.emplace<WaitingForAssignmentComponent>(aEntity, sCookieSeed);

        sCookieSeed++;
    }
}

void CharacterService::CancelServerAssignment(const entt::entity aEntity, const uint32_t aFormId) const noexcept
{
    if (m_world.all_of<RemoteComponent>(aEntity))
    {
        Actor* pActor = Cast<Actor>(TESForm::GetById(aFormId));

        if (pActor)
        {
            if (pActor->IsTemporary())
            {
                spdlog::info("Temporary Remote Deleted {:X}", aFormId);
                pActor->Delete();
            }
            else
            {
                pActor->GetExtension()->SetRemote(false);
            }
        }

        DeleteRemoteEntityComponents(aEntity);

        return;
    }

    // Keep the cookie until the server response arrives so awarded ownership can be relinquished.
    if (m_world.all_of<WaitingForAssignmentComponent>(aEntity))
    {
        auto& waitingComponent = m_world.get<WaitingForAssignmentComponent>(aEntity);
        waitingComponent.Cancelled = true;
        return;
    }

    if (m_world.all_of<LocalComponent>(aEntity))
    {
        auto& localComponent = m_world.get<LocalComponent>(aEntity);

        RequestOwnershipTransfer request{};
        request.ServerId = localComponent.Id;
        request.OwnershipEpoch = localComponent.OwnershipEpoch;
        request.Reason = OwnershipReleaseReason::Relinquish;

        if (Actor* pActor = Cast<Actor>(TESForm::GetById(aFormId)))
        {
            Factions finalFactions = pActor->GetFactions();
            const auto* pCache = m_world.try_get<CacheComponent>(aEntity);
            if (!pCache || pCache->FactionsContent != finalFactions)
            {
                RequestFactionsChanges changed{};
                changed.Changes[localComponent.Id] = {localComponent.OwnershipEpoch, std::move(finalFactions)};
                m_transport.Send(changed);
            }

            if (!pActor->IsTemporary())
            {
                auto& modSystem = m_world.GetModSystem();

                if (TESWorldSpace* pWorldSpace = pActor->GetWorldSpace())
                {
                    if (!modSystem.GetServerModId(pWorldSpace->formID, request.WorldSpaceId))
                        spdlog::error("World space id not found, despite having a world space, {:X}", pWorldSpace->formID);
                }

                if (TESObjectCELL* pCell = pActor->GetParentCellEx())
                {
                    if (!modSystem.GetServerModId(pCell->formID, request.CellId))
                        spdlog::error("Cell id not found, despite having a cell, {:X}", pCell->formID);
                }

                request.Position = pActor->position;
            }
        }

        spdlog::info(
            "Transferring ownership of local actor, server id: {:X}, epoch: {}, worldspace: {:X}, cell: {:X}, position: "
            "({}, {}, {})",
            request.ServerId, request.OwnershipEpoch, request.WorldSpaceId.BaseId, request.CellId.BaseId, request.Position.x, request.Position.y, request.Position.z);

        m_transport.Send(request);

        m_world.remove<LocalAnimationComponent, LocalComponent>(aEntity);
    }
}

Actor* CharacterService::CreateCharacterForEntity(entt::entity aEntity) const noexcept
{
    auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(aEntity);
    auto* pInterpolationComponent = m_world.try_get<InterpolationComponent>(aEntity);

    if (!pWaitingFor3D || !pInterpolationComponent)
    {
        spdlog::error(__FUNCTION__ ": could not find WaitingFor3D or InterpolationComponent");
        return nullptr;
    }

    auto& acMessage = pWaitingFor3D->SpawnRequest;
    const bool projected=m_world.all_of<HomeProjectedActor>(aEntity);
    if (projected && (!InHomeProjection() || !AcceptHomeSpawn(m_world,acMessage.CellId))) return nullptr;
    auto* spawnCell=ReplicaCell(m_world,acMessage.CellId,pInterpolationComponent->Position);
    if (!spawnCell) return nullptr;

    Actor* pActor = nullptr;

    if (projected && acMessage.FormId!=GameId{})
        pActor=CreateProjectedActor(m_world,acMessage);
    else if (acMessage.FormId == GameId{})
    {
        TESNPC* pNpc = nullptr;

        if (acMessage.BaseId != GameId{})
        {
            // Prefer the owner's resolved leveled pick over the lossy template base
            if (acMessage.LeveledNpcPickId != GameId{})
                pNpc = Cast<TESNPC>(TESForm::GetById(m_world.GetModSystem().GetGameId(acMessage.LeveledNpcPickId)));

            if (!pNpc)
                pNpc = Cast<TESNPC>(TESForm::GetById(m_world.GetModSystem().GetGameId(acMessage.BaseId)));

            if (!pNpc)
            {
                spdlog::error("Failed to retrieve NPC, it will not be spawned, possibly missing mod");
                return nullptr;
            }

            if (!projected) pNpc->Deserialize(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
        }
        else
        {
            pNpc = TESNPC::Create(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
            FaceGenSystem::Setup(m_world, aEntity, acMessage.FaceTints);
        }

        pActor = Actor::Create(pNpc);
    }

    auto& remoteComponent = m_world.get<RemoteComponent>(aEntity);

    if (!pActor)
    {
        spdlog::error(__FUNCTION__ ": could not spawn actor for remote server id {:X}.", remoteComponent.Id);
        return nullptr;
    }

    pActor->GetExtension()->SetRemote(true);
    pActor->rotation.x = acMessage.Rotation.x;
    pActor->rotation.z = acMessage.Rotation.y;
    pActor->MoveTo(spawnCell, pInterpolationComponent->Position);
    pActor->SetActorValues(acMessage.InitialActorValues);

    pActor->GetExtension()->SetPlayer(acMessage.IsPlayer);
    if (acMessage.IsPlayer)
    {
        if (!acMessage.IsDead && !m_world.ctx().at<PlayerService>().IsFallenPeer(acMessage.PlayerId))
            pActor->GetExtension()->Pose.Observe(ReplicaPose::Standing,m_world.GetTick());
        pActor->SetIgnoreFriendlyHit(true);
        pActor->SetPlayerRespawnMode();
        m_world.emplace_or_replace<PlayerComponent>(aEntity, acMessage.PlayerId);
    }

    if (pActor->IsDead() != acMessage.IsDead)
        acMessage.IsDead ? pActor->Kill() : pActor->RestoreRemoteLife();

    spdlog::info("Spawned character for entity, server id: {:X}", remoteComponent.Id);

    return pActor;
}

ActorData CharacterService::BuildActorData(Actor* apActor) const noexcept
{
    ActorData actorData{};
    actorData.InitialActorValues = apActor->GetEssentialActorValues();
    actorData.InitialInventory = apActor->GetActorInventory();
    actorData.IsDead = apActor->IsDead();
    actorData.IsWeaponDrawn = apActor->actorState.IsWeaponFullyDrawn();

    return actorData;
}

void CharacterService::ApplyLeveledNpcPick(Actor* apActor, const GameId& acPickId) const noexcept
{
    if (acPickId == GameId{})
        return;

    TESNPC* pBase = Cast<TESNPC>(apActor->baseForm);
    if (!pBase)
        return;

    if (!LeveledNpcSystem::GetOriginalBase(apActor))
        {
        spdlog::warn("Leveled pick {:x}:{:x} received for actor {:X} without an original leveled base, keeping local base", acPickId.ModId, acPickId.BaseId, apActor->formID);
            return;
        }

    const uint32_t cPickId = World::Get().GetModSystem().GetGameId(acPickId);
    if (cPickId == 0)
    {
        spdlog::warn("Leveled NPC pick {:X}:{:X} not resolvable, possibly missing mod, keeping local pick", acPickId.ModId, acPickId.BaseId);
        return;
    }

    TESNPC* pPick = Cast<TESNPC>(TESForm::GetById(cPickId));
    if (!pPick)
    {
        spdlog::warn("Leveled NPC pick {:X} is not an NPC, keeping local pick", cPickId);
        return;
    }

    const TESNPC* pLocalPick = apActor->GetLeveledPick();
    const uint32_t localPickId = pLocalPick ? pLocalPick->formID : 0;

    // Even a pick matching the current base must supersede pending work.
    if (pBase->IsTemporary() && localPickId == cPickId && m_pendingLeveledConforms.find(apActor->formID) == m_pendingLeveledConforms.end())
    {
        spdlog::info("Leveled actor {:X} already matches owner's pick {:X}", apActor->formID, cPickId);
        return;
    }

    spdlog::info("Queued leveled NPC reconciliation for actor {:X}, base: {:X}, local pick: {:X}, owner's pick: {:X}",
        apActor->formID, pBase->formID, localPickId, cPickId);

    // Defer reference changes to the service update: cell attach may still own the actor here.
    // Queueing to the runner from a drained task would re-lock its drain mutex.
    // Preserve the stage when a newer pick arrives during a disable or rebuild.
    m_pendingLeveledConforms[apActor->formID] = cPickId;
}

void CharacterService::ProcessLeveledConforms() noexcept
{
    using ReconciliationStage = ActorExtension::ReconciliationStage;

    if (m_pendingLeveledConforms.empty())
        return;

    // Never touch references while the loading screen is up - the cell attach
    // owns them and mutating mid-stream crashes the loader
    UI* pUI = UI::Get();
    if (pUI && pUI->GetMenuOpen(BSFixedString("Loading Menu")))
        return;

    for (auto it = m_pendingLeveledConforms.begin(); it != m_pendingLeveledConforms.end();)
    {
        const uint32_t cPickFormId = it->second;

        Actor* pActor = Cast<Actor>(TESForm::GetById(it->first));
        TESNPC* pPick = Cast<TESNPC>(TESForm::GetById(cPickFormId));
        if (!pActor || pActor->IsDeleted() || !pPick)
        {
            if (pActor)
                pActor->GetExtension()->Reconciliation = ReconciliationStage::None;

            it = m_pendingLeveledConforms.erase(it);
            continue;
        }

        auto& stage = pActor->GetExtension()->Reconciliation;
        if (stage == ReconciliationStage::WaitingFor3D)
        {
            const auto* pCell = pActor->GetParentCellEx();
            if (!pCell || !pCell->IsAttached())
            {
                spdlog::info("Abandoning leveled NPC reconciliation for actor {:X} because its cell is not attached, pick: {:X}, cell state: {}, disabled: {}",
                    it->first, cPickFormId, pCell ? static_cast<int>(pCell->cellState) : -1, pActor->IsDisabled());
                stage = ReconciliationStage::None;
                it = m_pendingLeveledConforms.erase(it);
                continue;
            }

            if (pActor->IsDisabled() || !pActor->GetNiNode())
            {
                ++it;
                continue;
            }

            if (pActor->baseForm && pActor->baseForm->IsTemporary() && pActor->GetLeveledPick() == pPick)
            {
                spdlog::info("Completed leveled NPC reconciliation for actor {:X}, base: {:X}, pick: {:X}", it->first, pActor->baseForm->formID, cPickFormId);
                stage = ReconciliationStage::None;
                it = m_pendingLeveledConforms.erase(it);
                continue;
            }

            // A newer pick arrived during the rebuild; start its disable now.
            stage = ReconciliationStage::None;
        }

        if (stage == ReconciliationStage::WaitingForDisable)
        {
            if (!pActor->IsDisabled() || pActor->GetNiNode())
            {
                spdlog::debug("Waiting for leveled actor {:X} to finish disabling before applying pick {:X}, disabled: {}, has 3D: {}",
                    it->first, cPickFormId, pActor->IsDisabled(), pActor->GetNiNode() != nullptr);
                ++it;
                continue;
            }

            if (!LeveledNpcSystem::ApplyPick(pActor, pPick))
            {
                spdlog::warn("Could not rebuild leveled actor {:X} from its original base and pick {:X}, keeping local base", it->first, cPickFormId);
            pActor->EnableImpl();
                stage = ReconciliationStage::None;
                it = m_pendingLeveledConforms.erase(it);
                continue;
            }

            // Recompute the graph descriptor after changing picks; stale variable indices can cause out-of-bounds writes.
            pActor->GetExtension()->GraphDescriptorHash = 0;

            // Enable can return before the rebuilt 3D is available to discovery.
            stage = ReconciliationStage::WaitingFor3D;
            pActor->EnableImpl();
            spdlog::info("Re-enabled conformed leveled actor {:X}, base: {:X}, pick: {:X}, waiting for 3D",
                it->first, pActor->baseForm->formID, cPickFormId);
            ++it;
            continue;
        }

        if (!pActor->loadedState && !LeveledNpcSystem::IsLeveledNpcBase(Cast<TESNPC>(pActor->baseForm)))
        {
            // Wait for distant actors to load 3D; newer picks replace pending work and disconnects clear it.
            // Unresolved shells bypass this wait because they need a pick before they can load a model.
            ++it;
            continue;
        }

        // DisableImpl() is asynchronous: it only queues a request to disable this actor.
        // Wait for the disabled flag and old 3D removal before changing the base.
        pActor->DisableImpl();
        stage = ReconciliationStage::WaitingForDisable;
        ++it;
    }
}

void CharacterService::RunLocalUpdates() const noexcept
{
    // Remote clients show actors about one snapshot interval late, so players, mounts and actors in combat get every snapshot
    // and the rest every few. Assumes 60+ fps: 30ms keeps 60 fps gaps at two frames, with 33ms most were three (~25 Hz).
    constexpr auto cDelayBetweenSnapshots = 30ms;
    constexpr uint32_t cLowPrioritySnapshotDivider = 3;
    // Movement is unreliable, keeping each message around a single packet (~120 bytes per humanoid) means a lost packet
    // only drops a few actors
    constexpr size_t cMaxActorsPerMovementMessage = 8;

    static std::chrono::steady_clock::time_point lastSnapshotTimePoint;
    static uint32_t snapshotCount = 0;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSnapshotTimePoint < cDelayBetweenSnapshots)
        return;

    lastSnapshotTimePoint = now;
    const bool cIsFullSnapshot = ++snapshotCount % cLowPrioritySnapshotDivider == 0;

    RequestActionEvents actionsMessage;

    ClientReferencesMoveRequest movementMessage;
    movementMessage.Tick = m_transport.GetClock().GetCurrentTick();

    const auto* pPlayer = PlayerCharacter::Get();
    const auto& discovery = m_world.ctx().at<DiscoveryService>();
    auto animatedLocalView = m_world.view<LocalComponent, LocalAnimationComponent, FormIdComponent>();

    for (auto entity : animatedLocalView)
    {
        auto& localComponent = animatedLocalView.get<LocalComponent>(entity);
        auto& animationComponent = animatedLocalView.get<LocalAnimationComponent>(entity);
        auto& formIdComponent = animatedLocalView.get<FormIdComponent>(entity);

        auto* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
        if (!pActor || discovery.IsDeferringFollowerRemoval(formIdComponent.Id))
            continue;

        // Remote clients play actions on the same timeline as movement, by the time playback reaches an action it waits
        // for the snapshot after it anyway, so sending actions along with that snapshot doesn't delay them
        AnimationSystem::SerializeActions(actionsMessage, localComponent, animationComponent);

        if (!cIsFullSnapshot && pActor != pPlayer && !pActor->IsMount() && !pActor->IsInCombat())
            continue;

        if (movementMessage.Updates.size() == cMaxActorsPerMovementMessage)
        {
            m_transport.Send(movementMessage, TiltedPhoques::kUnreliable);
            movementMessage.Updates.clear();
        }

        auto& movement = movementMessage.Updates[localComponent.Id];
        AnimationSystem::SerializeMovement(m_world, pActor, movement);
        movement.OwnershipEpoch=localComponent.OwnershipEpoch;
        if (pActor == pPlayer)
        {
            movement.CombatEpoch = localComponent.OwnershipEpoch;
            movement.CombatMode = pPlayer->IsInCombat() ? 2 : 1;
        }
        else if (pActor->GetExtension() && !pActor->GetExtension()->IsPlayer() && !pActor->IsDead())
        {
            auto* target = pActor->GetCombatTarget();
            movement.CombatEpoch = localComponent.OwnershipEpoch;
            movement.CombatMode = !pActor->IsInCombat() ? 1 :
                (target && (target == pPlayer || (target->GetExtension() && target->GetExtension()->IsPlayer()))) ? 2 : 3;
        }
    }

    if (!actionsMessage.Actions.empty())
        m_transport.Send(actionsMessage);

    // NoNagle on the last message sends everything queued this frame right away, in as few packets as possible
    if (!movementMessage.Updates.empty())
        m_transport.Send(movementMessage, TiltedPhoques::kUnreliableNoNagle);
}

void CharacterService::RunRemoteUpdates() noexcept
{
    if (!InHomeProjection()) HomeResidentProjection::Clear();
    // Lost remove packets and revoked visits cannot leave a network clone
    // in another instance of the same root CELL.
    Vector<uint32_t> staleProjected;
    for (auto entity:m_world.view<HomeProjectedActor,RemoteComponent>())
        if (!InHomeProjection() || !AcceptHomeSpawn(m_world,m_world.get<HomeProjectedActor>(entity).Cell))
            staleProjected.push_back(m_world.get<RemoteComponent>(entity).Id);
    for (auto id:staleProjected)
    {
        NotifyRemoveCharacter remove{};remove.ServerId=id;OnRemoveCharacter(remove);
    }
    // Each remote actor is played back on its owner's timeline, only as far behind as its snapshots need, see PlaybackClock.
    // Playback can only rely on snapshots that have been handled, so it runs on the time they were last picked up at.
    const double cNow = m_transport.GetLastPollTime();

    // Interpolation has to keep running even if the actor is not in view, otherwise we will never know if we need to spawn it
    auto interpolatedEntities = m_world.view<RemoteComponent, InterpolationComponent>();

    for (auto entity : interpolatedEntities)
    {
        auto* pFormIdComponent = m_world.try_get<FormIdComponent>(entity);
        auto& interpolationComponent = interpolatedEntities.get<InterpolationComponent>(entity);

        Actor* pActor = nullptr;
        if (pFormIdComponent)
        {
            auto* pForm = TESForm::GetById(pFormIdComponent->Id);
            pActor = Cast<Actor>(pForm);
        }

        InterpolationSystem::Update(pActor, interpolationComponent, cNow);
    }

    auto animatedView = m_world.view<RemoteComponent, RemoteAnimationComponent, InterpolationComponent, FormIdComponent>();

    for (auto entity : animatedView)
    {
        auto& animationComponent = animatedView.get<RemoteAnimationComponent>(entity);
        auto& formIdComponent = animatedView.get<FormIdComponent>(entity);

        auto* pForm = TESForm::GetById(formIdComponent.Id);
        auto* pActor = Cast<Actor>(pForm);
        if (!pActor)
            continue;

        // Actions run on the clock the interpolation pass above just advanced, so the body and its animations stay in step
        const auto cTick = InterpolationSystem::GetPlaybackTick(animatedView.get<InterpolationComponent>(entity));

        AnimationSystem::Update(m_world, pActor, animationComponent, cTick);
    }

    auto facegenView = m_world.view<FormIdComponent, FaceGenComponent>();

    for (auto entity : facegenView)
    {
        auto& formIdComponent = facegenView.get<FormIdComponent>(entity);
        auto& faceGenComponent = facegenView.get<FaceGenComponent>(entity);

        const auto* pForm = TESForm::GetById(formIdComponent.Id);
        auto* pActor = Cast<Actor>(pForm);
        if (!pActor)
            continue;

        FaceGenSystem::Update(m_world, pActor, faceGenComponent);
    }

    auto waitingView = m_world.view<FormIdComponent, WaitingFor3D>();

    Vector<entt::entity> readyEntities;
    for (auto entity : waitingView)
    {
        auto& formIdComponent = waitingView.get<FormIdComponent>(entity);
        auto& waitingFor3D = waitingView.get<WaitingFor3D>(entity);

        Actor* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
        if (!pActor || !pActor->GetNiNode())
            continue;

        // By now, the actor has materialized in the world and is ready for further setup

        pActor->SetActorInventory(waitingFor3D.SpawnRequest.InventoryContent);
        pActor->SetFactions(waitingFor3D.SpawnRequest.FactionsContent);

        const auto& inventoryEntries = waitingFor3D.SpawnRequest.InventoryContent.Entries;
        for (const auto& change : waitingFor3D.PendingEquipmentChanges)
        {
            // Items removed again before the 3D loaded are gone from the inventory, don't equip them back
            const bool isInventoryItem = !change.IsSpell && !change.IsShout;
            if (isInventoryItem && std::none_of(inventoryEntries.begin(), inventoryEntries.end(), [&change](const auto& acEntry) { return acEntry.BaseId == change.ItemId && acEntry.Count > 0; }))
                continue;

            InventoryService::ApplyEquipmentChange(pActor, change);
        }

        if (!waitingFor3D.SpawnRequest.ActionsToReplay.Actions.empty())
        {
            const auto& first = waitingFor3D.SpawnRequest.ActionsToReplay.Actions[0];
            auto* extension = pActor->GetExtension();
            const auto now=m_world.GetTick();
            if (!extension || (extension->IsPlayer() && extension->Pose.At(now)==ReplicaPose::None) ||
                extension->Pose.AllowsVariables(first.Tick,now))
                pActor->LoadAnimationVariables(first.Variables);
        }

        m_weaponDrawUpdates[pActor->formID] = {waitingFor3D.SpawnRequest.IsWeaponDrawn};

        const uint32_t ownershipEpoch = OwnershipSystem::GetOwnershipEpoch(m_world, entity);
        if (const auto isDead = waitingFor3D.GetDeathState(ownershipEpoch); isDead && pActor->IsDead() != *isDead)
            *isDead ? pActor->Kill() : pActor->RestoreRemoteLife();

        if (pActor->IsVampireLord())
            pActor->FixVampireLordModel();

        readyEntities.push_back(entity);

        spdlog::info("Applied 3D for actor, form id: {:X}, dead: {}", pActor->formID, pActor->IsDead());
    }

    for (auto entity : readyEntities)
    {
        m_world.remove<WaitingFor3D>(entity);

        // Reprocess the remote actor now that an ownership grant can be accepted without immediately declining it.
        ProcessNewEntity(entity);
    }
}

void CharacterService::RunFactionsUpdates() const noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenSnapshots = 2000ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenSnapshots)
        return;

    lastSendTimePoint = now;

    RequestFactionsChanges message;

    auto factionedActors = m_world.view<LocalComponent, CacheComponent, FormIdComponent>();
    for (auto entity : factionedActors)
    {
        auto& formIdComponent = factionedActors.get<FormIdComponent>(entity);
        auto& localComponent = factionedActors.get<LocalComponent>(entity);
        auto& cacheComponent = factionedActors.get<CacheComponent>(entity);

        const auto* pForm = TESForm::GetById(formIdComponent.Id);
        const auto* pActor = Cast<Actor>(pForm);
        if (!pActor)
            continue;

        // Check if cached factions and current factions are identical
        auto factions = pActor->GetFactions();

        if (cacheComponent.FactionsContent == factions)
            continue;

        cacheComponent.FactionsContent = factions;

        // If not send the current factions and replace the cached factions
        if (message.Changes.size() == 255)
        {
            m_transport.Send(message);
            message.Changes.clear();
        }
        message.Changes[localComponent.Id] = {localComponent.OwnershipEpoch, factions};
    }

    if (!message.Changes.empty())
        m_transport.Send(message);
}

void CharacterService::RunSpawnUpdates() const noexcept
{
    const auto now=m_world.GetTick();
    std::erase_if(m_replicaRequests,[now](const auto& entry){return now>=entry.second;});
    for (auto it=m_pendingCellSpawns.begin();it!=m_pendingCellSpawns.end();)
    {
        const auto& pending=it->second;
        if (m_world.GetTick()>=pending.Expires || !AcceptHomeSpawn(m_world,pending.Request.CellId))
        {
            it=m_pendingCellSpawns.erase(it);
            continue;
        }
        if (!ReplicaCell(m_world,pending.Request.CellId,pending.Request.Position))
        {
            ++it;
            continue;
        }
        const auto spawn=std::move(it->second.Request);
        it=m_pendingCellSpawns.erase(it);
        OnCharacterSpawn(spawn);
    }

    auto invisibleView = m_world.view<RemoteComponent, InterpolationComponent, RemoteAnimationComponent, WaitingFor3D>(entt::exclude<FormIdComponent>);
    Vector<entt::entity> entities(invisibleView.begin(), invisibleView.end());

    for (const auto entity : entities)
    {
        auto& remoteComponent = m_world.get<RemoteComponent>(entity);
        auto& interpolationComponent = m_world.get<InterpolationComponent>(entity);

        if (const auto pWorldSpace = PlayerCharacter::Get()->GetWorldSpace())
        {
            float characterX = interpolationComponent.Position.x;
            float characterY = interpolationComponent.Position.y;
            const auto characterCoords = GridCellCoords::CalculateGridCellCoords(characterX, characterY);
            const TES* pTES = TES::Get();
            const auto playerCoords = GridCellCoords(pTES->centerGridX, pTES->centerGridY);

            // TODO(cosideci): IsDragon probably shouldn't be straight up false here.
            if (GridCellCoords::IsCellInGridCell(characterCoords, playerCoords, false))
            {
                auto* pActor = Cast<Actor>(TESForm::GetById(remoteComponent.CachedRefId));
                if (!pActor)
                {
                    pActor = CreateCharacterForEntity(entity);
                    if (!pActor)
                        continue;

                    remoteComponent.CachedRefId = pActor->formID;
                }

                const auto& spawn=m_world.get<WaitingFor3D>(entity).SpawnRequest;
                auto* cell=ReplicaCell(m_world,spawn.CellId,interpolationComponent.Position);
                if (cell && cell->IsAttached() && pActor->GetParentCellEx()!=cell)
                    pActor->MoveTo(cell,interpolationComponent.Position);
            }
        }
    }
}

void CharacterService::RunExperienceUpdates() noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenSnapshots = 1000ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenSnapshots)
        return;

    lastSendTimePoint = now;

    if (m_cachedExperience == 0.f)
        return;

    if (!World::Get().GetPartyService().IsInParty())
        return;

    SyncExperienceRequest message;
    message.Experience = m_cachedExperience;

    m_cachedExperience = 0.f;

    m_transport.Send(message);

    spdlog::debug("Sending over experience {}", message.Experience);
}

void CharacterService::ApplyCachedWeaponDraws(const UpdateEvent& acUpdateEvent) noexcept
{
    std::vector<uint32_t> toRemove{};

    for (auto& [cId, _] : m_weaponDrawUpdates)
    {
        auto& data = m_weaponDrawUpdates[cId];

        data.m_timer += acUpdateEvent.Delta;

        // Remote actors get 2 passes because Skyrim's weapon drawing is the most finnicky thing in existence.
        double maxTime = data.m_isFirstPass ? 0.5 : 2.0;
        if (data.m_timer <= maxTime)
            continue;

        Actor* pActor = Cast<Actor>(TESForm::GetById(cId));
        if (!pActor || !pActor->GetExtension()->IsRemote())
        {
            toRemove.push_back(cId);
            continue;
        }

        pActor->SetWeaponDrawnEx(data.m_drawWeapon);

        if (!data.m_isFirstPass)
            toRemove.push_back(cId);

        data.m_isFirstPass = false;
    }

    for (uint32_t id : toRemove)
        m_weaponDrawUpdates.erase(id);
}
