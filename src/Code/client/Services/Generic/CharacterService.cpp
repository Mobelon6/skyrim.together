#include <Games/GrabbedReference.h>
#include <Games/NativeFurniture.h>
#include <Games/ReplicaTransition.h>
#include <Services/SavedInventoryEvidence.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <Services/PendingInventorySave.h>
#include <Services/ObjectService.h>
#include "Forms/TESObjectCELL.h"
#include "Forms/TESWorldSpace.h"
#include "Services/PapyrusService.h"
#include <Services/PartyService.h>

#include <Services/CharacterService.h>
#include <Services/DiscoveryService.h>
#include <Services/InventoryService.h>
#include <Services/QuestService.h>
#include <Services/TransportService.h>

#include <Games/References.h>
#include <Games/Misc/SubtitleManager.h>

#include <Forms/TESNPC.h>
#include <Forms/TESFaction.h>
#include <GuardReaction.h>
#include <Structs/GridCellCoords.h>
#include <LeveledGeneration.h>
#include <AI/AIProcess.h>
#include <Misc/MiddleProcess.h>
#include <Forms/TESPackage.h>
#include <BSCore/BSAtomic.h>
#include <cstring>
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
#include <Messages/RequestFollowerState.h>
#include <Messages/NotifyFollowerState.h>
#include <Games/Misc/MenuTopicManager.h>
#include <Messages/SubtitleRequest.h>
#include <Messages/NotifySubtitle.h>
#include <Messages/NotifyActorTeleport.h>
#include <Messages/NotifyActorValueChanges.h>
#include <Messages/NotifyActorMaxValueChanges.h>
#include <misc/ActorValueOwner.h>
#include <Messages/NotifyDeathStateChange.h>
#include <Forms/ActorValueInfo.h>
#include <cmath>
#include <atomic>
#include <string_view>

#include <World.h>
#include <Games/TES.h>

namespace
{
std::atomic_uint32_t s_nativeBrawlOpponent{};

// Native TESPackage::packData.packType is PKDT +4 (offset 24).
// CommonLibSSE-NG ActorPackage: lock +0, package +8, actual target +18.
// AIProcess::GetRunningPackage prefers middleHigh.runOncePackage (+58)
// over currentPackage (+18). Observe these native values without calling
// or reconstructing alarm, crime records, targets or packages.
uint8_t NativePackageType(const TESPackage* package) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if(package)
    {
        uint8_t type{};
        std::memcpy(&type,reinterpret_cast<const uint8_t*>(package)+0x24,sizeof(type));
        return type;
    }
#endif
    return 0xff;
}
bool HasNativeCrimePackage(Actor* actor,const Actor* player) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    static_assert(offsetof(AIProcess,packageLock)==0x18 && offsetof(AIProcess,package)==0x20);
    struct PackageObservation {bool Present{};uint8_t Type{0xff};uint32_t Target{};};
    const auto observe=[](void* block) noexcept
    {
        PackageObservation observed{};
        if(!block)return observed;
        auto* bytes=static_cast<uint8_t*>(block);
        // Same engine lock used by this native ActorPackage. Copy only
        // scalar values; no Papyrus, handle lookup or network call under it.
        BSSpinLockGuard lock(*reinterpret_cast<BSSpinLock*>(bytes));
        TESPackage* package{};
        std::memcpy(&package,bytes+0x08,sizeof(package));
        if(!package)return observed;
        observed.Present=true;
        observed.Type=NativePackageType(package);
        if(GuardReaction::IsCrimeInterrupt(observed.Type))
            std::memcpy(&observed.Target,bytes+0x18,sizeof(observed.Target));
        return observed;
    };
    auto* process=actor?actor->currentProcess:nullptr;
    if(!process||!player)return false;
    auto observed=process->middleProcess?observe(reinterpret_cast<uint8_t*>(process->middleProcess)+0x58):PackageObservation{};
    if(!observed.Present)observed=observe(reinterpret_cast<uint8_t*>(process)+0x18);
    return observed.Target&&GuardReaction::NativePackageEvidence(observed.Type,
        TESObjectREFR::GetByHandle(observed.Target)==player);
#else
    return false;
#endif
}
// Observe actual native reactions, including warnings before bounty or
// combat starts. Never replay StealAlarm, ModCrimeGold, arrest dialogue
// or a witness record. Native AI continues on the originating client.
bool HasNativeGuardReaction(World& world,Actor* actor) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    auto* player=PlayerCharacter::Get();
    if (!player||!actor||actor==player||actor->IsTemporary()||actor->IsDead()||
        actor->IsDeleted()||actor->IsDisabled()||actor->IsStillLoading()||
        !actor->currentProcess||!actor->GetNiNode()||!actor->GetExtension()||
        actor->GetExtension()->IsPlayer()||actor->IsMount()||actor->IsPlayerSummon()||
        actor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None||
        player->IsDead()||player->actorState.IsBleedingOut()||!player->currentProcess||
        !player->GetNiNode()||world.IsLoadingSave()) return false;
    auto* cell=actor->GetParentCellEx();
    auto* playerCell=player->GetParentCellEx();
    if(!cell||!playerCell||!cell->IsAttached()||!playerCell->IsAttached())return false;
    const auto* space=actor->GetWorldSpace();
    const auto* playerSpace=player->GetWorldSpace();
    if(space!=playerSpace)return false;
    bool inRange=false;
    if(space)
    {
        if(!std::isfinite(actor->position.x)||!std::isfinite(actor->position.y)||
           !std::isfinite(player->position.x)||!std::isfinite(player->position.y))return false;
        const auto origin=GridCellCoords::CalculateGridCellCoords(player->position.x,player->position.y);
        const auto target=GridCellCoords::CalculateGridCellCoords(actor->position.x,actor->position.y);
        inRange=GridCellCoords::IsCellInGridCell(target,origin,false);
    }
    if(!GuardReaction::LocalScope(true,cell==playerCell,true,space!=nullptr,inRange))return false;
    const auto& party=world.GetPartyService();
    if (!party.IsInParty()||party.GetPartyMembers().size()!=2) return false;
    // A real native alarm/warning package addressed to this player is
    // sufficient even for a civilian and before a fine is assessed.
    if(HasNativeCrimePackage(actor,player))return true;
    const bool target=actor->IsInCombat()&&actor->GetCombatTarget()==player;
    bool arrest=false;
    const auto* menu=MenuTopicManager::Get();
    if (!target&&menu&&menu->menuOpen&&menu->IsCurrentSpeaker(actor->GetHandle()))
    {
        auto* ui=UI::Get();
        auto* game=GameVM::Get();
        if (ui&&ui->GetMenuOpen(BSFixedString("Dialogue Menu"))&&game&&game->virtualMachine)
        {
            const auto method=world.ctx().at<PapyrusService>().Get("Actor","IsArrested");
            arrest=method&&PapyrusFunction<bool,Actor>{method}(player);
        }
    }
    if (!target&&!arrest) return false;
    auto* game=GameVM::Get();
    if (!game||!game->virtualMachine) return false;
    auto& papyrus=world.ctx().at<PapyrusService>();
    const auto isGuard=papyrus.Get("Actor","IsGuard");
    const auto crimeFaction=papyrus.Get("Actor","GetCrimeFaction");
    const auto crimeGold=papyrus.Get("Faction","GetCrimeGold");
    if (!isGuard||!crimeFaction||!crimeGold||
        !PapyrusFunction<bool,Actor>{isGuard}(actor)) return false;
    auto* faction=PapyrusFunction<TESFaction*,Actor>{crimeFaction}(actor);
    if (!faction||faction->formType!=static_cast<FormType>(0x0B)) return false;
    const auto bounty=PapyrusFunction<int32_t,TESFaction>{crimeGold}(faction);
    return GuardReaction::LocalEvidence(target,arrest,true,true,bounty);
#else
    return false;
#endif
}

// Native alias layout already verified by the donor for 1.6.1170. Resolve
// the actual running quest's Opponent alias, not a catalog of brawl NPCs.
struct NativeBrawlAlias
{
    virtual ~NativeBrawlAlias()=default;
    virtual bool Load(void*)=0;
    virtual void InitItem(TESForm*)=0;
    virtual const BSFixedString& QType() const=0;
    BSFixedString Name;
    TESQuest* Owner;
    uint32_t Id,Flags;
    uint16_t FillType,Pad22;
    uint32_t Pad24;
};
static_assert(sizeof(NativeBrawlAlias)==0x28);
static_assert(offsetof(NativeBrawlAlias,Id)==0x18);
Actor* ResolveNativeBrawlOpponent() noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    auto* quest=Cast<TESQuest>(TESForm::GetById(0x47AE6)); // DGIntimidateQuest
    if (!quest || quest->IsStopped() || !quest->aliases.data || quest->aliases.length>quest->aliases.capacity || quest->aliases.length>128) return nullptr;
    for (auto* raw:quest->aliases)
    {
        const auto* alias=static_cast<NativeBrawlAlias*>(raw);
        const auto* name=alias && alias->Owner==quest?alias->Name.AsAscii():nullptr;
        if (!name || _stricmp(name,"Opponent")!=0) continue;
        const auto* type=alias->QType().AsAscii();
        if (type && std::string_view(type)=="Ref") return Cast<Actor>(quest->GetAliasedRef(alias->Id));
    }
#endif
    return nullptr;
}

// Initial remote life state is not proof of a shared kill. Protect only a
// placed reference actually assigned to a required native quest alias.
// Never infer that every actor of the same base, faction or race is needed.
bool HasLocalQuestLifeConflict(Actor* actor,bool remoteDead) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    auto* player=PlayerCharacter::Get();
    if (!actor||!player||actor==player||actor->IsTemporary()||actor->IsDeleted()||
        actor->IsDead()==remoteDead) return false;
    for (const auto& entry:player->objectives)
    {
        auto* quest=entry.instance?entry.instance->quest:nullptr;
        if (!quest||QuestService::IsNonSyncableQuest(quest)||(quest->flags&TESQuest::Failed)) continue;
        // A live quest can still need this actor. A dead local actor in a
        // completed quest must not be resurrected just to match an older ESS.
        if (quest->IsStopped()&&(!(quest->flags&TESQuest::Completed)||!actor->IsDead())) continue;
        if ((quest->flags&TESQuest::Completed)&&!actor->IsDead()) continue;
        const auto& aliases=quest->aliases;
        if (!aliases.data||aliases.length>aliases.capacity||aliases.length>128) continue;
        for (auto* raw:aliases)
        {
            auto* alias=static_cast<NativeBrawlAlias*>(raw);
            if (!alias||alias->Owner!=quest||(alias->Flags&2u)) continue;
            const auto* type=alias->QType().AsAscii();
            if (type&&std::string_view(type)=="Ref"&&quest->GetAliasedRef(alias->Id)==actor)
                return true;
        }
    }
#endif
    return false;
}

// Only resolve cells the engine has already attached in the player's world.
TESObjectCELL* ReplicaCell(World& world,const GameId& id,const GameId& space,const glm::vec3& position) noexcept
{
    auto* player=PlayerCharacter::Get();
    auto* current=player?player->GetParentCellEx():nullptr;
    if (!current) return nullptr;
    if (!current->worldspace)
    {
        if (space || !id || world.GetModSystem().GetGameId(id)!=current->formID) return nullptr;
        return current->IsAttached()?current:nullptr;
    }
    if (!space || world.GetModSystem().GetGameId(space)!=current->worldspace->formID) return nullptr;
    auto* cell=id?Cast<TESObjectCELL>(TESForm::GetById(world.GetModSystem().GetGameId(id))):nullptr;
    if (!cell)
    {
        const auto coords=GridCellCoords::CalculateGridCellCoords(position.x,position.y);
        auto* mods=ModManager::Get();
        if (!mods) return nullptr;
        cell=mods->GetCellFromCoordinates(coords.X,coords.Y,current->worldspace,false);
    }
    return cell && cell->worldspace==current->worldspace && cell->IsAttached()?cell:nullptr;
}
Actor* ReadyPlacedReplica(World& world,const GameId& form) noexcept
{
    auto* actor=Cast<Actor>(TESForm::GetById(world.GetModSystem().GetGameId(form)));
    return actor && !actor->IsDeleted() && actor->GetExtension() && !actor->IsDisabled() && !actor->IsStillLoading()?actor:nullptr;
}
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
    m_followerConnection=m_dispatcher.sink<NotifyFollowerState>().connect<&CharacterService::OnFollowerState>(this);

    m_subtitleEventConnection = m_dispatcher.sink<SubtitleEvent>().connect<&CharacterService::OnSubtitleEvent>(this);
    m_subtitleSyncConnection = m_dispatcher.sink<NotifySubtitle>().connect<&CharacterService::OnNotifySubtitle>(this);

    m_actorTeleportConnection = m_dispatcher.sink<NotifyActorTeleport>().connect<&CharacterService::OnNotifyActorTeleport>(this);

    m_partyJoinedConnection = aDispatcher.sink<PartyJoinedEvent>().connect<&CharacterService::OnPartyJoinedEvent>(this);
}

void CharacterService::DeleteRemoteEntityComponents(entt::entity aEntity) const noexcept
{
    m_world.remove<FaceGenComponent, InterpolationComponent, RemoteAnimationComponent, RemoteComponent, CacheComponent, WaitingFor3D, PlayerComponent>(aEntity);
}

bool CharacterService::KeepLocalQuestActor(Actor* actor,uint32_t serverId,bool remoteDead) const noexcept
{
    if (!actor||actor->IsTemporary()||actor==PlayerCharacter::Get()) return false;
    if (auto it=m_localQuestActors.find(actor->formID);it!=m_localQuestActors.end())
    {
        it->second=serverId;
        return true;
    }
    if (!m_world.GetPartyService().IsInParty()||!HasLocalQuestLifeConflict(actor,remoteDead)) return false;
    // No clone, no life-state mutation, no new authority on the server.
    // This local reference simply never enters the remote actor pipeline.
    m_localQuestActors.emplace(actor->formID,serverId);
    actor->GetExtension()->SetRemote(false);
    spdlog::info("STM quest actor {:X}: retaining incompatible initial native life state (local dead={}, remote dead={})",
        actor->formID,actor->IsDead(),remoteDead);
    return true;
}

void CharacterService::DeclineOwnership(const uint32_t aServerId, const uint32_t aOwnershipEpoch) const noexcept
{
    RequestOwnershipTransfer request{};
    request.ServerId = aServerId;
    request.OwnershipEpoch = aOwnershipEpoch;
    request.Reason = OwnershipReleaseReason::DeclineGrant;
    SendRelease(request);
}

void CharacterService::SendRelease(const RequestOwnershipTransfer& request) const noexcept
{
    if (!m_transport.IsOnline() || !request.OwnershipEpoch) return;
    if (const auto it=m_pendingReleases.find(request.ServerId);
        it!=m_pendingReleases.end() && it->second.OwnershipEpoch>request.OwnershipEpoch) return;
    if (m_transport.Send(request)) m_pendingReleases.erase(request.ServerId);
    else
    {
        if (m_pendingReleases.empty()) m_releaseRetry=std::chrono::steady_clock::now()+std::chrono::seconds(1);
        m_pendingReleases.insert_or_assign(request.ServerId,request);
    }
}

void CharacterService::RetryReleases() const noexcept
{
    if (m_pendingReleases.empty() || !m_transport.IsOnline()) return;
    const auto now=std::chrono::steady_clock::now();
    if (now<m_releaseRetry) return;
    m_releaseRetry=now+std::chrono::seconds(1);
    std::erase_if(m_pendingReleases,[this](const auto& entry){return m_transport.Send(entry.second);});
}

void CharacterService::ReconcileActorData(
    const entt::entity aEntity, Actor* apActor, const uint32_t aOwnershipEpoch, const ActorData& acActorData, const bool aApplyInventory, const bool aIsLocalOwner) noexcept
{
    if (auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(aEntity))
    {
        pWaitingFor3D->SpawnRequest.InitialActorValues = acActorData.InitialActorValues;
        pWaitingFor3D->SpawnRequest.InventoryContent = acActorData.InitialInventory;
        pWaitingFor3D->SpawnRequest.IsDead = acActorData.IsDead;
        pWaitingFor3D->SpawnRequest.IsWeaponDrawn = acActorData.IsWeaponDrawn;
        pWaitingFor3D->SpawnRequest.OwnershipEpoch = aOwnershipEpoch;
        // The server's inventory already contains them.
        pWaitingFor3D->PendingEquipmentChanges.clear();
        pWaitingFor3D->PendingDrops.clear();
        // NPC state is applied once to the finished native reference by
        // RunRemoteUpdates. Players retain their existing immediate value path.
        if (!pWaitingFor3D->SpawnRequest.IsPlayer) return;
    }

    if (!apActor || apActor->IsDeleted() || !apActor->GetExtension())
        return;

    const auto formId=apActor->formID;
    const auto current=[&]{
        return !m_world.IsWorldResetPending() && m_world.valid(aEntity) &&
            TESForm::GetById(formId)==apActor && !apActor->IsDeleted() && apActor->GetExtension();
    };
    apActor->SetActorValues(acActorData.InitialActorValues);
    if (!current()) return;

    const bool placedCorpse=!apActor->IsTemporary()&&!apActor->GetExtension()->IsPlayer()&&
        acActorData.IsDead;
    if (aApplyInventory&&!placedCorpse)
    {
        const Inventory currentInventory = apActor->GetActorInventory();
        if (currentInventory.Entries != acActorData.InitialInventory.Entries || currentInventory.CurrentMagicEquipment != acActorData.InitialInventory.CurrentMagicEquipment)
        {
            apActor->SetActorInventory(acActorData.InitialInventory);
            if (!current()) return;
        }
    }

    if (apActor->IsDead() != acActorData.IsDead)
    {
        if (acActorData.IsDead)
        {
            spdlog::info("Killing actor {:X} to match server state, local owner: {}", apActor->formID, aIsLocalOwner);
            apActor->Kill();
        }
        else if (apActor->GetExtension()->IsRemote())
        {
            spdlog::info("Applying confirmed live state without resetting actor {:X}",apActor->formID);
            apActor->RestoreRemoteLife();
        }
        if (!current()) return;
    }

    if(aApplyInventory&&placedCorpse&&apActor->IsDead())
    {
        auto& objects=m_world.ctx().at<ObjectService>();
        if(PendingInventorySave::Has(apActor->formID))objects.RestorePendingCorpse(apActor);
        else objects.ApplySharedCorpseInventory(apActor,acActorData.InitialInventory);
        if (!current()) return;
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
    if (!pExtension || pExtension->IsRemotePlayer())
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

    if (!pActor || pActor->IsDeleted() || !pActor->GetExtension())
    {
        m_world.ctx().at<DiscoveryService>().ForgetUnresolvedActor(acEvent.FormId);
        return;
    }
    if (acEvent.FormId == 0x14)
    {
        pActor->GetExtension()->SetPlayer(true);
    }

    entt::entity entity;

    const auto view = m_world.view<RemoteComponent>();
    const auto it = std::find_if(
        std::begin(view), std::end(view),
        [&acEvent, view, pActor](entt::entity entity)
        {
            auto& remoteComponent = view.get<RemoteComponent>(entity);
            return remoteComponent.CachedRefId == acEvent.FormId &&
                (!remoteComponent.SpawnHandle || remoteComponent.SpawnHandle==pActor->GetHandle().handle.iBits);
        });

    if (it != std::end(view))
    {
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
    FinishLeveledConform(acEvent.FormId,true);

    auto view = m_world.view<FormIdComponent>();
    const auto entityIt = std::find_if(view.begin(), view.end(), [view, formId = acEvent.FormId](auto aEntity) { return view.get<FormIdComponent>(aEntity).Id == formId; });

    if (entityIt == view.end())
    {
        spdlog::error("Actor to remove not found in form ids map {:X}", acEvent.FormId);
        return;
    }

    const auto cId = *entityIt;
    m_deferredAssignments.erase(cId);

    auto& formIdComponent = view.get<FormIdComponent>(cId);
    CancelServerAssignment(*entityIt, formIdComponent.Id);

    // Cancel can delete a native actor. Keep a pending assignment cookie
    // for a late reply, but no detached faction cache or player identity.
    if (!m_world.valid(cId)) return;
    m_world.remove<EarlyAnimationBufferComponent,CacheComponent,PlayerComponent>(cId);

    if (m_world.all_of<FormIdComponent>(cId))
        m_world.remove<FormIdComponent>(cId);

    if (m_world.orphan(cId))
        m_world.destroy(cId);

    spdlog::info("Actor removed, form id: {:X}", acEvent.FormId);
}

void CharacterService::OnUpdate(const UpdateEvent& acUpdateEvent) noexcept
{
    if (!m_transport.IsOnline()) return;
    RunSpawnUpdates();
    RunNativeBrawlUpdates();
    RunNativeFollowerUpdates();
    ObserveNativeDialogue();
    RunDialogueOutcomeUpdates();
    RetryReleases();
    RunPendingOwnershipGrants();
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
        if (!m_world.valid(entity) || !m_world.all_of<FormIdComponent>(entity)) continue;
        // A local FF reference can be a real encounter from the save.
        // Discovery uses the same assignment path before and after connecting.
        ProcessNewEntity(entity);
    }
}

// A custom clone can leave interest before discovery attaches FormIdComponent.
static Actor* PendingClone(const RemoteComponent* remote) noexcept
{
    if (!remote || !remote->SpawnHandle || !remote->CachedRefId) return nullptr;
    auto* actor=Cast<Actor>(TESForm::GetById(remote->CachedRefId));
    if (!actor || actor==PlayerCharacter::Get() || actor->IsDeleted() || !actor->IsTemporary() ||
        !actor->GetExtension() || !actor->GetExtension()->IsRemote() ||
        actor->GetHandle().handle.iBits!=remote->SpawnHandle) return nullptr;
    return actor;
}

void CharacterService::OnDisconnected(const DisconnectedEvent& acDisconnectedEvent) noexcept
{
    m_cachedExperience=0.f;
    s_nativeBrawlOpponent.store(0,std::memory_order_release);
    m_brawlClaimId=m_brawlClaimEpoch=0;
    m_modTeammates.clear();
    m_nativeFollower=m_followerClaimId=m_followerClaimEpoch=0;
    m_followerPoll={};
    m_followerReportKnown=false;
    m_reportedFollower={};
    { std::lock_guard lock(m_followerMutex); m_foreignFollowers.clear(); }
    m_hire={};
    m_outcome={};
    m_dialogueSession={};m_peerDialogue={};
    m_weaponDrawUpdates.clear();
    m_pendingCellSpawns.clear();
    m_pendingOwnershipGrants.clear();
    m_pendingReleases.clear();
    m_replicaRequests.clear();
    m_deferredAssignments.clear();
    m_localQuestActors.clear();
    m_seenLeveled.clear();
    if (acDisconnectedEvent.WorldReplaced)
    {
        m_pendingLeveledConforms.clear();
        return; // World clears ECS tracking, never the replacement world's native actors
    }
    while (!m_pendingLeveledConforms.empty())
        FinishLeveledConform(m_pendingLeveledConforms.begin()->first,true);
    auto remoteView = m_world.view<RemoteComponent>();
    for (auto entity : remoteView)
    {
        const auto& remote=remoteView.get<RemoteComponent>(entity);
        auto pActor=Cast<Actor>(TESForm::GetById(remote.CachedRefId));
        if (!pActor || !pActor->GetExtension() || !pActor->GetExtension()->IsRemote())
            continue;

        if (pActor->IsTemporary())
        {
            if (PendingClone(&remote)==pActor) pActor->Delete();
        }
        else
            pActor->GetExtension()->SetRemote(false);
    }

    m_world.clear<WaitingForAssignmentComponent, LocalComponent, RemoteComponent>();
}

namespace
{
bool NativeActorInventoryReady(Actor* actor) noexcept
{
    if (!actor || actor->IsDeleted() || actor->IsStillLoading()) return false;
    auto* cell=actor->GetParentCellEx();
    if (!cell || !cell->IsAttached()) return false;
    auto* changes=actor->GetContainerChanges();
    return changes && changes->entries;
}
bool CanApplyCorpseSnapshot(World& world,const Inventory& inventory) noexcept
{
    auto& mods=world.GetModSystem();
    for (const auto& entry:inventory.Entries)
    {
        if (entry.Count<=0 || !entry.BaseId || !TESForm::GetById(mods.GetGameId(entry.BaseId))) return false;
        if (entry.ExtraEnchantId.ModId==0xffffffffu)
        {
            if (!entry.HasResolvedEnchantEffects()) return false;
            for (const auto& effect:entry.EnchantData.Effects)
                if (!TESForm::GetById(mods.GetGameId(effect.EffectId))) return false;
        }
        else if (entry.ExtraEnchantId && !TESForm::GetById(mods.GetGameId(entry.ExtraEnchantId))) return false;
        if (entry.ExtraPoisonId && !TESForm::GetById(mods.GetGameId(entry.ExtraPoisonId))) return false;
    }
    return true;
}
// The local component's construction samples the native actor now, but
// the server still has its earlier assignment/handoff snapshot. Compare
// known server values against the native result at the next ordinary poll.
void RememberServerActorValues(ActorValuesComponent& component,const ActorValues& server) noexcept
{
    for (const auto& [id,value]:server.ActorValuesList)
        component.CurrentActorValues.ActorValuesList[id]=value;
    for (const auto& [id,value]:server.ActorMaxValuesList)
        component.CurrentActorValues.ActorMaxValuesList[id]=value;
}
bool SameInventory(const Inventory& lhs,const Inventory& rhs) noexcept
{
    return lhs.CurrentMagicEquipment==rhs.CurrentMagicEquipment &&
        std::is_permutation(lhs.Entries.begin(),lhs.Entries.end(),rhs.Entries.begin(),rhs.Entries.end());
}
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
    auto& waiting=view.get<WaitingForAssignmentComponent>(cEntity);
    const bool isCancelled=waiting.Cancelled;
    const auto reportedReset=waiting.ResetGenerationAtRequest;
    auto corpseAtRequest=std::move(waiting.CorpseInventoryAtRequest);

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
        // The entity retired before its queued response could be sent.
        if (m_world.all_of<FormIdComponent>(cEntity)) m_deferredAssignments.insert(cEntity);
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
    if (!pActor || !pActor->GetExtension())
    {
        if (acMessage.Owner)
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);

        spdlog::warn("Deferred assignment for actor {:X} because form {:X} is unavailable", acMessage.ServerId, formIdComponent->Id);
        // Keep the discovered entity but not the old assignment.
        m_deferredAssignments.insert(cEntity);
        return;
    }

    if (m_localQuestActors.count(pActor->formID)||
        (!acMessage.Owner&&KeepLocalQuestActor(pActor,acMessage.ServerId,acMessage.IsDead)))
    {
        m_localQuestActors[pActor->formID]=acMessage.ServerId;
        if (acMessage.Owner) DeclineOwnership(acMessage.ServerId,acMessage.OwnershipEpoch);
        m_world.remove<EarlyAnimationBufferComponent,CacheComponent>(cEntity);
        pActor->GetExtension()->SetRemote(false);
        return;
    }

    // A newly accepted assignment supersedes an unsent unload for this actor.
    if (const auto it=m_pendingReleases.find(acMessage.ServerId);
        it!=m_pendingReleases.end() && it->second.OwnershipEpoch<=acMessage.OwnershipEpoch)
        m_pendingReleases.erase(it);
    const auto seen=m_seenLeveled.find(pActor->formID);
    const bool unreportedReset=seen!=m_seenLeveled.end()&&UnreportedOwnedReset(
        acMessage.Owner,seen->second.Reset,seen->second.Generation,reportedReset,acMessage.LeveledGeneration);
    if(!unreportedReset)RememberLeveledGeneration(pActor->formID,acMessage.LeveledGeneration);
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
        if (auto* values=m_world.try_get<ActorValuesComponent>(cEntity))
            RememberServerActorValues(*values,acMessage.AllActorValues);
        if(unreportedReset)
        {
            // The old request did not report this reset. Keep the actual
            // native instance; the regular local update will report it
            // once its new pick is ready. Do not publish the new inventory
            // as if it still belonged to the old incarnation here.
            pActor->GetExtension()->SetRemote(false);
            return;
        }
        if (!pActor->IsTemporary() && acMessage.LeveledNpcPickId && acMessage.LeveledGeneration)
            ApplyLeveledNpcPick(pActor,acMessage.LeveledNpcPickId);
        const bool rebuilding=m_pendingLeveledConforms.find(pActor->formID)!=m_pendingLeveledConforms.end();
        // A reactivated encounter can receive the earlier pick rather than
        // an echo of its new local roll. Use the same native bounded rebuild.
        pActor->GetExtension()->SetRemote(rebuilding);
        if (rebuilding) return;

        // The hooks can't send inventory changes without a LocalComponent, so anything that changed while the request was
        // in flight (e.g. the outfit being equipped as the actor loads) is missing on the server. Send the whole inventory.
        Inventory currentInventory = pActor->GetActorInventory();
        if (acMessage.RestoredCorpseInventory && corpseAtRequest && pActor->IsDead() &&
            !pActor->IsTemporary() && NativeActorInventoryReady(pActor) &&
            SameInventory(currentInventory,*corpseAtRequest) &&
            CanApplyCorpseSnapshot(m_world,acMessage.CurrentInventory) &&
            CanApplyCorpseSnapshot(m_world,currentInventory))
        {
            // This response is the latest actual shared corpse, not our
            // request echoed by the server. Do not overwrite it with an
            // older locally saved copy. Never resurrect/kill/reset here.
            if (!SameInventory(currentInventory,acMessage.CurrentInventory))
            {
                const auto actorId=pActor->formID;
                if (!m_world.ctx().at<ObjectService>().ApplySharedCorpseInventory(pActor,acMessage.CurrentInventory))
                    spdlog::warn("STM corpse {:X}: native inventory recovery remains unresolved",actorId);
            }
        }
        else if (acMessage.RestoredCorpseInventory)
            spdlog::warn("STM corpse {:X}: native state changed or is not ready; retaining local state",pActor->formID);
        // An unsuccessful or ambiguous corpse restoration must not
        // replace the known shared corpse with an old or unready local
        // snapshot. Ordinary owner synchronization stays unchanged.
        if (!acMessage.RestoredCorpseInventory && !SameInventory(currentInventory,acMessage.CurrentInventory))
        {
            spdlog::info("Inventory of local actor {:X} differs from assignment, sending actual native state to server", pActor->formID);

            RequestInventorySnapshot request{};
            request.ServerId = acMessage.ServerId;
            request.OwnershipEpoch = acMessage.OwnershipEpoch;
            request.CurrentInventory = currentInventory;
            request.HasNativeInventory=NativeActorInventoryReady(pActor);
            m_transport.Send(request);
        }
    }
    else
    {
        spdlog::info("Received remote actor, form id: {:X}, isweapondrawn: {}", pActor->formID, acMessage.IsWeaponDrawn);

        m_world.emplace_or_replace<RemoteComponent>(cEntity, acMessage.ServerId, formIdComponent->Id, acMessage.OwnershipEpoch);

        pActor->GetExtension()->SetRemote(true);

        m_world.remove<EarlyAnimationBufferComponent>(cEntity);
        InterpolationSystem::Setup(m_world, cEntity).Position=acMessage.Position;
        AnimationSystem::Setup(m_world, cEntity);
        AnimationSystem::AddActionsForReplay(m_world.get<RemoteAnimationComponent>(cEntity), acMessage.ActionsToReplay);

#if (!IS_MASTER)
        m_world.emplace_or_replace<ReplayedActionsDebugComponent>(cEntity, acMessage.ActionsToReplay);
#endif

        ApplyLeveledNpcPick(pActor,acMessage.LeveledNpcPickId);
        if (m_pendingLeveledConforms.find(pActor->formID)!=m_pendingLeveledConforms.end())
        {
            CharacterSpawnRequest spawn{};
            spawn.ServerId=acMessage.ServerId;
            spawn.OwnershipEpoch=acMessage.OwnershipEpoch;
            spawn.CellId=acMessage.CellId;
            spawn.WorldSpaceId=acMessage.WorldSpaceId;
            spawn.Position=acMessage.Position;
            spawn.LeveledNpcPickId=acMessage.LeveledNpcPickId;
            spawn.LeveledGeneration=acMessage.LeveledGeneration;
            spawn.FactionsContent=pActor->GetFactions();
            spawn.InitialActorValues=acMessage.AllActorValues;
            spawn.InventoryContent=acMessage.CurrentInventory;
            spawn.IsDead=acMessage.IsDead;
            spawn.IsWeaponDrawn=acMessage.IsWeaponDrawn;
            spawn.ActionsToReplay=acMessage.ActionsToReplay;
            m_world.emplace_or_replace<WaitingFor3D>(cEntity,spawn);
        }
        else
        {
            const auto actorId=pActor->formID;
            const bool corpseRecovery=acMessage.RestoredCorpseInventory;
            if (corpseRecovery && corpseAtRequest && pActor->IsDead() && acMessage.IsDead &&
                SameInventory(pActor->GetActorInventory(),*corpseAtRequest))
            {
                if (!m_world.ctx().at<ObjectService>().ApplySharedCorpseInventory(pActor,acMessage.CurrentInventory))
                    spdlog::warn("STM corpse {:X}: saved reconciliation remains unresolved",actorId);
                if (m_world.IsWorldResetPending() || !m_world.valid(cEntity) ||
                    TESForm::GetById(actorId)!=pActor || pActor->IsDeleted()) return;
            }
            ReconcileActorData(cEntity,pActor,acMessage.OwnershipEpoch,actorData,!corpseRecovery,false);
            if (m_world.IsWorldResetPending() || !m_world.valid(cEntity) ||
                TESForm::GetById(actorId)!=pActor || pActor->IsDeleted()) return;
        }

        if (auto* cell=ReplicaCell(m_world,acMessage.CellId,acMessage.WorldSpaceId,acMessage.Position);
            cell && !pActor->IsStillLoading() &&
            (pActor->GetParentCellEx()!=cell || !NativeFurniture::Occupied(pActor)))
            pActor->MoveTo(cell,acMessage.Position);


    }
}

void CharacterService::OnCharacterSpawn(const CharacterSpawnRequest& acMessage) const noexcept
{
    if (acMessage.OwnershipEpoch == 0)
    {
        spdlog::warn("Ignored spawn for actor {:X} because the ownership epoch is invalid", acMessage.ServerId);
        return;
    }

    // Reject obsolete snapshots before readiness checks or erasing an
    // existing deferred spawn. Readiness is not evidence of a newer epoch.
    if (const auto entity=Utils::FindEntityByServerId(acMessage.ServerId); entity)
    {
        if (m_world.any_of<LocalComponent>(*entity)) return;
        if (const auto* remote=m_world.try_get<RemoteComponent>(*entity);
            remote&&acMessage.OwnershipEpoch<remote->OwnershipEpoch) return;
    }
    if (const auto pending=m_pendingCellSpawns.find(acMessage.ServerId);
        pending!=m_pendingCellSpawns.end()&&acMessage.OwnershipEpoch<pending->second.Request.OwnershipEpoch) return;
    if (const auto grant=m_pendingOwnershipGrants.find(acMessage.ServerId);grant!=m_pendingOwnershipGrants.end())
    {
        if (acMessage.OwnershipEpoch<grant->second.Message.OwnershipEpoch) return;
        if (acMessage.OwnershipEpoch>grant->second.Message.OwnershipEpoch) m_pendingOwnershipGrants.erase(grant);
    }
    // Do not feed an excluded reference into movement, inventory, factions,
    // health, leveled-conform or ownership reconciliation.
    if (acMessage.FormId&&!acMessage.IsPlayer)
    {
        const auto form=m_world.GetModSystem().GetGameId(acMessage.FormId);
        if (auto it=m_localQuestActors.find(form);it!=m_localQuestActors.end())
        {
            it->second=acMessage.ServerId;
            m_pendingCellSpawns.erase(acMessage.ServerId);
            m_replicaRequests.erase(acMessage.ServerId);
            return;
        }
        // An existing replica has live authority evidence; only the initial
        // admission of a placed reference is eligible for the exception.
        if (!Utils::FindEntityByServerId(acMessage.ServerId))
            if (auto* actor=ReadyPlacedReplica(m_world,acMessage.FormId);actor&&!actor->GetExtension()->IsRemote())
            {
                bool local=false;
                auto locals=m_world.view<FormIdComponent,LocalComponent>();
                for (auto entity:locals)
                    if (locals.get<FormIdComponent>(entity).Id==form) {local=true;break;}
                if (!local&&KeepLocalQuestActor(actor,acMessage.ServerId,acMessage.IsDead))
                {
                    m_pendingCellSpawns.erase(acMessage.ServerId);
                    m_replicaRequests.erase(acMessage.ServerId);
                    return;
                }
            }
    }
    auto* spawnCell=ReplicaCell(m_world,acMessage.CellId,acMessage.WorldSpaceId,acMessage.Position);
    if (!spawnCell || (acMessage.FormId && !ReadyPlacedReplica(m_world,acMessage.FormId)))
    {
        const auto it=m_pendingCellSpawns.find(acMessage.ServerId);
        if (it!=m_pendingCellSpawns.end())
        {
            if (acMessage.OwnershipEpoch>=it->second.Request.OwnershipEpoch) it->second.Request=acMessage;
        }
        else if (m_pendingCellSpawns.size()<512)
        {
            m_pendingCellSpawns.emplace(acMessage.ServerId,PendingCellSpawn{acMessage,m_world.GetTick()+5000});
            RuntimeDiagnostics::RecordLazy("npc_spawn_deferred",[&]{return fmt::format(
                "entity={} epoch={} base={} mod={} cell={} cell_mod={}",acMessage.ServerId,acMessage.OwnershipEpoch,
                acMessage.FormId.BaseId,acMessage.FormId.ModId,acMessage.CellId.BaseId,acMessage.CellId.ModId);});
        }
        return;
    }
    m_pendingCellSpawns.erase(acMessage.ServerId);
    m_replicaRequests.erase(acMessage.ServerId);
    auto remoteView = m_world.view<RemoteComponent>();
    const auto remoteItor = std::find_if(std::begin(remoteView), std::end(remoteView), [remoteView, Id = acMessage.ServerId](auto entity) { return remoteView.get<RemoteComponent>(entity).Id == Id; });

    if (remoteItor != std::end(remoteView))
    {
        auto& remoteComponent = remoteView.get<RemoteComponent>(*remoteItor);
        if (acMessage.OwnershipEpoch < remoteComponent.OwnershipEpoch) return;
        if (acMessage.FormId) RememberLeveledGeneration(remoteComponent.CachedRefId,acMessage.LeveledGeneration);
        if (acMessage.OwnershipEpoch == remoteComponent.OwnershipEpoch)
        {
            if (auto* waiting=m_world.try_get<WaitingFor3D>(*remoteItor))
            {
                waiting->SpawnRequest.CellId=acMessage.CellId;
                waiting->SpawnRequest.WorldSpaceId=acMessage.WorldSpaceId;
            }
            return;
        }

        // A transfer was missed, so the updates relayed since then were dropped as stale. Catch up from the spawn state.
        spdlog::info("Adopting ownership epoch {} for spawned actor {:X}, the transfer from epoch {} was missed", acMessage.OwnershipEpoch, acMessage.ServerId, remoteComponent.OwnershipEpoch);
        remoteComponent.OwnershipEpoch = acMessage.OwnershipEpoch;
        remoteComponent.LastHealth.reset();
        remoteComponent.PendingDeath.reset();
        remoteComponent.HasLifeSample=false;
        remoteComponent.LastCombatTick=remoteComponent.LastCombatArrival=0;
        remoteComponent.CombatMode=0;
        InterpolationSystem::Setup(m_world,*remoteItor).Position=acMessage.Position;
        AnimationSystem::Setup(m_world,*remoteItor);
        AnimationSystem::AddActionsForReplay(m_world.get<RemoteAnimationComponent>(*remoteItor),acMessage.ActionsToReplay);

        if (auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(*remoteItor))
        {
            // A newer epoch is a complete replacement snapshot. Do not mix
            // the former owner's weapon state, position or replay variables
            // into the native materialization of the new owner.
            pWaitingFor3D->SpawnRequest=acMessage;
            pWaitingFor3D->PendingEquipmentChanges.clear();
            pWaitingFor3D->PendingDrops.clear();
            if (const auto* form=m_world.try_get<FormIdComponent>(*remoteItor))
                if (auto* actor=Cast<Actor>(TESForm::GetById(form->Id))) ApplyLeveledNpcPick(actor,acMessage.LeveledNpcPickId);
        }
        else if (const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(*remoteItor))
        {
            if (Actor* pActor = Cast<Actor>(TESForm::GetById(pFormIdComponent->Id)))
            {
                if (pActor->GetParentCellEx()!=spawnCell) pActor->MoveTo(spawnCell,acMessage.Position);
                if (acMessage.FormId) ApplyLeveledNpcPick(pActor,acMessage.LeveledNpcPickId);
                if (m_pendingLeveledConforms.find(pActor->formID)!=m_pendingLeveledConforms.end() ||
                    (!acMessage.IsPlayer && (!pActor->GetNiNode() || pActor->IsStillLoading())))
                    m_world.emplace_or_replace<WaitingFor3D>(*remoteItor,acMessage);
                else if (!remoteComponent.FailedLeveledPick)
                {
                    // Do not install a new template's inventory on the old base.
                    InventoryService::ApplyRemoteInventory(m_world,*remoteItor,acMessage.InventoryContent);
                    pActor->SetActorValues(acMessage.InitialActorValues);
                    pActor->SetFactions(acMessage.FactionsContent);
                    if (!acMessage.IsPlayer && pActor->IsDead() != acMessage.IsDead)
                        acMessage.IsDead ? pActor->Kill() : pActor->RestoreRemoteLife();
                }
            }
        }

        return;
    }

    GamePtr<Actor> created;
    Actor* pActor = nullptr;

    std::optional<entt::entity> entity;

    // Custom forms
    if (acMessage.FormId == GameId{})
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
                m_world.destroy(*entity);
                return;
            }

            pNpc->Deserialize(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
        }
        else
        {
            // Players and npcs with temporary ref ids and base ids (usually random events)
            pNpc = TESNPC::Create(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
            FaceGenSystem::Setup(m_world, *entity, acMessage.FaceTints);
        }

        created = Actor::Create(pNpc);
        pActor = created;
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
        if(pActor->IsDead())m_world.ctx().at<ObjectService>().RestorePendingCorpse(pActor);
        // Submit known saved corpse state before first remote projection.
        if (acMessage.IsDead && pActor->IsDead() && !acMessage.IsPlayerSummon &&
            SavedInventoryEvidence::Known(pActor->formID) && !m_seenLeveled.contains(pActor->formID) &&
            NativeActorInventoryReady(pActor) &&
            !m_world.any_of<RemoteComponent,LocalComponent,WaitingForAssignmentComponent>(*entity))
        {
            m_world.emplace_or_replace<FormIdComponent>(*entity,pActor->formID);
            CacheSystem::Setup(m_world,*entity,pActor);
            RequestServerAssignment(*entity);
            if (m_world.all_of<WaitingForAssignmentComponent>(*entity)) return;
        }
    }

    if (!pActor)
    {
        spdlog::error("Actor object {:X} could not be created.", acMessage.ServerId);
        RuntimeDiagnostics::RecordLazy("npc_spawn_unavailable",[&]{return fmt::format(
            "entity={} epoch={} base={} mod={}",acMessage.ServerId,acMessage.OwnershipEpoch,
            acMessage.FormId.BaseId,acMessage.FormId.ModId);});
        if (!acMessage.FormId && entity) m_world.destroy(*entity);
        return;
    }

    spdlog::info("CharacterSpawnRequest, server id: {:X}, form id: {:X}, dead: {}", acMessage.ServerId, pActor->formID, acMessage.IsDead);

    // A native quest may deliberately disable a placed reference.
    // Wait for the native enable instead of overriding its state.

    pActor->GetExtension()->SetRemote(true);

    if (pActor->GetParentCellEx()!=spawnCell || !NativeFurniture::Occupied(pActor))
    {
        pActor->rotation.x = acMessage.Rotation.x;
        pActor->rotation.z = acMessage.Rotation.y;
        if (pActor->GetParentCellEx()!=spawnCell || glm::distance(static_cast<const glm::vec3&>(pActor->position),static_cast<const glm::vec3&>(acMessage.Position))>1.f)
            pActor->MoveTo(spawnCell, acMessage.Position);
    }
    pActor->GetExtension()->SetPlayer(acMessage.IsPlayer);
    // Resolve a placed actor's template before projecting any life state.
    if (acMessage.FormId != GameId{})
    {
        RememberLeveledGeneration(pActor->formID,acMessage.LeveledGeneration);
        ApplyLeveledNpcPick(pActor,acMessage.LeveledNpcPickId);
    }
    const bool rebuilding=m_pendingLeveledConforms.count(pActor->formID)!=0;
    if (!rebuilding) pActor->SetActorValues(acMessage.InitialActorValues);

    if (acMessage.IsPlayer)
    {
        pActor->SetIgnoreFriendlyHit(true);
        pActor->SetPlayerRespawnMode();
        m_world.emplace_or_replace<PlayerComponent>(*entity, acMessage.PlayerId);
    }

    if (!rebuilding && pActor->IsDead() != acMessage.IsDead)
        acMessage.IsDead ? pActor->Kill() : pActor->RestoreRemoteLife();

    spdlog::info("Spawn Request Is summon {}", acMessage.IsPlayerSummon);

    if (acMessage.IsPlayerSummon)
    {
        // Prevents remote summons agroing other players.
        pActor->SetCommandingActor(PlayerCharacter::Get()->GetHandle());
    }

    auto& spawned=m_world.emplace_or_replace<RemoteComponent>(*entity, acMessage.ServerId, pActor->formID, acMessage.OwnershipEpoch);
    if (!acMessage.FormId) spawned.SpawnHandle=pActor->GetHandle().handle.iBits;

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

void CharacterService::TryClaimNativeGuardReaction(entt::entity entity) const noexcept
{
    auto* remote=m_world.try_get<RemoteComponent>(entity);
    const auto* form=m_world.try_get<FormIdComponent>(entity);
    if(!m_transport.IsOnline()||!remote||!form||!remote->HasLifeSample||
       remote->NativeInteractionPriority||!remote->OwnershipEpoch||
       remote->GuardClaimEpoch==remote->OwnershipEpoch||remote->FailedLeveledPick||
       m_world.any_of<WaitingFor3D,LocalComponent>(entity)||m_pendingLeveledConforms.count(form->Id)||
       m_localQuestActors.contains(form->Id)||IsForeignFollower(form->Id))return;
    auto* actor=Cast<Actor>(TESForm::GetById(form->Id));
    if(!HasNativeGuardReaction(m_world,actor))return;
    RequestOwnershipClaim claim{};
    claim.ServerId=remote->Id;
    claim.ExpectedOwnershipEpoch=remote->OwnershipEpoch;
    claim.NativeGuard=true;
    const bool sent=m_transport.Send(claim);
    RuntimeDiagnostics::RecordLazy("guard_native_claim",[&]{return fmt::format(
        "player={} entity={} epoch={} form={} sent={}",m_transport.GetLocalPlayerId(),
        claim.ServerId,claim.ExpectedOwnershipEpoch,form->Id,sent);});
    if(sent)remote->GuardClaimEpoch=remote->OwnershipEpoch;
}

void CharacterService::OnReferencesMoveRequest(const ServerReferencesMoveRequest& acMessage) const noexcept
{
    // When it came off the network, not when this frame got to it. Otherwise a long frame on our side would look like
    // network jitter and make every remote actor play further behind for seconds.
    const double cArrivalTime = m_transport.GetMessageReceiveTime();

    auto view = m_world.view<RemoteComponent, InterpolationComponent>();

    for (const auto& [serverId, movement] : acMessage.Updates)
    {
        auto itor = std::find_if(std::begin(view), std::end(view), [serverId = serverId, view](entt::entity entity) { return view.get<RemoteComponent>(entity).Id == serverId; });

        if (itor == std::end(view))
        {
            if (std::any_of(m_localQuestActors.begin(),m_localQuestActors.end(),
                [serverId](const auto& entry){return entry.second&&entry.second==serverId;})) continue;
            const auto entity=Utils::FindEntityByServerId(serverId);
            if (movement.OwnershipEpoch && (!entity || !m_world.any_of<LocalComponent>(*entity)) &&
                !m_pendingCellSpawns.count(serverId) && !m_replicaRequests.count(serverId) &&
                m_replicaRequests.size()<512 && ReplicaCell(m_world,movement.CellId,movement.WorldSpaceId,movement.Position))
            {
                RequestOwnershipClaim request{};
                request.ServerId=serverId;
                request.ExpectedOwnershipEpoch=RequestOwnershipClaim::ReplicaOnly;
                if (m_transport.Send(request)) m_replicaRequests.emplace(serverId,m_world.GetTick()+1000);
            }
            continue;
        }

        const auto replicaEntity=*itor;
        auto& remote = view.get<RemoteComponent>(replicaEntity);
        if (!movement.OwnershipEpoch || remote.OwnershipEpoch != movement.OwnershipEpoch)
            continue;

        const auto previousTick=remote.HasLifeSample?remote.LastCombatTick:0;
        const bool freshLife=!remote.HasLifeSample || acMessage.Tick>remote.LastCombatTick;
        if (freshLife)
        {
            if (!remote.HasLifeSample || !movement.ConfirmedDead) remote.Corpse={};
            remote.LastCombatTick=acMessage.Tick;
            remote.LastCombatArrival=m_world.GetTick();
            // A new sample of unrelated combat must not refresh an old
            // attack on the party forever.
            remote.CombatMode=movement.CombatMode;
            if(!remote.HasLifeSample || remote.Drawn!=movement.Drawn)
            {
                remote.Drawn=movement.Drawn;
                remote.DrawPending=true;
            }
            if(!remote.HasLifeSample || remote.ConfirmedDead!=movement.ConfirmedDead)
            {
                remote.ConfirmedDead=movement.ConfirmedDead;
                remote.FirstDeathArrival=remote.LastCombatArrival;
                remote.DeathRetried=false;
            }
            if(!remote.HasLifeSample || remote.BleedingOut!=movement.BleedingOut)
                remote.BleedRetryAt=0;
            remote.BleedingOut=movement.BleedingOut;
            remote.HasLifeSample=true;
            const bool priority=movement.NativeGuard||movement.NativeBrawl||movement.NativeFollower;
            // A previously rejected claim may become relevant only when
            // the actual owner's native priority has ended. Do not retry
            // every frame or take a guard from an active interaction.
            if(priority)remote.GuardClaimEpoch=0;
            remote.NativeInteractionPriority=priority;
            remote.NativeBrawlPriority=movement.NativeBrawl;
            TryClaimNativeGuardReaction(replicaEntity);
            if (!m_world.valid(replicaEntity) || !view.contains(replicaEntity) ||
                view.get<RemoteComponent>(replicaEntity).OwnershipEpoch!=movement.OwnershipEpoch) continue;
        }
        auto& interpolationComponent = view.get<InterpolationComponent>(replicaEntity);
        if (auto* waiting=m_world.try_get<WaitingFor3D>(replicaEntity);
            waiting && (interpolationComponent.TimePoints.empty() || acMessage.Tick>=interpolationComponent.TimePoints.back().Tick))
        {
            waiting->SpawnRequest.CellId=movement.CellId;
            waiting->SpawnRequest.WorldSpaceId=movement.WorldSpaceId;
        }
        // Never project an actor's coordinates into an unrelated interior.
        auto* target=ReplicaCell(m_world,movement.CellId,movement.WorldSpaceId,movement.Position);
        if (!target)
        {
            if (freshLife) interpolationComponent.OutsideArea=true;
            continue;
        }
        const uint32_t interior=target->worldspace?0:target->formID;
        const uint32_t space=target->worldspace?target->worldspace->formID:0;
        const bool changed=interpolationComponent.OutsideArea ||
            interpolationComponent.Interior!=interior || interpolationComponent.Space!=space;
        if (changed && !freshLife) continue;
        if (changed)
        {
            RuntimeDiagnostics::RecordLazy("replica_area",[&]{return fmt::format(
                "entity={} epoch={} cell={} world={} resumed={}",serverId,movement.OwnershipEpoch,
                interior,space,interpolationComponent.OutsideArea);});
            const bool transition=interpolationComponent.OutsideArea || interpolationComponent.Interior || interpolationComponent.Space;
            auto& reset=InterpolationSystem::Setup(m_world,replicaEntity);
            if (transition)
            {
                reset.PreviousAreaTick=previousTick;
                if (auto* anim=m_world.try_get<RemoteAnimationComponent>(replicaEntity))
                {
                    auto& queue=anim->TimePoints;
                    queue.erase(std::remove_if(queue.begin(),queue.end(),
                        [previousTick](const auto& action){return action.Tick<=previousTick;}),queue.end());
                    anim->ReplayCount=0;
                    anim->ResetAnimationGraphForReplay=false;
                }
            }
            reset.Position=movement.Position;
            reset.Interior=interior;
            reset.Space=space;
        }
        if (freshLife)
        {
            const auto* form=m_world.try_get<FormIdComponent>(replicaEntity);
            auto* actor=form?Cast<Actor>(TESForm::GetById(form->Id)):nullptr;
            const auto* current=actor?actor->GetParentCellEx():nullptr;
            // Exterior movement remains normal STR interpolation; a different
            // interior/world requires the native cell transition before playback.
            if (actor && !actor->IsDeleted() && !actor->IsDisabled() && actor->GetExtension() &&
                actor->GetExtension()->IsRemote() && actor->GetNiNode() && !actor->IsStillLoading() && current && current!=target &&
                (!target->worldspace || current->worldspace!=target->worldspace))
            {
                actor->MoveTo(target,movement.Position);
                if (m_world.IsWorldResetPending() || !m_world.valid(replicaEntity) ||
                    !m_world.all_of<RemoteComponent,InterpolationComponent>(replicaEntity) ||
                    m_world.get<RemoteComponent>(replicaEntity).Id!=serverId ||
                    m_world.get<RemoteComponent>(replicaEntity).OwnershipEpoch!=movement.OwnershipEpoch) continue;
            }
        }

        InterpolationComponent::TimePoint point;
        point.Tick = acMessage.Tick;
        if (movement.Furniture) point.Furniture=m_world.GetModSystem().GetGameId(movement.Furniture);
        const auto& history=m_world.get<InterpolationComponent>(replicaEntity).TimePoints;
        if (freshLife && point.Furniture!=(history.empty()?0:history.back().Furniture))
            RuntimeDiagnostics::RecordLazy("replica_furniture",[&]{return fmt::format(
                "entity={} epoch={} furniture={}",serverId,movement.OwnershipEpoch,point.Furniture);});
        point.Position = movement.Position;
        point.Rotation = {movement.Rotation.x, 0.f, movement.Rotation.y};
        point.Variables = movement.Variables;
        point.Direction = movement.Direction;
        point.HasLookAt = movement.HasLookAt;
        point.LookOffset = movement.LookOffset;

        InterpolationSystem::AddPoint(m_world.get<InterpolationComponent>(replicaEntity), std::move(point), cArrivalTime);

        // Movement already carries the owner's reference position. Use a
        // settled sample only after native death on both sides, in this cell.
        if (!freshLife || !movement.ConfirmedDead) continue;
        auto* body=m_world.try_get<RemoteComponent>(replicaEntity);
        if (!body || body->Id!=serverId || !body->ConfirmedDead || !body->HasLifeSample ||
            body->LastCombatTick!=acMessage.Tick || body->OwnershipEpoch!=movement.OwnershipEpoch ||
            body->PendingDeath || body->FailedLeveledPick || m_world.any_of<WaitingFor3D,LocalComponent>(replicaEntity)) continue;
        const auto* form=m_world.try_get<FormIdComponent>(replicaEntity);
        auto* corpse=form?Cast<Actor>(TESForm::GetById(form->Id)):nullptr;
        auto* player=PlayerCharacter::Get();
        if (!corpse || !player || corpse->IsDeleted() || corpse->IsDisabled() || corpse->IsStillLoading() ||
            !corpse->GetNiNode() || !corpse->GetExtension() || !corpse->GetExtension()->IsRemote() ||
            corpse->GetExtension()->IsPlayer() || !corpse->IsDead() || corpse->GetParentCellEx()!=target ||
            !target->IsAttached() || corpse->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
            m_pendingLeveledConforms.count(corpse->formID)) continue;
        const auto grabbed=GrabbedHandle(*player);
        if (grabbed && TESObjectREFR::GetByHandle(grabbed)==corpse) continue;
        const auto& pos=static_cast<const glm::vec3&>(movement.Position);
        const bool settledNow=body->Corpse.Observe(body->LastCombatArrival,pos.x,pos.y,pos.z);
        if (!body->Corpse.settled) continue;
        const float gap=glm::distance(static_cast<const glm::vec3&>(corpse->position),pos);
        if (!std::isfinite(gap) || gap>4096.f) continue;
        if (!settledNow)
        {
            // kDead only. IsDead() alone includes dying. Never replay KillImpl,
            // regenerate loot or disturb a legitimate kneel or a scripted pose.
            const auto node=reinterpret_cast<uintptr_t>(corpse->GetNiNode());
            if (body->Corpse.attempted && node==body->Corpse.model) continue;
            const bool missing= ((corpse->actorState.flags1>>21)&15u)==2u &&
                !body->BleedingOut && !body->NativeBrawlPriority && !corpse->IsEssential() &&
                !IsNativeBrawlOpponent(corpse->formID) && !NativeFurniture::Occupied(corpse) &&
                corpse->currentProcess && corpse->currentProcess->middleProcess &&
                corpse->animationGraphHolder.IsReady() && !corpse->IsInRagdollState();
            if (body->Corpse.RepairDue(body->LastCombatArrival,node,missing))
            {
                RuntimeDiagnostics::RecordLazy("corpse_ragdoll_retry",[&]{return fmt::format(
                    "entity={} epoch={} form={} gap={}",serverId,movement.OwnershipEpoch,corpse->formID,gap);});
                ScopedReplicaTransition transition(corpse);
                corpse->currentProcess->KnockExplosion(corpse,&corpse->position,0.f);
            }
            continue;
        }
        RuntimeDiagnostics::RecordLazy("corpse_settled",[&]{return fmt::format(
            "entity={} epoch={} form={} gap={} x={} y={} z={}",serverId,movement.OwnershipEpoch,
            corpse->formID,gap,pos.x,pos.y,pos.z);});
        if (gap>16.f) corpse->MoveTo(target,movement.Position);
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

        const auto epoch=acMessage.Epochs.find(serverId);
        if (epoch==acMessage.Epochs.end() || epoch->second!=view.get<RemoteComponent>(*itor).OwnershipEpoch) continue;
        if (view.get<RemoteComponent>(*itor).FailedLeveledPick) continue;
        const auto* area=m_world.try_get<InterpolationComponent>(*itor);
        if ((area && area->OutsideArea) || view.get<RemoteComponent>(*itor).ConfirmedDead) continue;
        auto& animationComponent = view.get<RemoteAnimationComponent>(*itor);

        // Played once the actor's playback clock reaches their tick, in step with its movement
        for (const auto& action : actions)
        {
            if (area && area->PreviousAreaTick && action.Tick<=area->PreviousAreaTick) continue;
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

void CharacterService::OnFactionsChanges(const NotifyFactionsChanges& acEvent) const noexcept
{
    for (const auto& [id, factions] : acEvent.Changes)
    {
        if (auto pending=m_pendingCellSpawns.find(id); pending!=m_pendingCellSpawns.end())
            pending->second.Request.FactionsContent=factions;

        const auto entity=Utils::FindEntityByServerId(id);
        if (!entity || m_world.any_of<LocalComponent>(*entity)) continue;
        const auto* replica=m_world.try_get<RemoteComponent>(*entity);
        if (!replica || replica->FailedLeveledPick) continue;

        const auto* form=m_world.try_get<FormIdComponent>(*entity);
        auto* actor=form?Cast<Actor>(TESForm::GetById(form->Id)):nullptr;
        // A missing form is not a reason to drop the remaining batch.
        // ApplyFactionSnapshot still updates an existing native-ready snapshot.
        if (actor && (actor->IsDeleted() || actor->IsDisabled() || actor->IsStillLoading() ||
            !actor->GetExtension() || !actor->GetExtension()->IsRemote() ||
            actor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
            m_pendingLeveledConforms.count(actor->formID))) actor=nullptr;
        ApplyFactionSnapshot(*entity,actor,factions);
    }
}

// Keep deferred and materializing replicas on the same handoff snapshot.
// A transfer has no replay chain from the new simulator yet.
static void ApplyHandoffToSpawn(CharacterSpawnRequest& spawn,const NotifyOwnershipTransfer& handoff) noexcept
{
    spawn.OwnershipEpoch=handoff.OwnershipEpoch;
    spawn.FactionsContent=handoff.FactionsContent;
    spawn.InitialActorValues=handoff.CurrentActorData.InitialActorValues;
    spawn.InventoryContent=handoff.CurrentActorData.InitialInventory;
    spawn.IsDead=handoff.CurrentActorData.IsDead;
    spawn.IsWeaponDrawn=handoff.CurrentActorData.IsWeaponDrawn;
    spawn.LeveledNpcPickId=handoff.LeveledNpcPickId;
    spawn.LeveledGeneration=handoff.LeveledGeneration;
    spawn.ActionsToReplay={};
    if (handoff.FinalPosition)
    {
        spawn.CellId=handoff.FinalPosition->CellId;
        spawn.WorldSpaceId=handoff.FinalPosition->WorldSpaceId;
        spawn.Position=handoff.FinalPosition->Position;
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
    if (const auto pending=m_pendingCellSpawns.find(acMessage.ServerId);
        pending!=m_pendingCellSpawns.end()&&acMessage.OwnershipEpoch<pending->second.Request.OwnershipEpoch) return;
    if (const auto pending=m_pendingOwnershipGrants.find(acMessage.ServerId); pending!=m_pendingOwnershipGrants.end())
    {
        if (acMessage.OwnershipEpoch<=pending->second.Message.OwnershipEpoch) return;
        m_pendingOwnershipGrants.erase(pending);
    }

    if (currentEpoch != 0 && acMessage.OwnershipEpoch <= currentEpoch)
    {
        spdlog::debug("Ignored stale ownership update for actor {:X} at epoch {}; current epoch is {}", acMessage.ServerId, acMessage.OwnershipEpoch, currentEpoch);
        return;
    }

    if (auto pending=m_pendingCellSpawns.find(acMessage.ServerId);
        pending!=m_pendingCellSpawns.end()&&acMessage.OwnershipEpoch>pending->second.Request.OwnershipEpoch)
        ApplyHandoffToSpawn(pending->second.Request,acMessage);

    if (const auto it=m_pendingReleases.find(acMessage.ServerId);
        it!=m_pendingReleases.end() && it->second.OwnershipEpoch<acMessage.OwnershipEpoch)
        m_pendingReleases.erase(it);
    const bool isLocalOwner = acMessage.OwnerPlayerId == m_transport.GetLocalPlayerId();
    if (isLocalOwner)
    {
        if (TryAdoptOwnership(acMessage) || m_world.IsWorldResetPending()) return;
        if (entity && !m_world.valid(*entity)) entity.reset();
        // Only wait on the snapshot already sent by STR or on an existing replica.
        // Never run AI on a missing or unfinished 3D reference.
        if ((entity || m_pendingCellSpawns.count(acMessage.ServerId)) && m_pendingOwnershipGrants.size()<512)
        {
            if (entity)
            {
                if (auto* waiting=m_world.try_get<WaitingFor3D>(*entity))
                {
                    ApplyHandoffToSpawn(waiting->SpawnRequest,acMessage);
                    waiting->PendingEquipmentChanges.clear();
                    waiting->PendingDrops.clear();
                }
                if (auto* remote=m_world.try_get<RemoteComponent>(*entity))
                {
                    remote->OwnershipEpoch=acMessage.OwnershipEpoch;
                    remote->LastHealth.reset();
                    remote->PendingDeath.reset();
                    remote->HasLifeSample=false;
                    remote->LastCombatTick=remote->LastCombatArrival=0;
                    remote->CombatMode=0;
                }
                if (auto* old=m_world.try_get<InterpolationComponent>(*entity))
                {
                    const glm::vec3 position=acMessage.FinalPosition?static_cast<const glm::vec3&>(acMessage.FinalPosition->Position):old->Position;
                    InterpolationSystem::Setup(m_world,*entity).Position=position;
                }
                AnimationSystem::Setup(m_world,*entity);
            }
            m_pendingOwnershipGrants.emplace(acMessage.ServerId,PendingGrant{acMessage,m_world.GetTick()+5000});
            return;
        }
        DeclineOwnership(acMessage.ServerId,acMessage.OwnershipEpoch);
        return;
    }
    if (!entity) return;
    const entt::entity cEntity=*entity;
    const auto* pFormIdComponent=m_world.try_get<FormIdComponent>(cEntity);
    Actor* pActor=pFormIdComponent?Cast<Actor>(TESForm::GetById(pFormIdComponent->Id)):nullptr;
    auto* waiting=m_world.try_get<WaitingFor3D>(cEntity);
    const bool awaiting3D=waiting!=nullptr;
    if (waiting) ApplyHandoffToSpawn(waiting->SpawnRequest,acMessage);
    if (pFormIdComponent) RememberLeveledGeneration(pFormIdComponent->Id,acMessage.LeveledGeneration);

    if (pActor && (pActor->IsDeleted() || !pActor->GetExtension())) pActor=nullptr;
    if (pActor) pActor->GetExtension()->SetRemote(true);

    m_world.remove<LocalAnimationComponent, LocalComponent>(cEntity);

    if (pFormIdComponent)
    {
        const auto* previous=m_world.try_get<RemoteComponent>(cEntity);
        const uint32_t failedPick=previous?previous->FailedLeveledPick:0;
        auto& replica=m_world.emplace_or_replace<RemoteComponent>(cEntity, acMessage.ServerId, pFormIdComponent->Id, acMessage.OwnershipEpoch);
        replica.FailedLeveledPick=failedPick;

        // The new owner carries on from its own, older view of the actor and stamps snapshots with its own clock, so the
        // previous owner's snapshots and timing estimates would only drag the actor back. Start over from where it is now.
        const auto* pOldInterpolationComponent = m_world.try_get<InterpolationComponent>(cEntity);
        const glm::vec3 cPosition = awaiting3D&&acMessage.FinalPosition?
            static_cast<const glm::vec3&>(acMessage.FinalPosition->Position):
            pActor ? pActor->position : (pOldInterpolationComponent ? pOldInterpolationComponent->Position : glm::vec3{});
        InterpolationSystem::Setup(m_world, cEntity).Position = cPosition;

        AnimationSystem::Setup(m_world, cEntity);
    }
    else if (auto* pRemoteComponent = m_world.try_get<RemoteComponent>(cEntity))
    {
        pRemoteComponent->OwnershipEpoch = acMessage.OwnershipEpoch;
        pRemoteComponent->LastHealth.reset();
        pRemoteComponent->PendingDeath.reset();
        pRemoteComponent->HasLifeSample=false;
        pRemoteComponent->LastCombatTick=pRemoteComponent->LastCombatArrival=0;
        pRemoteComponent->CombatMode=0;
        if (auto* old=m_world.try_get<InterpolationComponent>(cEntity))
        {
            const glm::vec3 position=acMessage.FinalPosition?
                static_cast<const glm::vec3&>(acMessage.FinalPosition->Position):old->Position;
            InterpolationSystem::Setup(m_world,cEntity).Position=position;
        }
        AnimationSystem::Setup(m_world,cEntity);
    }

    if (pActor)
    {
        ApplyLeveledNpcPick(pActor,acMessage.LeveledNpcPickId);
        // A visible replica (or former local simulator) can need a new
        // template after handoff too. Reuse its native-ready snapshot.
        if (!waiting && !pActor->IsTemporary() && !pActor->GetExtension()->IsPlayer() &&
            m_pendingLeveledConforms.count(pActor->formID))
        {
            CharacterSpawnRequest spawn{};
            spawn.ServerId=acMessage.ServerId;
            m_world.GetModSystem().GetServerModId(pActor->formID,spawn.FormId);
            if (const auto* cell=pActor->GetParentCellEx())
                m_world.GetModSystem().GetServerModId(cell->formID,spawn.CellId);
            if (const auto* space=pActor->GetWorldSpace())
                m_world.GetModSystem().GetServerModId(space->formID,spawn.WorldSpaceId);
            spawn.Position=pActor->position;
            spawn.IsPlayerSummon=pActor->IsPlayerSummon();
            ApplyHandoffToSpawn(spawn,acMessage);
            m_world.emplace_or_replace<WaitingFor3D>(cEntity,spawn);
        }
        // The old template's failed conform must not apply a new snapshot
        // for the same unresolved pick. A different pick clears this flag.
        if (const auto* replica=m_world.try_get<RemoteComponent>(cEntity);
            replica && replica->FailedLeveledPick && !m_pendingLeveledConforms.count(pActor->formID)) return;
        if (m_world.any_of<WaitingFor3D>(cEntity))
            m_weaponDrawUpdates.erase(pActor->formID);
    }
    const auto actorId=pActor?pActor->formID:0;
    ApplyFactionSnapshot(cEntity,pActor,acMessage.FactionsContent);
    if (m_world.IsWorldResetPending() || !m_world.valid(cEntity) ||
        (pActor && (TESForm::GetById(actorId)!=pActor || pActor->IsDeleted()))) return;
    ReconcileActorData(cEntity, pActor, acMessage.OwnershipEpoch, acMessage.CurrentActorData, pActor && pActor->GetNiNode(), false);

    spdlog::info("Actor {:X} is now owned by player {:X} at epoch {}", acMessage.ServerId, acMessage.OwnerPlayerId, acMessage.OwnershipEpoch);

    // Do not immediately reclaim an actor just granted to another simulator.
    // Discovery and party join retain the normal STR claim path.
}

void CharacterService::ApplyFactionSnapshot(entt::entity entity,Actor* actor,const Factions& factions) const noexcept
{
    if (auto* waiting=m_world.try_get<WaitingFor3D>(entity))
    {
        waiting->SpawnRequest.FactionsContent=factions;
        if (!waiting->SpawnRequest.IsPlayer) return;
    }
    if (!actor || actor->IsDeleted() || !actor->GetNiNode()) return;
    actor->SetFactions(factions);
    if (!m_world.valid(entity) || m_world.IsWorldResetPending()) return;
    if (auto* cache=m_world.try_get<CacheComponent>(entity)) cache->FactionsContent=factions;
}

bool CharacterService::TryAdoptOwnership(const NotifyOwnershipTransfer& grant) noexcept
{
    const auto entity=Utils::FindEntityByServerId(grant.ServerId);
    if (!entity || m_world.any_of<WaitingFor3D>(*entity)) return false;
    const auto* form=m_world.try_get<FormIdComponent>(*entity);
    auto* actor=form?Cast<Actor>(TESForm::GetById(form->Id)):nullptr;
    if (!actor || actor->IsDeleted() || actor->IsDisabled() || !actor->GetNiNode() || actor->IsStillLoading() ||
        !actor->GetExtension() || actor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
        m_pendingLeveledConforms.count(actor->formID)) return false;
    const auto* remote=m_world.try_get<RemoteComponent>(*entity);
    if (!remote || remote->CachedRefId!=form->Id || remote->OwnershipEpoch>grant.OwnershipEpoch) return false;
    // Wait for the existing STR asynchronous leveled rebuild before taking AI ownership.
    if (!actor->IsTemporary() && grant.LeveledNpcPickId)
    {
        const auto pickId=m_world.GetModSystem().GetGameId(grant.LeveledNpcPickId);
        const auto* pick=Cast<TESNPC>(TESForm::GetById(pickId));
        if (pickId && remote->FailedLeveledPick==pickId && actor->GetLeveledPick()!=pick) return false;
        if (pick && LeveledNpcSystem::GetOriginalBase(actor) && actor->GetLeveledPick()!=pick)
        {
            ApplyLeveledNpcPick(actor,grant.LeveledNpcPickId);
            return false;
        }
    }
    if (grant.FinalPosition)
    {
        const auto& location=*grant.FinalPosition;
        auto* target=ReplicaCell(m_world,location.CellId,location.WorldSpaceId,location.Position);
        if (!target) return false;
        if (actor->GetParentCellEx()!=target ||
            glm::distance(static_cast<const glm::vec3&>(actor->position),static_cast<const glm::vec3&>(location.Position))>1.f)
        {
            const auto id=form->Id;
            actor->MoveTo(target,location.Position);
            if (!m_world.valid(*entity) || m_world.IsWorldResetPending()) return false;
            form=m_world.try_get<FormIdComponent>(*entity);
            if (!form || form->Id!=id || TESForm::GetById(id)!=actor ||
                actor->IsDeleted() || actor->IsDisabled() || !actor->GetExtension()) return false;
        }
        if (actor->GetParentCellEx()!=target || !actor->GetNiNode() || actor->IsStillLoading()) return false;
    }
    const auto formId=form->Id;
    const auto current=[&]{
        if (m_world.IsWorldResetPending() || !m_world.valid(*entity)) return false;
        const auto* replica=m_world.try_get<RemoteComponent>(*entity);
        return replica && replica->Id==grant.ServerId && replica->OwnershipEpoch==grant.OwnershipEpoch &&
            TESForm::GetById(formId)==actor && !actor->IsDeleted() && actor->GetExtension();
    };
    RememberLeveledGeneration(formId,grant.LeveledGeneration);
    // Existing STR reconciliation executes while the actor is still remote.
    actor->GetExtension()->SetRemote(true);
    m_world.remove<LocalAnimationComponent,LocalComponent>(*entity);
    m_world.emplace_or_replace<RemoteComponent>(*entity,grant.ServerId,form->Id,grant.OwnershipEpoch);
    ApplyFactionSnapshot(*entity,actor,grant.FactionsContent);
    if (!current()) return false;
    ReconcileActorData(*entity,actor,grant.OwnershipEpoch,grant.CurrentActorData,true,true);
    if (!current()) return false;
    DeleteRemoteEntityComponents(*entity);
    CacheSystem::Setup(m_world,*entity,actor);
    m_world.emplace_or_replace<LocalAnimationComponent>(*entity);
    auto& local=m_world.emplace_or_replace<LocalComponent>(*entity,grant.ServerId,grant.OwnershipEpoch);
    local.IsDead=grant.CurrentActorData.IsDead;
    local.IsWeaponDrawn=grant.CurrentActorData.IsWeaponDrawn;
    if (auto* values=m_world.try_get<ActorValuesComponent>(*entity))
        RememberServerActorValues(*values,grant.CurrentActorData.InitialActorValues);
    actor->GetExtension()->SetRemote(false);
    // The local hire/command script may have evaluated its package while
    // this actor was still a replica. Let native AI select its own current
    // follow/wait/command package now that this client actually simulates it.
    // Do not bind a foreign follower to PlayerRef or replay a hire.
    if(m_followerReportKnown&&(m_nativeFollower==actor->formID||m_modTeammates.count(actor->formID))&&
       !IsForeignFollower(actor->formID)&&!actor->IsDead()&&actor->currentProcess)
    {
        auto* quest=Cast<TESQuest>(TESForm::GetById(0x750BA));
        if(((quest&&quest->GetAliasedRef(0)==actor) ||
            (m_modTeammates.count(actor->formID)&&actor->IsPlayerTeammate())) &&
           EvaluateNativeFollowerPackage(actor))
        {
            RuntimeDiagnostics::RecordLazy("follower_native_evaluate",[&]{return fmt::format(
                "entity={} epoch={} form={}",grant.ServerId,grant.OwnershipEpoch,formId);});
        }
    }
    RuntimeDiagnostics::RecordLazy("npc_owner_adopted",[&]{return fmt::format(
        "player={} entity={} epoch={} form={} generation={} dead={}",m_transport.GetLocalPlayerId(),
        grant.ServerId,grant.OwnershipEpoch,formId,grant.LeveledGeneration,grant.CurrentActorData.IsDead);});
    return true;
}

void CharacterService::RunPendingOwnershipGrants() noexcept
{
    const auto now=m_world.GetTick();
    for (auto it=m_pendingOwnershipGrants.begin();it!=m_pendingOwnershipGrants.end();)
    {
        const auto id=it->first;
        const auto epoch=it->second.Message.OwnershipEpoch;
        const auto entity=Utils::FindEntityByServerId(id);
        if (entity && OwnershipSystem::GetOwnershipEpoch(m_world,*entity)>epoch)
        {
            it=m_pendingOwnershipGrants.erase(it);
            continue;
        }
        if (TryAdoptOwnership(it->second.Message))
        {
            it=m_pendingOwnershipGrants.erase(it);
            continue;
        }
        if (now>=it->second.Expires)
        {
            it=m_pendingOwnershipGrants.erase(it);
            DeclineOwnership(id,epoch);
        }
        else ++it;
    }
}

void CharacterService::OnRemoveCharacter(const NotifyRemoveCharacter& acMessage) const noexcept
{
    // Server ids are transient. Preserve the local native exception, not
    // an association to an actor the server has removed.
    for (auto& [form,id]:m_localQuestActors)
        if (id==acMessage.ServerId) id=0;
    m_pendingCellSpawns.erase(acMessage.ServerId);
    m_pendingOwnershipGrants.erase(acMessage.ServerId);
    if (!acMessage.OutOfRange) m_pendingReleases.erase(acMessage.ServerId);
    m_replicaRequests.erase(acMessage.ServerId);
    const auto entity = Utils::FindEntityByServerId(acMessage.ServerId);
    if (!entity || !m_world.any_of<LocalComponent, RemoteComponent>(*entity))
        return;

    const entt::entity cEntity = *entity;
    const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(cEntity);
    Actor* pActor = pFormIdComponent ? Cast<Actor>(TESForm::GetById(pFormIdComponent->Id)) : nullptr;

    const auto* remote=m_world.try_get<RemoteComponent>(cEntity);
    if (!m_world.all_of<LocalComponent>(cEntity) &&
        (!pFormIdComponent || (pActor && pActor->IsTemporary())))
        pActor=PendingClone(remote);
    const bool failedConform=(remote && remote->FailedLeveledPick) || (pActor && m_pendingLeveledConforms.find(pActor->formID)!=m_pendingLeveledConforms.end());
    if (pActor && failedConform)
    {
        const auto form=pActor->formID;
        FinishLeveledConform(form,true);
        if (!m_world.valid(cEntity)) return;
        pActor=Cast<Actor>(TESForm::GetById(form));
    }
    if (pActor && (!pActor->GetExtension() || pActor->IsDeleted())) pActor=nullptr;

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

        if (!m_world.valid(cEntity)) return;
        DeleteRemoteEntityComponents(cEntity);
        if (!m_world.all_of<FormIdComponent>(cEntity))
        {
            if (m_world.orphan(cEntity)) m_world.destroy(cEntity);
            return;
        }
    }

    // Nobody owns the actor on the server anymore, so if it is still loaded here, ask for it instead of running it unsynced.
    if (!failedConform && !acMessage.OutOfRange && pActor && pActor->GetNiNode() && !pActor->GetExtension()->IsPlayer())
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

void CharacterService::OnBeastFormChange(const BeastFormChangeEvent&) const noexcept
{
    if (!m_transport.IsOnline()||m_world.IsLoadingSave()) return;
    auto view = m_world.view<FormIdComponent,LocalComponent>();

    const auto it = std::find_if(view.begin(), view.end(), [view](auto entity) { return view.get<FormIdComponent>(entity).Id == 0x14; });
    if (it==view.end()) return;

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
    if (!pRider || pRider->IsDeleted() || pRider->IsDisabled() || pRider->IsStillLoading() ||
        pRider->IsDead() || !pRider->GetNiNode() || !pRider->currentProcess ||
        !pRider->GetExtension() || !pRider->GetExtension()->IsRemote() ||
        pRider->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
        m_world.any_of<WaitingFor3D,LocalComponent>(*riderIt) || m_pendingLeveledConforms.count(pRider->formID)) return;

    const auto mountIt = std::find_if(std::begin(remoteView), std::end(remoteView), [remoteView, Id = acMessage.MountId](auto entity) { return remoteView.get<RemoteComponent>(entity).Id == Id; });
    if (mountIt == std::end(remoteView))
    {
        spdlog::warn("Cannot apply mount update because mount {:X} is unavailable", acMessage.MountId);
        return;
    }

    const auto& mountFormIdComponent = remoteView.get<FormIdComponent>(*mountIt);
    Actor* pMount = Cast<Actor>(TESForm::GetById(mountFormIdComponent.Id));
    if (!pMount || pMount==pRider || pMount->IsDeleted() || pMount->IsDisabled() ||
        pMount->IsStillLoading() || pMount->IsDead() || !pMount->GetNiNode() || !pMount->currentProcess ||
        !pMount->GetExtension() || !pMount->GetExtension()->IsRemote() ||
        pMount->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
        m_world.any_of<WaitingFor3D,LocalComponent>(*mountIt) || m_pendingLeveledConforms.count(pMount->formID)) return;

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

    const auto* package=Cast<TESPackage>(TESForm::GetById(acEvent.PackageId));
    if(GuardReaction::IsCrimeInterrupt(NativePackageType(package)))
    {
        // Use the ordinary owner claim immediately if this event occurs
        // on a replica. The actual running package/target is rechecked.
        // Do not replay a crime package with no target in NewPackageRequest.
        TryClaimNativeGuardReaction(cActorEntity);
        return;
    }
    const auto ownership=OwnershipSystem::GetOutgoingOwnership(m_world,cActorEntity,false);
    if (!ownership) return;
    NewPackageRequest request;
    request.ActorId=ownership->ServerId;
    request.OwnershipEpoch=ownership->OwnershipEpoch;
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

    const auto& replica=remoteView.get<RemoteComponent>(*remoteIt);
    if (!acMessage.OwnershipEpoch || replica.OwnershipEpoch!=acMessage.OwnershipEpoch ||
        replica.FailedLeveledPick || m_world.any_of<WaitingFor3D,LocalComponent>(*remoteIt)) return;
    auto formIdComponent = remoteView.get<FormIdComponent>(*remoteIt);

    const TESForm* pForm = TESForm::GetById(formIdComponent.Id);
    Actor* pActor = Cast<Actor>(pForm);
    if (!pActor || pActor->IsDeleted() || pActor->IsDisabled() || pActor->IsStillLoading() ||
        !pActor->GetNiNode() || !pActor->currentProcess || pActor->IsDead() ||
        !pActor->GetExtension() || !pActor->GetExtension()->IsRemote() ||
        pActor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
        m_pendingLeveledConforms.count(pActor->formID)) return;

    const auto* area=m_world.try_get<InterpolationComponent>(*remoteIt);
    const auto* cell=pActor->parentCell;
    if (replica.ConfirmedDead || replica.PendingDeath || !cell || !cell->IsAttached() ||
        (area && (area->OutsideArea || ((area->Interior || area->Space) &&
            !area->Matches(cell->formID,cell->worldspace?cell->worldspace->formID:0))))) return;
    const uint32_t cPackageFormId = World::Get().GetModSystem().GetGameId(acMessage.PackageId);
    const TESForm* pPackageForm = TESForm::GetById(cPackageFormId);
    if (!pPackageForm)
    {
        spdlog::warn("Actor package not found, base id: {:X}, mod id: {:X}", acMessage.PackageId.BaseId, acMessage.PackageId.ModId);
        return;
    }

    TESPackage* pPackage = Cast<TESPackage>(pPackageForm);
    if (!pPackage) return;

    // A package ID alone does not carry the original crime target.
    // Replaying it could start a local warning/arrest for the other
    // player. Observe the actual owner's movement/animations/subtitle.
    const auto type=NativePackageType(pPackage);
    if(GuardReaction::IsCrimeInterrupt(type))return;
    // A follow package carries no resolved native target on the wire.
    // In particular a PlayerRef package can bind to the wrong player
    // on a replica of a connected or detached foreign follower.
    if(type==1&&IsForeignFollower(pActor->formID))return;
    pActor->SetPackage(pPackage);
}

void CharacterService::OnAddExperienceEvent(const AddExperienceEvent& acEvent) noexcept
{
    // STM progression is strictly personal. The original engine already granted XP.
    (void)acEvent;
}

void CharacterService::OnNotifySyncExperience(const NotifySyncExperience& acMessage) noexcept
{
    (void)acMessage; // Never modify a local skill from another player's XP.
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

namespace
{
bool ReadyDialogueActor(Actor* actor) noexcept
{
    return actor && !actor->IsDeleted() && !actor->IsDisabled() && !actor->IsStillLoading() &&
        !actor->IsDead() && actor->GetNiNode() && actor->GetExtension() &&
        !actor->GetExtension()->IsPlayer() &&
        actor->GetExtension()->Reconciliation==ActorExtension::ReconciliationStage::None;
}

std::optional<int32_t> NativeRelationship(World& world,Actor* actor) noexcept
{
    const auto method=world.ctx().at<PapyrusService>().Get("Actor","GetRelationshipRank");
    auto* player=PlayerCharacter::Get();
    if (!method || !actor || !player || !GameVM::Get() || !GameVM::Get()->virtualMachine) return {};
    return PapyrusFunction<int32_t,Actor,Actor*>{method}(actor,player);
}
}

uint32_t CharacterService::BeginDialogueOutcome(uint32_t form,uint32_t topic,uint32_t quest) noexcept
{
    // Called before the original native dialogue option. Do not intercept or
    // replace its script; only capture the actual selected record and rank.
    m_outcome={}; // a different selected line invalidates the previous watch
    if (!m_transport.IsOnline() || m_world.IsLoadingSave() || !m_world.GetPartyService().IsInParty()) return 0;
    auto* actor=Cast<Actor>(TESForm::GetById(form));
    if (!ReadyDialogueActor(actor) || actor->IsTemporary()) return 0;
    const auto rank=NativeRelationship(m_world,actor);
    if (!rank || *rank < -4 || *rank > 4) return 0;
    DialogueRequest request{};
    if (!m_world.GetModSystem().GetServerModId(topic,request.TopicId) ||
        !m_world.GetModSystem().GetServerModId(quest,request.QuestId)) return 0;
    for (auto entity:m_world.view<FormIdComponent>())
    {
        if (m_world.get<FormIdComponent>(entity).Id!=form) continue;
        const auto id=Utils::GetServerId(entity);
        if (!id) return 0;
        request.ServerId=*id;
        break;
    }
    if (!request.ServerId) return 0;
    if (++m_choiceSequence==0) ++m_choiceSequence;
    request.Interaction=DialogueRequest::Choice;
    request.ChoiceId=m_choiceSequence;
    if (!m_transport.Send(request)) return 0;
    const auto now=std::chrono::steady_clock::now();
    m_outcome={form,request.ServerId,request.ChoiceId,request.QuestId,request.TopicId,*rank,now+15s,now+300s,now};
    return request.ChoiceId;
}

void CharacterService::CancelDialogueOutcome(uint32_t token) noexcept
{
    if (m_outcome.Choice==token) m_outcome={};
}

void CharacterService::RunDialogueOutcomeUpdates() noexcept
{
    if (!m_outcome.Choice) return;
    const auto now=std::chrono::steady_clock::now();
    if (now>=m_outcome.Expires || !m_world.GetPartyService().IsInParty())
    {
        m_outcome={};
        return;
    }
    if (now<m_outcome.Poll) return;
    m_outcome.Poll=now+250ms;
    if (IsNativeBrawlOpponent(m_outcome.Form)) m_outcome.ObserveUntil=now+15s;
    if (now>=m_outcome.ObserveUntil) return;
    auto* actor=Utils::GetByServerId<Actor>(m_outcome.Server);
    if (!ReadyDialogueActor(actor) || actor->formID!=m_outcome.Form) return;
    const auto rank=NativeRelationship(m_world,actor);
    if (!rank || *rank<=m_outcome.Baseline || *rank<1 || *rank>4) return;
    DialogueRequest request{};
    request.ServerId=m_outcome.Server;
    request.Interaction=DialogueRequest::Outcome;
    request.ChoiceId=m_outcome.Choice;
    request.QuestId=m_outcome.Quest;
    request.TopicId=m_outcome.Topic;
    request.Rank=static_cast<uint8_t>(*rank);
    if (m_transport.Send(request)) m_outcome.Baseline=*rank;
}

void CharacterService::ObserveNativeDialogue() noexcept
{
    const auto now=std::chrono::steady_clock::now();
    const auto& party=m_world.GetPartyService();
    const auto& members=party.GetPartyMembers();
    const bool ready=m_transport.IsOnline()&&!m_world.IsLoadingSave()&&party.IsInParty()&&members.size()==2;
    if (!ready||std::find(members.begin(),members.end(),m_peerDialogue.Player)==members.end()) m_peerDialogue={};
    else if (m_peerDialogue.Active&&now>=m_peerDialogue.Deadline)
    {m_peerDialogue.Active=false;m_peerDialogue.Closed=now;}
    else if (!m_peerDialogue.Active&&now>=m_peerDialogue.Closed+5500ms) m_peerDialogue={};
    auto* player=PlayerCharacter::Get();
    auto* menu=MenuTopicManager::Get();
    auto* ui=UI::Get();
    const bool open=ready&&player&&!player->IsDead()&&menu&&menu->menuOpen&&ui&&!player->IsInCombat(true)&&
        ui->GetMenuOpen(BSFixedString("Dialogue Menu"));
    if (!open)
    {
        if (m_dialogueSession.Token&&m_transport.IsOnline())
        {
            DialogueRequest close{};
            close.Interaction=DialogueRequest::Session;close.ScenePhase=DialogueRequest::SessionClose;
            close.ChoiceId=m_dialogueSession.Token;
            m_transport.Send(close);
        }
        m_dialogueSession={};
        return;
    }
    if (!m_dialogueSession.Token)
    {
        if (++m_dialogueSequence==0) ++m_dialogueSequence;
        m_dialogueSession.Token=m_dialogueSequence;
    }
    if (now<m_dialogueSession.Deadline) return;
    DialogueRequest notice{};
    notice.Interaction=DialogueRequest::Session;notice.ScenePhase=DialogueRequest::SessionOpen;
    notice.ChoiceId=m_dialogueSession.Token;
    if (m_transport.Send(notice)) m_dialogueSession.Deadline=now+4s;
}

void CharacterService::PublishAcceptedDialogue(const String& text) noexcept
{
    if (!m_dialogueSession.Token||text.empty()||text.size()>2048||!m_transport.IsOnline()||
        !m_world.GetPartyService().IsInParty()||m_world.IsLoadingSave()) return;
    DialogueRequest selected{};
    selected.Interaction=DialogueRequest::Session; selected.ScenePhase=DialogueRequest::SessionChoice;
    selected.ChoiceId=m_dialogueSession.Token;
    selected.SoundFilename=text; // UI text only in SessionChoice; never a voice filename
    const bool sent=m_transport.Send(selected);
    RuntimeDiagnostics::RecordLazy("dialogue_choice_send",[&]{return fmt::format(
        "player={} token={} sent={}",m_transport.GetLocalPlayerId(),selected.ChoiceId,sent);});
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

    // The existing native speech hook also observes player dialogue with
    // remotely simulated NPCs. Recheck actual arrest/target evidence now,
    // instead of waiting for the next movement packet. No new crime event
    // or payment/dialogue replay is generated.
    TryClaimNativeGuardReaction(*entityIt);

    DialogueRequest request{};
    request.ServerId = serverIdRes.value();
    request.SoundFilename = acEvent.VoiceFile;
    if (acEvent.SceneID && m_world.GetModSystem().GetServerModId(acEvent.SceneID, request.SceneId))
        request.ScenePhase = acEvent.ScenePhase;

    m_transport.Send(request);
}

void CharacterService::OnNotifyDialogue(const NotifyDialogue& acMessage) noexcept
{
    if (acMessage.Interaction==NotifyDialogue::Session)
    {
        const auto& party=m_world.GetPartyService();
        const auto& members=party.GetPartyMembers();
        if (!party.IsInParty()||m_world.IsLoadingSave()||!acMessage.ChoiceId||
            !acMessage.SpeakerPlayerId||acMessage.SpeakerPlayerId==m_transport.GetLocalPlayerId()||
            std::find(members.begin(),members.end(),acMessage.SpeakerPlayerId)==members.end()) return;
        const auto now=std::chrono::steady_clock::now();
        const bool same=m_peerDialogue.Token==acMessage.ChoiceId&&m_peerDialogue.Player==acMessage.SpeakerPlayerId;
        if (acMessage.ScenePhase==NotifyDialogue::SessionClose)
        {
            if (same&&m_peerDialogue.Active)
            {m_peerDialogue.Active=false;m_peerDialogue.Closed=now;}
            return;
        }
        if (acMessage.ScenePhase==NotifyDialogue::SessionOpen)
        {
            if (!same) m_peerDialogue={};
            m_peerDialogue.Token=acMessage.ChoiceId;m_peerDialogue.Player=acMessage.SpeakerPlayerId;
            m_peerDialogue.Active=true;m_peerDialogue.Deadline=now+12s;
        }
        else if (acMessage.ScenePhase==NotifyDialogue::SessionChoice&&same&&m_peerDialogue.Active&&
                 !acMessage.SoundFilename.empty()&&acMessage.SoundFilename.size()<=2048)
        {
            m_peerDialogue.Text=acMessage.SoundFilename;
            RuntimeDiagnostics::RecordLazy("dialogue_choice_received",[&]{return fmt::format(
                "player={} speaker={} token={}",m_transport.GetLocalPlayerId(),acMessage.SpeakerPlayerId,acMessage.ChoiceId);});
            m_peerDialogue.Deadline=now+12s;
        }
        // Pure HUD data. Never replay a dialogue, alter NPC ownership or
        // change a quest here.
        return;
    }
    if (acMessage.Interaction)
    {
        if (acMessage.Interaction!=NotifyDialogue::Outcome ||
            !m_world.GetPartyService().IsInParty() || m_world.IsLoadingSave() ||
            !m_outcome.Choice || m_outcome.Choice!=acMessage.ChoiceId ||
            m_outcome.Server!=acMessage.ServerId || m_outcome.Topic!=acMessage.TopicId ||
            m_outcome.Quest!=acMessage.QuestId || std::chrono::steady_clock::now()>=m_outcome.Expires ||
            acMessage.Rank<1 || acMessage.Rank>4) return;
        auto* actor=Utils::GetByServerId<Actor>(acMessage.ServerId);
        if (!ReadyDialogueActor(actor) || actor->formID!=m_outcome.Form) return;
        const auto rank=NativeRelationship(m_world,actor);
        if (!rank) return;
        if (*rank<acMessage.Rank)
        {
            const auto setter=m_world.ctx().at<PapyrusService>().Get("Actor","SetRelationshipRank");
            auto* player=PlayerCharacter::Get();
            if (!setter || !player) return;
            PapyrusFunction<void,Actor,Actor*,int32_t>{setter}(actor,player,static_cast<int32_t>(acMessage.Rank));
        }
        // Never echo a received rank as an independently achieved outcome.
        m_outcome.Baseline=std::max(m_outcome.Baseline,static_cast<int32_t>(acMessage.Rank));
        return;
    }
    // A member can initiate dialogue with an NPC owned by this client.
    Actor* pActor = Utils::GetByServerId<Actor>(acMessage.ServerId);
    if (!ReadyDialogueActor(pActor) || acMessage.SoundFilename.empty())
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
    if (!ReadyDialogueActor(pActor) || acMessage.Text.empty()) return;
    auto* subtitles=SubtitleManager::Get();
    if (!subtitles) return;

    // The local copy of the scene shows its own subtitle, see OnNotifyDialogue. Only the actor's own voice line ending
    // hides a subtitle, so a remote one arriving after the local line has finished would stay on screen.
    if (IsLineVoicedByLocalScene(pActor, acMessage.SceneId, acMessage.ScenePhase))
        return;

    // This is only for fallout 4
    TESTopicInfo* pInfo = nullptr;
    pInfo = Cast<TESTopicInfo>(TESForm::GetById(acMessage.TopicFormId));

    subtitles->ShowSubtitle(pActor, acMessage.Text.c_str(), pInfo);
}

void CharacterService::OnNotifyActorTeleport(const NotifyActorTeleport& acMessage) noexcept
{
    const auto entity=Utils::FindEntityByServerId(acMessage.ServerId);
    if (!entity || m_world.any_of<LocalComponent>(*entity)) return;
    const auto* replica=m_world.try_get<RemoteComponent>(*entity);
    const auto* form=m_world.try_get<FormIdComponent>(*entity);
    if (!replica || !acMessage.OwnershipEpoch || replica->OwnershipEpoch!=acMessage.OwnershipEpoch ||
        !form || form->Id!=replica->CachedRefId || form->Id!=m_world.GetModSystem().GetGameId(acMessage.FormId)) return;
    auto* actor=Cast<Actor>(TESForm::GetById(form->Id));
    auto* cell=ReplicaCell(m_world,acMessage.CellId,acMessage.WorldSpaceId,acMessage.Position);
    if (!actor || !cell || actor->IsStillLoading()) return;
    if (actor->GetParentCellEx()!=cell || glm::distance(static_cast<const glm::vec3&>(actor->position),static_cast<const glm::vec3&>(acMessage.Position))>1.f)
        actor->MoveTo(cell,acMessage.Position);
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

    apActor->MoveTo(pCell, acPosition);
}

void CharacterService::ProcessNewEntity(entt::entity aEntity) const noexcept
{
    if (!m_transport.IsOnline())
        return;

    auto& formIdComponent = m_world.get<FormIdComponent>(aEntity);
    if (m_localQuestActors.count(formIdComponent.Id)) return;

    Actor* const pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
    if (!pActor)
    {
        if (!m_world.any_of<RemoteComponent,LocalComponent,WaitingForAssignmentComponent>(aEntity))
            m_deferredAssignments.insert(aEntity);
        spdlog::warn(__FUNCTION__ ": actor for new entity not found, form id: {:X}", formIdComponent.Id);
        return;
    }

    if (auto* pRemoteComponent = m_world.try_get<RemoteComponent>(aEntity); pRemoteComponent)
    {
        if (pRemoteComponent->FailedLeveledPick || m_pendingOwnershipGrants.count(pRemoteComponent->Id) || m_world.all_of<WaitingFor3D>(aEntity) ||
            !pActor->GetNiNode() || pActor->IsDisabled() || pActor->IsStillLoading() ||
            m_pendingLeveledConforms.find(pActor->formID)!=m_pendingLeveledConforms.end() || pActor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None) return;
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

    if (RequestServerAssignment(aEntity,true)==AssignmentAttempt::Deferred)
        m_deferredAssignments.insert(aEntity);
    else
        m_deferredAssignments.erase(aEntity);
}

void CharacterService::RunDeferredAssignments() const noexcept
{
    if (!m_transport.IsOnline()||m_world.IsWorldResetPending()) return;
    for (auto it=m_deferredAssignments.begin();it!=m_deferredAssignments.end();)
    {
        const auto entity=*it;
        if (!m_world.valid(entity)||!m_world.all_of<FormIdComponent>(entity)||
            m_world.any_of<RemoteComponent,LocalComponent,WaitingForAssignmentComponent>(entity)||
            RequestServerAssignment(entity,true)!=AssignmentAttempt::Deferred)
            it=m_deferredAssignments.erase(it);
        else ++it;
    }
}

namespace
{
// Only an actual resolved native pick can announce the next leveled
// incarnation. The original base/shell is not a selected encounter.
bool NativeResetReady(World& world,Actor* actor) noexcept
{
    if(!actor||actor->IsDeleted()||actor->IsDisabled()||actor->IsDead()||
        !actor->GetNiNode()||actor->IsStillLoading()||!actor->parentCell||
        !actor->parentCell->IsAttached()||!actor->GetExtension()||
        actor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None)return false;
    const auto* base=Cast<TESNPC>(actor->baseForm);
    if(!base)return false;
    const auto* pick=actor->GetLeveledPick();
    if(!pick)return !base->IsTemporary()&&!LeveledNpcSystem::GetOriginalBase(actor);
    GameId id{};
    auto& mods=world.GetModSystem();
    return !pick->IsTemporary()&&mods.GetServerModId(pick->formID,id)&&id&&
        id.ModId!=0xffffffffu&&mods.GetGameId(id)==pick->formID;
}
}
CharacterService::AssignmentAttempt CharacterService::RequestServerAssignment(const entt::entity aEntity,bool initial) const noexcept
{
    if (!m_transport.IsOnline()||m_world.IsWorldResetPending())
        return AssignmentAttempt::Ignored;

    static uint32_t sCookieSeed = 0;

    const auto& formIdComponent = m_world.get<FormIdComponent>(aEntity);
    if (m_localQuestActors.count(formIdComponent.Id)) return AssignmentAttempt::Ignored;

    auto* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
    if (!pActor||!pActor->baseForm||!pActor->GetExtension())
        return AssignmentAttempt::Deferred;
    if (pActor->IsDeleted()) return AssignmentAttempt::Ignored;
    // A replica may still be visible to discovery while deletion is pending.
    // It can never originate a new temporary assignment.
    if (pActor->IsTemporary() && pActor->GetExtension()->IsRemote())
        return AssignmentAttempt::Ignored;

    TESNPC* pNpc = Cast<TESNPC>(pActor->baseForm);
    if (!pNpc)
        return AssignmentAttempt::Ignored;
    const auto* cell=pActor->GetParentCellEx();
    if (!cell) return AssignmentAttempt::Deferred;
    auto* player=formIdComponent.Id==0x14?PlayerCharacter::Get():nullptr;
    if(formIdComponent.Id==0x14&&player!=pActor)
        return AssignmentAttempt::Deferred;

    AssignCharacterRequest message{};

    message.Cookie = sCookieSeed;
    if (const auto seen=m_seenLeveled.find(formIdComponent.Id);seen!=m_seenLeveled.end() && seen->second.Reset &&
        NativeResetReady(m_world,pActor))
        message.ResetLeveledGeneration=seen->second.Generation;

    if (!m_world.GetModSystem().GetServerModId(formIdComponent.Id, message.ReferenceId))
    {
        spdlog::error("Server reference id not found for form id {:X}", formIdComponent.Id);
        return AssignmentAttempt::Ignored;
    }

    if (!m_world.GetModSystem().GetServerModId(cell->formID, message.CellId))
    {
        spdlog::error("Server cell id not found for cell id {:X}", cell->formID);
        return AssignmentAttempt::Ignored;
    }

    if (const auto pWorldSpace = pActor->GetWorldSpace())
    {
        if (!m_world.GetModSystem().GetServerModId(pWorldSpace->formID, message.WorldSpaceId))
            return AssignmentAttempt::Ignored;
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

        const auto& tints = player->GetTints();

        entries.reserve(tints.length);

        for (auto i = 0u; i < tints.length; ++i)
        {
            const auto* tint=tints[i];
            if (!tint) continue;
            auto& entry=entries.emplace_back();
            entry.Alpha = tint->alpha;
            entry.Color = tint->color;
            entry.Type = tint->type;

            if (tint->texture)
                entry.Name = tint->texture->name.AsAscii();
        }
    }

    if (isPlayer)
    {
        auto& questLog = message.QuestContent.Entries;
        auto& modSystem = m_world.GetModSystem();

        for (const auto& objective : player->objectives)
        {
            auto* pQuest = objective.instance?objective.instance->quest:nullptr;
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

    if(!isPlayer&&!isTemporary&&pActor->IsDead())m_world.ctx().at<ObjectService>().RestorePendingCorpse(pActor);
    message.CurrentActorData = BuildActorData(pActor);
    message.HasNativeInventory=NativeActorInventoryReady(pActor);

    message.FactionsContent = pActor->GetFactions();
    message.IsDragon = pActor->IsDragon();
    message.IsMount = pActor->IsMount();
    const auto* commander=pActor->GetCommandingActor();
    message.IsPlayerSummon = commander && commander->formID == 0x14;
    message.HasSavedCorpseInventory=!isPlayer && !isTemporary && !message.IsPlayerSummon &&
        message.CurrentActorData.IsDead && message.HasNativeInventory && !message.ResetLeveledGeneration &&
        SavedInventoryEvidence::Known(pActor->formID) && !m_seenLeveled.contains(pActor->formID);

    if (const TESNPC* pPick = pActor->GetLeveledPick())
    {
        const uint32_t pickFormId = pPick->formID;
        auto& mods=m_world.GetModSystem();
        if (!pPick->IsTemporary()&&mods.GetServerModId(pickFormId,message.LeveledNpcPickId)&&
            message.LeveledNpcPickId&&message.LeveledNpcPickId.ModId!=0xffffffffu&&
            mods.GetGameId(message.LeveledNpcPickId)==pickFormId)
            spdlog::info("Captured leveled NPC pick {:X} for actor {:X} (base {:X})", pickFormId, pActor->formID, pNpc->formID);
        else
        {
            message.LeveledNpcPickId={};
            spdlog::warn("Leveled NPC pick {:X} has no stable server id, identity sync skipped", pickFormId);
        }
    }
    else if (pNpc->IsTemporary())
    {
        spdlog::info("No leveled pick recoverable for temp base {:X} (actor {:X}), identity sync unavailable", pNpc->formID, pActor->formID);
    }

    if (pNpc->IsTemporary())
        pNpc = pNpc->GetTemplateBase();

    if (isTemporary)
    {
        if (pNpc && !m_world.GetModSystem().GetServerModId(pNpc->formID, message.FormId))
        {
            spdlog::error("Server NPC form id not found for form id {:X}", pNpc->formID);
            return AssignmentAttempt::Ignored;
        }
    }

    // Serialize actions
    auto* const pExtension = pActor->GetExtension();

    message.LatestAction = pExtension->LatestAnimation;
    pActor->SaveAnimationVariables(message.LatestAction.Variables);

    spdlog::info("Request id: {:X}, cookie: {:X}, entity: {:X}", formIdComponent.Id, sCookieSeed, to_integral(aEntity));

    if (initial) CacheSystem::Setup(m_world,aEntity,pActor);
    if (m_transport.Send(message))
    {
        if (isTemporary)
            RuntimeDiagnostics::RecordLazy("temporary_assignment",[&]{return fmt::format(
                "ref={} handle={} npc={} mod={} cookie={}",formIdComponent.Id,
                pActor->GetHandle().handle.iBits,message.FormId.BaseId,message.FormId.ModId,sCookieSeed);});
        auto& waiting=m_world.emplace<WaitingForAssignmentComponent>(aEntity, sCookieSeed);
        waiting.ResetGenerationAtRequest=message.ResetLeveledGeneration;
        if (!isPlayer && !isTemporary && !message.IsPlayerSummon && message.CurrentActorData.IsDead && message.HasNativeInventory)
            waiting.CorpseInventoryAtRequest=std::move(message.CurrentActorData.InitialInventory);

        sCookieSeed++;
        return AssignmentAttempt::Sent;
    }
    return AssignmentAttempt::Deferred;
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
                if (PendingClone(m_world.try_get<RemoteComponent>(aEntity))==pActor)
                    pActor->Delete();
            }
            else if (auto* extension=pActor->GetExtension())
            {
                extension->SetRemote(false);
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

        SendRelease(request);

        m_world.remove<LocalAnimationComponent, LocalComponent>(aEntity);
    }
}

void CharacterService::CreateCharacterForEntity(entt::entity aEntity) const noexcept
{
    auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(aEntity);
    auto* pInterpolationComponent = m_world.try_get<InterpolationComponent>(aEntity);

    if (!pWaitingFor3D || !pInterpolationComponent)
    {
        spdlog::error(__FUNCTION__ ": could not find WaitingFor3D or InterpolationComponent");
        return;
    }

    const auto acMessage = pWaitingFor3D->SpawnRequest;
    const auto position=pInterpolationComponent->Position;
    auto* spawnCell=ReplicaCell(m_world,acMessage.CellId,acMessage.WorldSpaceId,pInterpolationComponent->Position);
    if (!spawnCell) return;

    const auto epoch=m_world.get<RemoteComponent>(aEntity).OwnershipEpoch;
    const auto current=[&]() -> RemoteComponent* {
        if (!m_world.valid(aEntity) || !m_world.all_of<WaitingFor3D>(aEntity)) return nullptr;
        auto* remote=m_world.try_get<RemoteComponent>(aEntity);
        return remote && remote->Id==acMessage.ServerId && remote->OwnershipEpoch==epoch?remote:nullptr;
    };
    GamePtr<Actor> pActor;

    // Custom forms
    if (acMessage.FormId == GameId{})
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
                return;
            }

            pNpc->Deserialize(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
        }
        else
        {
            pNpc = TESNPC::Create(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
            FaceGenSystem::Setup(m_world, aEntity, acMessage.FaceTints);
        }

        pActor = Actor::Create(pNpc);
    }


    if (!pActor)
    {
        spdlog::error(__FUNCTION__ ": could not spawn actor for remote server id {:X}.", acMessage.ServerId);
        return;
    }

    auto* remote=current();
    if (!remote || m_world.any_of<FormIdComponent>(aEntity))
    {
        if (!pActor->IsDeleted() && pActor->IsTemporary()) pActor->Delete();
        return;
    }
    remote->CachedRefId=pActor->formID;
    remote->SpawnHandle=pActor->GetHandle().handle.iBits;
    pActor->GetExtension()->SetRemote(true);
    pActor->rotation.x = acMessage.Rotation.x;
    pActor->rotation.z = acMessage.Rotation.y;
    pActor->MoveTo(spawnCell,position);
    if (!current() || pActor->IsDeleted()) return;
    pActor->SetActorValues(acMessage.InitialActorValues);
    if (!current() || pActor->IsDeleted()) return;

    pActor->GetExtension()->SetPlayer(acMessage.IsPlayer);
    if (acMessage.IsPlayer)
    {
        pActor->SetIgnoreFriendlyHit(true);
        pActor->SetPlayerRespawnMode();
        if (!current() || pActor->IsDeleted()) return;
        m_world.emplace_or_replace<PlayerComponent>(aEntity, acMessage.PlayerId);
    }

    if (pActor->IsDead() != acMessage.IsDead)
        acMessage.IsDead ? pActor->Kill() : pActor->RestoreRemoteLife();

    spdlog::info("Spawned character for entity, server id: {:X}", acMessage.ServerId);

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

void CharacterService::RememberLeveledGeneration(uint32_t formId,uint32_t generation) const noexcept
{
    if (generation && formId && formId!=0x14 && formId<0xff000000)
    {
        auto& seen=m_seenLeveled[formId];
        if (generation>=seen.Generation) seen={generation,false,false};
    }
}

bool CharacterService::CanRecoverCorpse(uint32_t form,uint32_t generation) const noexcept
{
    if(m_localQuestActors.count(form))return false;
    const auto it=m_seenLeveled.find(form);
    return it==m_seenLeveled.end()||(!it->second.Reset&&
        (!generation||it->second.Generation==generation));
}
bool CharacterService::KnownCorpseCycle(uint32_t form,uint32_t generation) const noexcept
{
    const auto it=m_seenLeveled.find(form);
    return generation&&it!=m_seenLeveled.end()&&CanRecoverCorpse(form,generation);
}
void CharacterService::ObserveNativeReset(uint32_t formId) noexcept
{
    if (!m_transport.IsOnline() || m_world.IsLoadingSave()) return;
    // An actual native reset permits a fresh admission on rediscovery;
    // a cell detach or mere passage of time does not.
    m_localQuestActors.erase(formId);
    const auto seen=m_seenLeveled.find(formId);
    if (seen==m_seenLeveled.end()) return; // absence is not evidence of a shared reset
    if (auto* actor=Cast<Actor>(TESForm::GetById(formId)))
    {
        if (actor->IsDeleted() || actor->GetExtension()->IsRemote() ||
            actor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None) return;
    }
    seen->second.Reset=true;
    seen->second.AttemptedWhileLocal=false;
    spdlog::info("Native reset observed for placed actor {:X}, life generation {}",formId,seen->second.Generation);
}

void CharacterService::ApplyLeveledNpcPick(Actor* apActor, const GameId& acPickId) const noexcept
{
    if (!apActor || acPickId == GameId{} || apActor->IsDeleted() ||
        (apActor->IsDisabled() && apActor->GetExtension()->Reconciliation==ActorExtension::ReconciliationStage::None)) return;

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

    for (auto entity:m_world.view<RemoteComponent,FormIdComponent>())
    {
        if (m_world.get<FormIdComponent>(entity).Id!=apActor->formID) continue;
        auto& replica=m_world.get<RemoteComponent>(entity);
        if (replica.FailedLeveledPick==cPickId) return;
        replica.FailedLeveledPick=0;
        break;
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
    const auto existing=m_pendingLeveledConforms.find(apActor->formID);
    if (existing!=m_pendingLeveledConforms.end())
    {
        if (!existing->second.Cancelling) existing->second.Pick=cPickId;
    }
    else m_pendingLeveledConforms.emplace(apActor->formID,PendingLeveledConform{cPickId,std::chrono::steady_clock::now()+3s});
}

void CharacterService::FinishLeveledConform(uint32_t formId,bool failed) const noexcept
{
    const auto pending=m_pendingLeveledConforms.find(formId);
    if (pending==m_pendingLeveledConforms.end()) return;
    const auto pick=pending->second.Pick;
    m_pendingLeveledConforms.erase(pending); // complete before native callbacks can re-enter
    auto* actor=Cast<Actor>(TESForm::GetById(formId));
    if (actor && !actor->IsDeleted() && actor->GetExtension())
    {
        using Stage=ActorExtension::ReconciliationStage;
        auto& stage=actor->GetExtension()->Reconciliation;
        // Only undo a disable initiated by this operation. EnableImpl(false)
        // does not reset inventory. Submit the paired enable even if the
        // asynchronous disable has not yet removed the old 3D.
        const bool enable=failed && (stage==Stage::WaitingForDisable ||
            (stage==Stage::WaitingFor3D && actor->IsDisabled()));
        stage=Stage::None;
        if (enable)
        {
            actor->EnableImpl();
            if (m_pendingLeveledConforms.contains(formId)) return;
            actor=Cast<Actor>(TESForm::GetById(formId));
        }
    }
    for (auto entity:m_world.view<RemoteComponent,FormIdComponent>())
    {
        if (m_world.get<FormIdComponent>(entity).Id!=formId) continue;
        auto& remote=m_world.get<RemoteComponent>(entity);
        const auto* actual=actor && !actor->IsDeleted()?actor->GetLeveledPick():nullptr;
        remote.FailedLeveledPick=failed && (!actual || actual->formID!=pick)?pick:0;
        if (remote.FailedLeveledPick)
        {
            if (auto* anim=m_world.try_get<RemoteAnimationComponent>(entity))
            {
                anim->TimePoints.clear();
                anim->ReplayCount=0;
                anim->ResetAnimationGraphForReplay=false;
            }
            // Do not install the other template's queued inventory/graph onto
            // a native base which could not be conformed.
            m_world.remove<WaitingFor3D>(entity);
        }
        break;
    }
    // When the first simulator re-enters an unloaded encounter, it may
    // also have needed the same rebuild. Return native AI on every exit.
    if (actor && !actor->IsDeleted() && actor->GetExtension())
        for (auto entity:m_world.view<LocalComponent,FormIdComponent>())
        {
            if (m_world.get<FormIdComponent>(entity).Id!=formId) continue;
            actor->GetExtension()->SetRemote(false);
            if (auto* anim=m_world.try_get<LocalAnimationComponent>(entity)) anim->Actions.clear();
            if (!failed && m_transport.IsOnline() && actor->GetNiNode() && !actor->IsStillLoading())
            {
                const auto& local=m_world.get<LocalComponent>(entity);
                RequestInventorySnapshot request{};
                request.ServerId=local.Id;
                request.OwnershipEpoch=local.OwnershipEpoch;
                request.CurrentInventory=actor->GetActorInventory();
                request.HasNativeInventory=NativeActorInventoryReady(actor);
                m_transport.Send(request);
            }
            break;
        }
    RuntimeDiagnostics::RecordLazy("npc_leveled_finished",[&]{
        const auto* actual=actor&&!actor->IsDeleted()?actor->GetLeveledPick():nullptr;
        return fmt::format("form={} expected_pick={} actual_pick={} cancelled={}",formId,pick,actual?actual->formID:0,failed);});
    if (failed) spdlog::warn("Cancelled leveled conform: actor {:X}, requested pick {:X}; native enable requested if needed",formId,pick);
}

void CharacterService::ProcessLeveledConforms() noexcept
{
    using Stage=ActorExtension::ReconciliationStage;
    if (m_pendingLeveledConforms.empty()) return;
    // Do not mutate references inside the engine's cell attach/loading pass.
    // The original deadline is retained, so the first safe frame cancels overdue work.
    if (UI* ui=UI::Get(); ui && ui->GetMenuOpen(BSFixedString("Loading Menu"))) return;
    const auto now=std::chrono::steady_clock::now();
    // Native work may cancel other entries too. Do not retain the next
    // iterator across EnableImpl/DisableImpl or process a replacement twice.
    uint32_t formId{};
    for (auto it=m_pendingLeveledConforms.begin();it!=m_pendingLeveledConforms.end();
         it=m_pendingLeveledConforms.upper_bound(formId))
    {
        formId=it->first;
        const auto pending=it->second;
        auto* actor=Cast<Actor>(TESForm::GetById(formId));
        auto* pick=Cast<TESNPC>(TESForm::GetById(pending.Pick));
        if (!actor || actor->IsDeleted() || !actor->GetExtension() || !pick)
        {
            FinishLeveledConform(formId,true);
            continue;
        }
        auto& stage=actor->GetExtension()->Reconciliation;
        const auto* cell=actor->GetParentCellEx();
        if (!cell || !cell->IsAttached())
        {
            FinishLeveledConform(formId,true);
            continue;
        }
        if (pending.Cancelling)
        {
            // A disable task may finish after the first cancellation request.
            // Give the native pair one bounded opportunity to settle, never
            // start another rebuild from this path.
            if (actor->IsDisabled() || now>=pending.Deadline)
                FinishLeveledConform(formId,true);
            continue;
        }
        if (now>=pending.Deadline)
        {
            if (stage==Stage::WaitingForDisable && !actor->IsDisabled())
            {
                auto& operation=m_pendingLeveledConforms.at(formId);
                operation.Cancelling=true;
                operation.Deadline=now+1s;
                actor->EnableImpl();
                continue;
            }
            FinishLeveledConform(formId,true);
            continue;
        }
        if (stage==Stage::WaitingFor3D)
        {
            if (actor->IsDisabled() || !actor->GetNiNode() || actor->IsStillLoading()) continue;
            if (actor->baseForm && actor->baseForm->IsTemporary() && actor->GetLeveledPick()==pick)
            {
                FinishLeveledConform(formId,false);
                continue;
            }
            // A newer requested pick still shares the original deadline.
            stage=Stage::None;
        }
        if (stage==Stage::WaitingForDisable)
        {
            if (!actor->IsDisabled() || actor->GetNiNode()) continue;
            if (!LeveledNpcSystem::ApplyPick(actor,pick))
            {
                FinishLeveledConform(formId,true);
                continue;
            }
            actor->GetExtension()->GraphDescriptorHash=0;
            stage=Stage::WaitingFor3D;
            actor->EnableImpl();
            continue;
        }
        if (actor->IsDisabled())
        {
            // The quest/engine owns this disable, not STM.
            FinishLeveledConform(formId,true);
            continue;
        }
        const bool shell=LeveledNpcSystem::IsLeveledNpcBase(Cast<TESNPC>(actor->baseForm));
        if (!shell && (!actor->loadedState || actor->IsStillLoading())) continue;
        stage=Stage::WaitingForDisable;
        actor->DisableImpl();
    }
}

bool CharacterService::IsNativeBrawlOpponent(uint32_t formId) noexcept
{
    return formId && s_nativeBrawlOpponent.load(std::memory_order_acquire)==formId;
}

void CharacterService::RunNativeBrawlUpdates() noexcept
{
    auto* opponent=ResolveNativeBrawlOpponent();
    const uint32_t form=opponent?opponent->formID:0;
    if (s_nativeBrawlOpponent.exchange(form,std::memory_order_acq_rel)!=form)
        m_brawlClaimId=m_brawlClaimEpoch=0;
    if (!opponent || opponent->IsDeleted() || opponent->IsDead() || opponent->IsDisabled() ||
        !opponent->GetNiNode() || opponent->IsStillLoading() || !opponent->GetExtension() ||
        opponent->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
        !m_world.GetPartyService().IsInParty()) return;
    for (auto entity:m_world.view<FormIdComponent,RemoteComponent>())
    {
        if (m_world.get<FormIdComponent>(entity).Id!=form) continue;
        const auto& remote=m_world.get<RemoteComponent>(entity);
        if (!remote.OwnershipEpoch || remote.FailedLeveledPick ||
            m_world.any_of<WaitingFor3D>(entity) || m_pendingLeveledConforms.count(form)) return;
        if (remote.HasLifeSample && remote.NativeBrawlPriority)
        {
            // The currently observed opponent is already simulating a
            // native brawl. Rearm only after that actual priority ends.
            m_brawlClaimId=m_brawlClaimEpoch=0;
            return;
        }
        if (remote.Id==m_brawlClaimId && remote.OwnershipEpoch==m_brawlClaimEpoch) return;
        if(IsForeignFollower(form))return;
        RequestOwnershipClaim request{};
        request.ServerId=remote.Id;
        request.ExpectedOwnershipEpoch=remote.OwnershipEpoch;
        request.NativeBrawl=true;
        if(m_transport.Send(request))
        {
            m_brawlClaimId=remote.Id;
            m_brawlClaimEpoch=remote.OwnershipEpoch;
        }
        return;
    }
}

bool CharacterService::IsForeignFollower(uint32_t form) const noexcept
{
    if (!m_transport.IsOnline() || !form) return false;
    std::lock_guard lock(m_followerMutex);
    return m_foreignFollowers.count(form)!=0;
}

bool CharacterService::BeginNativeHire(uint32_t form,uint32_t topic) noexcept
{
    if (!m_transport.IsOnline()) return false;
    if (IsForeignFollower(form))
    {
        Utils::ShowHudMessage("Этот спутник уже сопровождает другого игрока.");
        return true;
    }
    if (m_hire.Token)
    {
        if (m_hire.Form==form && m_hire.Topic==topic) return true;
        CancelNativeHire();
    }
    RequestFollowerState req{};
    if (!m_world.GetModSystem().GetServerModId(form,req.Npc) || !req.Npc || form>=0xff000000) return false;
    if (++m_hireSequence==0) ++m_hireSequence;
    req.Kind=RequestFollowerState::Reserve;
    req.Token=m_hireSequence;
    if (!m_transport.Send(req))
    {
        Utils::ShowHudMessage("Не удалось запросить найм спутника.");
        return true;
    }
    m_hire={req.Npc,form,topic,req.Token,std::chrono::steady_clock::now()+3s};
    return true; // defer only this native hire option, not the dialogue/game
}

void CharacterService::CancelNativeHire() noexcept
{
    if (!m_hire.Token) return;
    RequestFollowerState cancel{};
    cancel.Kind=RequestFollowerState::Cancel; cancel.Npc=m_hire.Npc; cancel.Token=m_hire.Token;
    if (m_transport.IsOnline()) m_transport.Send(cancel);
    m_hire={};
}

void CharacterService::OnFollowerState(const NotifyFollowerState& msg) noexcept
{
    if (!msg.Npc) return;
    RuntimeDiagnostics::RecordLazy("follower_state_receive",[&]{return fmt::format(
        "player={} base={} mod={} token={} kind={}",m_transport.GetLocalPlayerId(),
        msg.Npc.BaseId,msg.Npc.ModId,msg.Token,static_cast<unsigned>(msg.Kind));});
    if (msg.Kind==NotifyFollowerState::Busy || msg.Kind==NotifyFollowerState::Free)
    {
        const auto form=m_world.GetModSystem().GetGameId(msg.Npc);
        if (!form) return;
        bool released=false;
        {
            std::lock_guard lock(m_followerMutex);
            if (msg.Kind==NotifyFollowerState::Busy) m_foreignFollowers.insert(form);
            else released=m_foreignFollowers.erase(form)!=0;
        }
        // An earlier native alias report may have been rejected because
        // a peer still owned the follower. Once that right is no longer
        // foreign, re-observe and report the actual alias, not a hire.
        if(msg.Kind==NotifyFollowerState::Busy)m_modTeammates.erase(form);
        if(released&&form==m_nativeFollower)
        {
            m_followerReportKnown=false;
            m_followerClaimId=m_followerClaimEpoch=0;
        }
        if(released)
        {
            if(IsNativeBrawlOpponent(form)) m_brawlClaimId=m_brawlClaimEpoch=0;
            // A confirmed foreign right can reject a guard claim even
            // when no native follower priority was in the movement stream.
            // Re-arm only on that right actually being released.
            for(auto entity:m_world.view<FormIdComponent,RemoteComponent>())
                if(m_world.get<FormIdComponent>(entity).Id==form)
                    m_world.get<RemoteComponent>(entity).GuardClaimEpoch=0;
        }
        return;
    }
    if (!m_hire.Token || msg.Token!=m_hire.Token || msg.Npc!=m_hire.Npc)
    {
        if (msg.Kind==NotifyFollowerState::Granted)
        {
            RequestFollowerState cancel{}; cancel.Kind=RequestFollowerState::Cancel; cancel.Npc=msg.Npc; cancel.Token=msg.Token;
            m_transport.Send(cancel);
        }
        return;
    }
    const auto hire=m_hire;
    m_hire={};
    if (msg.Kind==NotifyFollowerState::Granted)
    {
        auto* menu=MenuTopicManager::Get();
        if (std::chrono::steady_clock::now()<hire.Deadline && menu &&
            !IsForeignFollower(hire.Form) && menu->ResumeNativeHire(hire.Form,hire.Topic)) return;
        RequestFollowerState cancel{}; cancel.Kind=RequestFollowerState::Cancel; cancel.Npc=hire.Npc; cancel.Token=hire.Token;
        m_transport.Send(cancel);
    }
    Utils::ShowHudMessage("Найм спутника сейчас недоступен.");
}

// Scripted companions can use their own quest instead of DialogueFollower.
// Observe only loaded placed plugin actors, never alter aliases, factions or AI.
void CharacterService::ObserveModTeammates(uint32_t aliasForm) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if(!m_world.GetPartyService().IsInParty())return;
    if(aliasForm)m_modTeammates.erase(aliasForm); // now covered by the alias report
    auto view=m_world.view<FormIdComponent>(entt::exclude<ObjectComponent,WaitingFor3D>);
    for(auto entity:view)
    {
        const auto form=view.get<FormIdComponent>(entity).Id;
        if(form<0x05000000u || form>=0xff000000u || form==aliasForm ||
           !m_world.any_of<LocalComponent,RemoteComponent>(entity))continue;
        auto* actor=Cast<Actor>(TESForm::GetById(form));
        if(!actor || (!actor->IsPlayerTeammate() && !m_modTeammates.count(form)) ||
           actor->IsDeleted() || actor->IsDisabled() || actor->IsStillLoading() ||
           !actor->GetExtension() || actor->GetExtension()->IsPlayer() || actor->IsMount() ||
           actor->IsPlayerSummon() || actor->IsCommandedActor() || !actor->GetNiNode() ||
           actor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None)continue;
        auto it=m_modTeammates.find(form);
        const bool active=actor->IsPlayerTeammate();
        if(active!=(it!=m_modTeammates.end()))
        {
            if(IsForeignFollower(form))continue;
            RequestFollowerState report{};
            report.Kind=RequestFollowerState::Teammate;
            report.Token=active?1:0;
            if(!m_world.GetModSystem().GetServerModId(form,report.Npc) || !report.Npc ||
               !m_transport.Send(report))continue;
            RuntimeDiagnostics::RecordLazy("follower_teammate_report",[&]{return fmt::format(
                "form={} active={}",form,active);});
            if(!active){m_modTeammates.erase(it);continue;}
            it=m_modTeammates.try_emplace(form).first;
        }
        if(!active || actor->IsDead())continue;
        const auto* remote=m_world.try_get<RemoteComponent>(entity);
        auto& claim=it->second;
        if(!remote || !remote->OwnershipEpoch || remote->FailedLeveledPick ||
           (remote->HasLifeSample && remote->NativeBrawlPriority)){claim={};continue;}
        if(claim.Entity==remote->Id && claim.Epoch==remote->OwnershipEpoch)continue;
        RequestOwnershipClaim request{};
        request.ServerId=remote->Id;
        request.ExpectedOwnershipEpoch=remote->OwnershipEpoch;
        request.NativeFollower=true;
        if(m_transport.Send(request))claim={remote->Id,remote->OwnershipEpoch};
    }
#endif
}

void CharacterService::RunNativeFollowerUpdates() noexcept
{
    // DialogueFollower's native human follower alias determines the local
    // simulator preference. This is not permission to hire/dismiss another
    // player's follower, nor a request to modify the alias.
    const auto now=std::chrono::steady_clock::now();
    if (now<m_followerPoll) return;
    m_followerPoll=now+250ms;
    if (m_hire.Token)
    {
        auto* menu=MenuTopicManager::Get();
        auto* ui=UI::Get();
        const bool closed=!menu || !menu->menuOpen || !ui ||
            !ui->GetMenuOpen(BSFixedString("Dialogue Menu"));
        const auto* speaker=closed?nullptr:TESObjectREFR::GetByHandle(menu->speaker.handle.iBits);
        // Existing polling cadence: a departed dialogue cannot resume
        // a previously selected hire, even if the same NPC is reopened.
        if (closed || (speaker && speaker->formID!=m_hire.Form))
            CancelNativeHire();
        else if (now>=m_hire.Deadline)
        {
            CancelNativeHire();
            Utils::ShowHudMessage("Запрос найма не завершён. Повторите выбор реплики.");
        }
    }
    auto* local=PlayerCharacter::Get();
    if (!local || !local->parentCell || !local->GetNiNode() || m_world.IsLoadingSave()) return;
    if (auto* ui=UI::Get(); ui && ui->GetMenuOpen(BSFixedString("Loading Menu"))) return;
    auto* quest=Cast<TESQuest>(TESForm::GetById(0x750BA));
    if (!quest) return;
    const auto handle=quest->GetAliasedHandle(0);
    const auto* nullHandle=TESObjectREFR::GetNullHandle();
    if (!nullHandle) return;
    const bool empty=!handle || handle==*nullHandle;
    auto* follower=empty?nullptr:Cast<Actor>(TESObjectREFR::GetByHandle(handle));
    if (!empty && !follower) return; // unresolved is not dismissal
    const auto form=follower?follower->formID:0;
    GameId native{};
    if (!empty && (form>=0xff000000 || !m_world.GetModSystem().GetServerModId(form,native) || !native)) return;
    if (!m_followerReportKnown || native!=m_reportedFollower)
    {
        RequestFollowerState report{}; report.Npc=native;
        if (!m_transport.Send(report))return;
        m_reportedFollower=native;
        m_followerReportKnown=true;
    }
    ObserveModTeammates(form);
    if (form!=m_nativeFollower)
    {
        m_nativeFollower=form;
        m_followerClaimId=m_followerClaimEpoch=0;
    }
    if (!follower || IsForeignFollower(form) || follower->IsTemporary() || follower->IsDeleted() ||
        follower->IsDead() || follower->IsDisabled() || !follower->GetNiNode() ||
        follower->IsStillLoading() || !follower->GetExtension() ||
        follower->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
        !m_world.GetPartyService().IsInParty()) return;
    for (auto entity:m_world.view<FormIdComponent,RemoteComponent>())
    {
        if (m_world.get<FormIdComponent>(entity).Id!=form) continue;
        const auto& remote=m_world.get<RemoteComponent>(entity);
        if (!remote.OwnershipEpoch || remote.FailedLeveledPick ||
            m_world.any_of<WaitingFor3D>(entity) || m_pendingLeveledConforms.count(form)) return;
        if(remote.HasLifeSample&&remote.NativeBrawlPriority)
        {
            m_followerClaimId=m_followerClaimEpoch=0;
            return;
        }
        if (remote.Id==m_followerClaimId && remote.OwnershipEpoch==m_followerClaimEpoch) return;
        RequestOwnershipClaim request{};
        request.ServerId=remote.Id;
        request.ExpectedOwnershipEpoch=remote.OwnershipEpoch;
        request.NativeFollower=true;
        if(m_transport.Send(request))
        {
            m_followerClaimId=remote.Id;
            m_followerClaimEpoch=remote.OwnershipEpoch;
        }
        return;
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
    if (cIsFullSnapshot&&!m_deferredAssignments.empty()) RunDeferredAssignments();

    RequestActionEvents actionsMessage;

    ClientReferencesMoveRequest movementMessage;
    movementMessage.Tick = m_transport.GetClock().GetCurrentTick();

    const auto* pPlayer = PlayerCharacter::Get();
    auto animatedLocalView = m_world.view<LocalComponent, LocalAnimationComponent, FormIdComponent>();
    Vector<entt::entity> nativeResets;

    for (auto entity : animatedLocalView)
    {
        auto& localComponent = animatedLocalView.get<LocalComponent>(entity);
        auto& animationComponent = animatedLocalView.get<LocalAnimationComponent>(entity);
        auto& formIdComponent = animatedLocalView.get<FormIdComponent>(entity);

        auto* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
        if (!pActor || pActor->IsDeleted() || pActor->IsDisabled() || pActor->IsStillLoading() ||
            !pActor->GetExtension() || pActor->GetExtension()->IsRemote() ||
            pActor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
            m_pendingLeveledConforms.find(formIdComponent.Id)!=m_pendingLeveledConforms.end()) continue;
        if (const auto seen=m_seenLeveled.find(formIdComponent.Id);seen!=m_seenLeveled.end() && seen->second.Reset && !seen->second.AttemptedWhileLocal &&
            NativeResetReady(m_world,pActor))
        {
            nativeResets.push_back(entity);
            continue;
        }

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
        movement.OwnershipEpoch = localComponent.OwnershipEpoch;
        AnimationSystem::SerializeMovement(m_world, pActor, movement);
        movement.NativeBrawl=IsNativeBrawlOpponent(pActor->formID);
        movement.ConfirmedDead=pActor!=pPlayer && pActor->IsDead();
        // Ordinary low-health NPC animation never grants a forced life state.
        movement.BleedingOut=!movement.ConfirmedDead && pActor->actorState.IsBleedingOut() &&
            (pActor==pPlayer || movement.NativeBrawl || pActor->IsEssential());
        movement.Drawn=!movement.BleedingOut && !movement.ConfirmedDead && pActor->actorState.IsWeaponDrawn();
        movement.NativeFollower=(pActor->formID==m_nativeFollower || m_modTeammates.count(pActor->formID)) && !IsForeignFollower(pActor->formID);
        movement.NativeGuard=!movement.NativeBrawl&&!movement.NativeFollower&&
            HasNativeGuardReaction(m_world,pActor);
        if (pActor==pPlayer)
            movement.CombatMode=pActor->IsInCombat()&&!movement.BleedingOut?2:1;
        else if (!pActor->IsDead())
        {
            auto* target=pActor->GetCombatTarget();
            movement.CombatMode=!pActor->IsInCombat()?1:
                (target && (target==pPlayer || (target->GetExtension() && target->GetExtension()->IsPlayer())))?2:3;
        }
        else movement.CombatMode=1;
    }

    // For a reset while still managed locally, send the new native snapshot
    // through ordinary assignment. Stop sending the old entity only once
    // that request was actually accepted for transmission.
    for (auto entity:nativeResets)
    {
        if (m_world.any_of<WaitingForAssignmentComponent>(entity)) continue;
        const auto formId=m_world.get<FormIdComponent>(entity).Id;
        RequestServerAssignment(entity);
        if (m_world.any_of<WaitingForAssignmentComponent>(entity))
        {
            if(auto seen=m_seenLeveled.find(formId);seen!=m_seenLeveled.end())
                seen->second.AttemptedWhileLocal=true;
            m_world.remove<LocalAnimationComponent,LocalComponent>(entity);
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

        const auto* cell=pActor?pActor->parentCell:nullptr;
        const bool inArea=cell && cell->IsAttached() &&
            interpolationComponent.Matches(cell->formID,cell->worldspace?cell->worldspace->formID:0);
        const bool ready=inArea && pActor && !pActor->IsDeleted() && !pActor->IsDisabled() && !pActor->IsStillLoading() &&
            pActor->GetNiNode() && pActor->GetExtension() && pActor->GetExtension()->IsRemote() &&
            m_pendingLeveledConforms.count(pActor->formID)==0 &&
            pActor->GetExtension()->Reconciliation==ActorExtension::ReconciliationStage::None;
        const auto& remote=interpolatedEntities.get<RemoteComponent>(entity);
        const bool dead=remote.ConfirmedDead || (remote.PendingDeath && remote.PendingDeath->IsDead);
        InterpolationSystem::Update(ready && !dead?pActor:nullptr, interpolationComponent, cNow,!remote.FailedLeveledPick && !(remote.HasLifeSample && remote.BleedingOut));
    }

    auto animatedView = m_world.view<RemoteComponent, RemoteAnimationComponent, InterpolationComponent, FormIdComponent>();

    for (auto entity : animatedView)
    {
        auto& replica = animatedView.get<RemoteComponent>(entity);
        auto& animationComponent = animatedView.get<RemoteAnimationComponent>(entity);
        if (animatedView.get<InterpolationComponent>(entity).OutsideArea)
        {
            animationComponent.TimePoints.clear();
            animationComponent.ReplayCount=0;
            animationComponent.ResetAnimationGraphForReplay=false;
            continue;
        }
        auto& formIdComponent = animatedView.get<FormIdComponent>(entity);

        auto* pForm = TESForm::GetById(formIdComponent.Id);
        auto* pActor = Cast<Actor>(pForm);
        if (!pActor || pActor->IsDeleted() || pActor->IsDisabled() || !pActor->GetExtension() ||
            !pActor->GetExtension()->IsRemote() || !pActor->GetNiNode() || pActor->IsStillLoading() ||
            m_world.any_of<WaitingFor3D>(entity) ||
            m_pendingLeveledConforms.find(pActor->formID)!=m_pendingLeveledConforms.end() || pActor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None)
            continue;

        const auto& area=animatedView.get<InterpolationComponent>(entity);
        const auto* currentCell=pActor->parentCell;
        if (!currentCell || !currentCell->IsAttached() ||
            ((area.Interior || area.Space) && !area.Matches(currentCell->formID,currentCell->worldspace?currentCell->worldspace->formID:0)))
            continue;

        // One repair after independent later confirmations, never infer a
        // resurrection from an unreliable packet or force a scripted death.
        if(replica.HasLifeSample && replica.ConfirmedDead && !replica.DeathRetried &&
           replica.LastCombatArrival>=replica.FirstDeathArrival+500 &&
           !pActor->GetExtension()->IsPlayer() && !replica.BleedingOut && !replica.PendingDeath)
        {
            replica.DeathRetried=true;
            if(!pActor->IsDead() && !pActor->IsEssential() && !IsNativeBrawlOpponent(pActor->formID))
            {
                replica.PendingDeath=RemoteComponent::DeferredDeath{replica.OwnershipEpoch,true};
                RuntimeDiagnostics::RecordLazy("npc_death_retry",[&]{return fmt::format(
                    "entity={} epoch={} form={}",replica.Id,replica.OwnershipEpoch,pActor->formID);});
            }
        }
        if (replica.PendingDeath)
        {
            ApplyPendingReplicaDeath(entity,pActor);
            continue; // native transition may have replaced the actor or its graph
        }
        if (replica.ConfirmedDead)
        {
            animationComponent.TimePoints.clear();
            animationComponent.ReplayCount=0;
            animationComponent.ResetAnimationGraphForReplay=false;
            continue;
        }
        if(replica.HasLifeSample && replica.DrawPending)
        {
            replica.DrawPending=false;
            m_weaponDrawUpdates.erase(pActor->formID);
            if(!pActor->IsDead() && !replica.BleedingOut && !pActor->actorState.IsBleedingOut() &&
               pActor->actorState.IsWeaponDrawn()!=replica.Drawn)
                m_weaponDrawUpdates[pActor->formID]={replica.Drawn};
        }

        // A confirmed native bleedout transition is independent of death and of
        // the transient action queue. Only correct the replica after 3D is ready.
        if (replica.HasLifeSample && m_world.GetTick()>=replica.BleedRetryAt &&
            (replica.BleedingOut || replica.AppliedBleedout ||
             (pActor->GetExtension()->IsRemotePlayer() && pActor->actorState.IsBleedingOut())) &&
            !pActor->IsDead() && pActor->animationGraphHolder.IsReady())
        {
            if(replica.BleedingOut && replica.AppliedBleedout && pActor->actorState.IsBleedingOut())
            {
                static BSFixedString variable("IsBleedingOut");
                bool down=false;
                const bool known=pActor->animationGraphHolder.GetVariableBool(&variable,&down);
                if((!known || down) && !pActor->IsInRagdollState())
                {
                    replica.BleedRetryAt=m_world.GetTick()+500;
                    continue;
                }
            }
            animationComponent.LifeBarrier=replica.LastCombatTick;
            const auto id=replica.Id,epoch=replica.OwnershipEpoch,form=pActor->formID;
            const bool down=replica.BleedingOut;
            replica.BleedRetryAt=m_world.GetTick()+500;
            animationComponent.TimePoints.clear();
            animationComponent.ReplayCount=0;
            animationComponent.ResetAnimationGraphForReplay=false;
            const bool applied=pActor->ApplyReplicaBleedout(down);
            RuntimeDiagnostics::RecordLazy("replica_bleedout",[&]{return fmt::format(
                "entity={} epoch={} form={} down={} applied={}",id,epoch,form,down,applied);});
            // Stop retrying an unsupported stop event once the native state
            // has already recovered. Keep track of partially applied starts.
            if(m_world.valid(entity))
                if(auto* current=m_world.try_get<RemoteComponent>(entity);
                   current && current->Id==id && current->OwnershipEpoch==epoch)
                {
                    if(applied) current->AppliedBleedout=down;
                    else if(TESForm::GetById(form)==pActor)
                        current->AppliedBleedout=pActor->actorState.IsBleedingOut();
                }
            continue;
        }
        if (replica.HasLifeSample && replica.BleedingOut)
        {
            animationComponent.TimePoints.clear();
            animationComponent.ReplayCount=0;
            animationComponent.ResetAnimationGraphForReplay=false;
            continue;
        }
        // Actions run on the clock the interpolation pass above just advanced, so the body and its animations stay in step
        const auto cTick = InterpolationSystem::GetPlaybackTick(animatedView.get<InterpolationComponent>(entity));

        if (!replica.FailedLeveledPick) AnimationSystem::Update(m_world, pActor, animationComponent, cTick);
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
        if (!pActor || pActor->IsDeleted() || !pActor->GetExtension() || !pActor->GetNiNode() ||
            pActor->IsStillLoading() || pActor->IsDisabled() ||
            m_pendingLeveledConforms.find(pActor->formID)!=m_pendingLeveledConforms.end() || pActor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None)
            continue;

        if (const auto* remote=m_world.try_get<RemoteComponent>(entity); remote && remote->FailedLeveledPick)
        {
            readyEntities.push_back(entity);
            continue;
        }
        // By now, the actor has materialized in the world and is ready for further setup
        if (!waitingFor3D.SpawnRequest.IsPlayer) pActor->SetActorValues(waitingFor3D.SpawnRequest.InitialActorValues);
        const bool placedCorpse=!pActor->IsTemporary()&&!waitingFor3D.SpawnRequest.IsPlayer&&
            !waitingFor3D.SpawnRequest.IsPlayerSummon&&waitingFor3D.SpawnRequest.IsDead;
        if(!placedCorpse)pActor->SetActorInventory(waitingFor3D.SpawnRequest.InventoryContent);
        pActor->SetFactions(waitingFor3D.SpawnRequest.FactionsContent);
        if (auto* cache=m_world.try_get<CacheComponent>(entity))
            cache->FactionsContent=waitingFor3D.SpawnRequest.FactionsContent;

        const auto& inventoryEntries = waitingFor3D.SpawnRequest.InventoryContent.Entries;
        for (const auto& change : waitingFor3D.PendingEquipmentChanges)
        {
            // Items removed again before the 3D loaded are gone from the inventory, don't equip them back
            const bool isInventoryItem = !change.IsSpell && !change.IsShout;
            if (isInventoryItem && std::none_of(inventoryEntries.begin(), inventoryEntries.end(), [&change](const auto& acEntry) { return acEntry.BaseId == change.ItemId && acEntry.Count > 0; }))
                continue;

            if(!placedCorpse)InventoryService::ApplyEquipmentChange(pActor, change);
        }

        if (!waitingFor3D.SpawnRequest.IsDead && !pActor->IsDead() && !pActor->actorState.IsBleedingOut() &&
            !waitingFor3D.SpawnRequest.ActionsToReplay.Actions.empty())
        {
            pActor->LoadAnimationVariables(waitingFor3D.SpawnRequest.ActionsToReplay.Actions[0].Variables);
        }

        m_weaponDrawUpdates[pActor->formID] = {waitingFor3D.SpawnRequest.IsWeaponDrawn};

        if (pActor->IsDead() != waitingFor3D.SpawnRequest.IsDead)
            waitingFor3D.SpawnRequest.IsDead ? pActor->Kill() : pActor->RestoreRemoteLife();
        if(placedCorpse&&pActor->IsDead())
        {
            auto& objects=m_world.ctx().at<ObjectService>();
            if(PendingInventorySave::Has(pActor->formID))objects.RestorePendingCorpse(pActor);
            else objects.ApplySharedCorpseInventory(pActor,waitingFor3D.SpawnRequest.InventoryContent);
        }

        if (pActor->IsVampireLord())
            pActor->FixVampireLordModel();

        readyEntities.push_back(entity);

        spdlog::info("Applied 3D for actor, form id: {:X}, dead: {}", pActor->formID, pActor->IsDead());
        RuntimeDiagnostics::RecordLazy("npc_native_ready",[&]{
            const auto& spawn=waitingFor3D.SpawnRequest;
            const auto* actual=pActor->GetLeveledPick();
            const auto* cell=pActor->GetParentCellEx();
            return fmt::format("entity={} epoch={} form={} base={} mod={} generation={} pick={} pick_mod={} local_pick={} cell={} expected_dead={} actual_dead={} player={}",
                spawn.ServerId,spawn.OwnershipEpoch,pActor->formID,spawn.FormId.BaseId,spawn.FormId.ModId,
                spawn.LeveledGeneration,spawn.LeveledNpcPickId.BaseId,spawn.LeveledNpcPickId.ModId,
                actual?actual->formID:0,cell?cell->formID:0,spawn.IsDead,pActor->IsDead(),spawn.IsPlayer);});
    }

    for (auto entity : readyEntities)
    {
        if(!m_world.valid(entity))continue;
        auto* waiting=m_world.try_get<WaitingFor3D>(entity);
        if(!waiting)continue;
        auto drops=std::move(waiting->PendingDrops);
        m_world.remove<WaitingFor3D>(entity);
        for(const auto& drop:drops)
        {
            if(!m_world.valid(entity))break;
            const auto* remote=m_world.try_get<RemoteComponent>(entity);
            if(!remote || remote->Id!=drop.ServerId || remote->OwnershipEpoch!=drop.OwnershipEpoch ||
               remote->FailedLeveledPick || !m_transport.IsOnline() || m_world.IsLoadingSave())break;
            m_world.ctx().at<InventoryService>().OnNotifyInventoryChanges(drop);
        }
        if(!m_world.valid(entity))continue;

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
    // The existing request encodes its actor count in eight bits.
    // Commit cache changes only for a batch accepted by the transport.
    std::vector<std::pair<CacheComponent*,uint32_t>> changed;
    const auto flush=[&]()
    {
        if (message.Changes.empty()) return;
        if (m_transport.Send(message))
            for (const auto& [cache,id]:changed)
                cache->FactionsContent=message.Changes.at(id);
        message.Changes.clear();
        changed.clear();
    };

    auto factionedActors = m_world.view<LocalComponent, CacheComponent, FormIdComponent>();
    for (auto entity : factionedActors)
    {
        auto& formIdComponent = factionedActors.get<FormIdComponent>(entity);
        auto& localComponent = factionedActors.get<LocalComponent>(entity);
        auto& cacheComponent = factionedActors.get<CacheComponent>(entity);

        if (m_pendingLeveledConforms.find(formIdComponent.Id)!=m_pendingLeveledConforms.end()) continue;
        const auto* pForm = TESForm::GetById(formIdComponent.Id);
        const auto* pActor = Cast<Actor>(pForm);
        if (!pActor || pActor->IsDeleted() || pActor->IsDisabled() || pActor->IsStillLoading())
            continue;

        // Check if cached factions and current factions are identical
        auto factions = pActor->GetFactions();

        if (cacheComponent.FactionsContent == factions)
            continue;

        if (message.Changes.size()==255) flush();
        message.Changes[localComponent.Id] = std::move(factions);
        changed.emplace_back(&cacheComponent,localComponent.Id);
    }

    flush();
}

void CharacterService::UpdatePendingActorValues(const NotifyActorValueChanges& message) noexcept
{
    const auto it=m_pendingCellSpawns.find(message.Id);
    if (it==m_pendingCellSpawns.end() || !message.OwnershipEpoch || it->second.Request.OwnershipEpoch!=message.OwnershipEpoch) return;
    for (const auto& [key,value]:message.Values)
        if (key<ActorValueInfo::kActorValueCount && std::isfinite(value) && key!=ActorValueInfo::kDragonSouls)
            it->second.Request.InitialActorValues.ActorValuesList[key]=value;
}

void CharacterService::UpdatePendingActorMaxValues(const NotifyActorMaxValueChanges& message) noexcept
{
    const auto it=m_pendingCellSpawns.find(message.Id);
    if (it==m_pendingCellSpawns.end() || !message.OwnershipEpoch || it->second.Request.OwnershipEpoch!=message.OwnershipEpoch) return;
    for (const auto& [key,value]:message.Values)
        if (key<ActorValueInfo::kActorValueCount && std::isfinite(value) && key!=ActorValueInfo::kDragonSouls)
            it->second.Request.InitialActorValues.ActorMaxValuesList[key]=value;
}

void CharacterService::ApplyPendingReplicaDeath(entt::entity entity,Actor* actor) noexcept
{
    auto* remote=m_world.try_get<RemoteComponent>(entity);
    if (!remote || !remote->PendingDeath) return;
    const auto pending=*remote->PendingDeath;
    // A scalar update from another inherited handler can advance an epoch;
    // never apply an old owner's pending life state to the new authority.
    if (pending.Epoch!=remote->OwnershipEpoch || m_world.any_of<LocalComponent>(entity))
    {
        remote->PendingDeath.reset();
        return;
    }
    if (!actor || actor->IsDeleted() || actor->IsDisabled() || actor->IsStillLoading() ||
        !actor->GetNiNode() || !actor->GetExtension() ||
        actor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
        m_pendingLeveledConforms.count(actor->formID) || m_world.any_of<WaitingFor3D>(entity)) return;
    if (!actor->GetExtension()->IsRemote()) return;
    const auto health=remote->LastHealth;
    // Consume on a usable native actor; don't repeatedly force a native
    // Kill/Resurrect if the engine rejects it (essential/scripted cases).
    remote->PendingDeath.reset();
    if (actor->GetExtension()->IsPlayer() || actor->IsDead()==pending.IsDead) return;
    if (auto* animation=m_world.try_get<RemoteAnimationComponent>(entity))
    {
        animation->TimePoints.clear();
        animation->ReplayCount=0;
        animation->ResetAnimationGraphForReplay=false;
    }
    if (pending.IsDead)
    {
        actor->Kill();
        if (actor->IsDead()) m_world.ctx().at<ObjectService>().RestorePendingCorpse(actor);
    }
    else
    {
        actor->RestoreRemoteLife();
        if (!actor->IsDead()) PendingInventorySave::Erase(actor->formID);
        if (!actor->IsDead() && health && *health>0.f)
            actor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE,ActorValueInfo::kHealth,*health);
    }
}

void CharacterService::UpdatePendingDeathState(const NotifyDeathStateChange& message) noexcept
{
    const auto it=m_pendingCellSpawns.find(message.Id);
    if (it==m_pendingCellSpawns.end() || !message.OwnershipEpoch || it->second.Request.OwnershipEpoch!=message.OwnershipEpoch) return;
    auto& spawn=it->second.Request;
    if (spawn.IsDead!=message.IsDead || message.IsDead) spawn.ActionsToReplay={};
    spawn.IsDead=message.IsDead;
}

void CharacterService::RunPendingCellSpawns() const noexcept
{
    const auto now=m_world.GetTick();
    Vector<CharacterSpawnRequest> ready;
    for (auto it=m_pendingCellSpawns.begin();it!=m_pendingCellSpawns.end();)
    {
        const auto& pending=it->second;
        if (now>=pending.Expires)
        {
            it=m_pendingCellSpawns.erase(it);
            continue;
        }
        const auto& spawn=pending.Request;
        if (!ReplicaCell(m_world,spawn.CellId,spawn.WorldSpaceId,spawn.Position) ||
            (spawn.FormId && !ReadyPlacedReplica(m_world,spawn.FormId)))
        {
            ++it;
            continue;
        }
        ready.push_back(spawn);
        it=m_pendingCellSpawns.erase(it);
    }
    for (const auto& spawn:ready) OnCharacterSpawn(spawn);
}

void CharacterService::RunSpawnUpdates() const noexcept
{
    const auto now=m_world.GetTick();
    std::erase_if(m_replicaRequests,[now](const auto& entry){return now>=entry.second;});
    RunPendingCellSpawns();
    auto invisibleView=m_world.view<RemoteComponent,InterpolationComponent,RemoteAnimationComponent,WaitingFor3D>(entt::exclude<FormIdComponent>);
    Vector<entt::entity> entities(invisibleView.begin(),invisibleView.end());
    for (const auto entity:entities)
    {
        if (!m_world.valid(entity) || !invisibleView.contains(entity)) continue;
        const auto& remote=m_world.get<RemoteComponent>(entity);
        const auto position=m_world.get<InterpolationComponent>(entity).Position;
        const auto& spawn=m_world.get<WaitingFor3D>(entity).SpawnRequest;
        auto* cell=ReplicaCell(m_world,spawn.CellId,spawn.WorldSpaceId,position);
        if (!cell) continue;
        auto* actor=Cast<Actor>(TESForm::GetById(remote.CachedRefId));
        if (!actor)
        {
            if (!spawn.FormId) CreateCharacterForEntity(entity);
            continue;
        }
        if (actor->IsDeleted() || !actor->GetExtension() || !actor->GetExtension()->IsRemote() ||
            (remote.SpawnHandle && actor->GetHandle().handle.iBits!=remote.SpawnHandle)) continue;
        if (actor->GetParentCellEx()!=cell && !actor->IsStillLoading())
            actor->MoveTo(cell,position);
    }
}

void CharacterService::RunExperienceUpdates() noexcept
{
    m_cachedExperience=0.f;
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
        if (!pActor || pActor->IsDeleted() || !pActor->GetExtension() || !pActor->GetExtension()->IsRemote())
        {
            toRemove.push_back(cId);
            continue;
        }
        if (m_pendingLeveledConforms.count(cId) ||
            pActor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None ||
            pActor->IsStillLoading() || !pActor->GetNiNode())
        {
            // Drop old draw requests rather than replaying them on the new
            // template; native-ready setup publishes the current snapshot.
            toRemove.push_back(cId);
            continue;
        }

        if(!pActor->IsDead() && !pActor->actorState.IsBleedingOut() &&
           pActor->actorState.IsWeaponDrawn()!=data.m_drawWeapon)
            pActor->SetWeaponDrawnEx(data.m_drawWeapon);

        if (!data.m_isFirstPass)
            toRemove.push_back(cId);

        data.m_isFirstPass = false;
    }

    for (uint32_t id : toRemove)
        m_weaponDrawUpdates.erase(id);
}
