#include <Services/ObjectService.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <Services/NativeTrade.h>
#include <Services/NativePersonalStorage.h>
#include <Misc/GameVM.h>
#include <Services/NativeHomePurchase.h>
#include <Services/SavedInventoryEvidence.h>
#include <Services/PendingInventorySave.h>
#include <Services/QuestOriginal.h>
#include <Services/QuestService.h>
#include <Services/CharacterService.h>
#include <Games/ActorExtension.h>
#include <VersionDb.h>
#include <Systems/OwnershipSystem.h>
#include <ExtraData/ExtraDataList.h>
#include <SharedContainerDelta.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Forms/TESNPC.h>
#include <optional>
#include <cmath>
#include <Games/Overrides.h>
#include <climits>

#include <World.h>
#include <Services/RunnerService.h>
#include <Events/DisconnectedEvent.h>
#include <Events/UpdateEvent.h>
#include <Events/InventoryChangeEvent.h>
#include <Events/CellChangeEvent.h>
#include <Events/ActivateEvent.h>
#include <Events/LockChangeEvent.h>
#include <Events/ScriptAnimationEvent.h>
#include <Messages/ServerTimeSettings.h>
#include <Messages/AssignObjectsRequest.h>
#include <Messages/AssignObjectsResponse.h>
#include <Messages/ActivateRequest.h>
#include <Messages/NotifyActivate.h>
#include <Messages/LockChangeRequest.h>
#include <Messages/NotifyLockChange.h>
#include <Messages/ScriptAnimationRequest.h>
#include <Messages/NotifyScriptAnimation.h>

#include <PlayerCharacter.h>
#include <AI/AIProcess.h>
#include <Misc/MiddleProcess.h>
#include <Interface/UI.h>
#include <Utils.h>
#include <cstring>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>
#include <Forms/BGSEncounterZone.h>
#include <Forms/TESFaction.h>
#include <Games/TES.h>

#include <inttypes.h>

ObjectService::ObjectService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport)
    : m_world(aWorld)
    , m_transport(aTransport)
{
    m_nativeObservationConnection=aDispatcher.sink<NativeContainerObservedEvent>().connect<&ObjectService::OnNativeContainerObserved>(this);
    m_updateConnection=aDispatcher.sink<UpdateEvent>().connect<&ObjectService::OnUpdate>(this);
    m_disconnectedConnection = aDispatcher.sink<DisconnectedEvent>().connect<&ObjectService::OnDisconnected>(this);
    m_cellChangeConnection = aDispatcher.sink<CellChangeEvent>().connect<&ObjectService::OnCellChange>(this);
    m_onActivateConnection = aDispatcher.sink<ActivateEvent>().connect<&ObjectService::OnActivate>(this);
    m_activateConnection = aDispatcher.sink<NotifyActivate>().connect<&ObjectService::OnActivateNotify>(this);
    m_lockChangeConnection = aDispatcher.sink<LockChangeEvent>().connect<&ObjectService::OnLockChange>(this);
    m_lockChangeNotifyConnection = aDispatcher.sink<NotifyLockChange>().connect<&ObjectService::OnLockChangeNotify>(this);
    m_assignObjectConnection = aDispatcher.sink<AssignObjectsResponse>().connect<&ObjectService::OnAssignObjectsResponse>(this);
    m_scriptAnimationConnection = aDispatcher.sink<ScriptAnimationEvent>().connect<&ObjectService::OnScriptAnimationEvent>(this);
    m_scriptAnimationNotifyConnection = aDispatcher.sink<NotifyScriptAnimation>().connect<&ObjectService::OnNotifyScriptAnimation>(this);

    EventDispatcherManager::Get()->activateEvent.RegisterSink(this);
}

// Find each loaded faction's containers for a jailed player's belongings and stolen items.
// Do not sync them: each player's items must stay separate (#700).
// Only compare the container pointers; never read through them.
Set<const TESObjectREFR*> GetPlayerStashContainers() noexcept
{
    Set<const TESObjectREFR*> containers{};

    ModManager* pModManager = ModManager::Get();
    if (!pModManager)
        return containers;

    for (const TESFaction* pFaction : pModManager->factions)
    {
        if (!pFaction)
            continue;

        if (pFaction->crimeData.playerInventoryContainer)
            containers.insert(pFaction->crimeData.playerInventoryContainer);

        if (pFaction->crimeData.stolenGoodsContainer)
            containers.insert(pFaction->crimeData.stolenGoodsContainer);
    }

    return containers;
}

static bool IsSharedObjectCandidate(const TESObjectREFR* apObject) noexcept
{
    if (!apObject)
        return false;

    if (NativeTrade::IsServiceContainer(apObject) ||
        NativeHomePurchase::IsConstructionHoldingContainer(apObject))
        return false;

    // Quest chests that take the player's whole inventory without going through faction crime data.
    switch (apObject->formID)
    {
    case 0x39CF1: // Don't sync the chest in the "Diplomatic Immunity" quest
        return false;
    case 0x3EF03: // ...as well as in the "No One Escapes Cidhna Mine" quest
        return false;
    default:
        return true;
    }
}

bool ShouldSyncObject(const TESObjectREFR* apObject, const Set<const TESObjectREFR*>& acPlayerStashContainers) noexcept
{
    return IsSharedObjectCandidate(apObject) && !acPlayerStashContainers.contains(apObject);
}

// For one target, do not build a temporary set of every jail/stolen-goods
// container. Compare the same native faction references directly; keep
// the set overload for batch cell observations. No cached ownership.
bool ShouldSyncObject(const TESObjectREFR* apObject) noexcept
{
    if (!IsSharedObjectCandidate(apObject)) return false;
    if (const auto* manager=ModManager::Get())
        for (const auto* faction:manager->factions)
            if (faction && (faction->crimeData.playerInventoryContainer==apObject ||
                faction->crimeData.stolenGoodsContainer==apObject)) return false;
    return true;
}

namespace
{
// AE 1.6.1170: ExtraOwnership (0x21) holds the explicit TESForm*
// at +0x10; Cell may inherit ownership from its encounter zone.
// See CommonLibSSE-NG ExtraOwnership, ExtraEncounterZone, TESObjectCELL
// and TESObjectREFR ownership accessors. Use STR's existing extra list
// reader; no Papyrus callback registration or guessed owner default.
static_assert(sizeof(BSExtraData)==0x10);
static_assert(sizeof(TESForm)==0x20);
static_assert(offsetof(TESObjectCELL,extraData)==0x48);
template<class T>
T* ResidenceExtraPointer(const ExtraDataList& list,uint32_t type) noexcept
{
    const auto* extra=list.GetByType(static_cast<ExtraDataType>(type));
    T* value=nullptr;
    if(extra)std::memcpy(&value,reinterpret_cast<const char*>(extra)+sizeof(BSExtraData),sizeof(value));
    return value;
}
TESForm* ExplicitResidenceOwner(TESObjectREFR* ref) noexcept
{
    auto* list=ref?ref->GetExtraDataList():nullptr;
    return list?ResidenceExtraPointer<TESForm>(*list,0x21):nullptr;
}
TESForm* InteriorResidenceOwner(TESObjectCELL* cell) noexcept
{
    if(!cell)return nullptr;
    if(auto* owner=ResidenceExtraPointer<TESForm>(cell->extraData,0x21))return owner;
    auto* zone=cell->loadedCellData?cell->loadedCellData->encounterZone:
        ResidenceExtraPointer<BGSEncounterZone>(cell->extraData,0x70);
    // BGSEncounterZone::data.zoneOwner follows TESForm (offset 0x20).
    TESForm* owner=nullptr;
    if(zone)std::memcpy(&owner,reinterpret_cast<const char*>(zone)+sizeof(TESForm),sizeof(owner));
    return owner;
}
bool ResidenceFaction(const TESForm* owner) noexcept
{return owner&&static_cast<uint32_t>(owner->formType)==0x0B;}
bool ResidencePlayer(const TESForm* owner,const PlayerCharacter* player) noexcept
{return owner&&player&&owner->formType==FormType::Npc&&(owner->formID==7||owner==player->baseForm);}
struct ResidenceNativeAccess
{
    using CrimeFn=bool(__fastcall*)(TESObjectREFR*);
    using RankFn=int32_t(__fastcall*)(Actor*,TESFaction*,bool);
    CrimeFn Crime{};
    RankFn Rank{};
};
ResidenceNativeAccess ResidenceAccess() noexcept
{
    // CommonLibSSE-NG AE relocation IDs for IsCrimeToActivate and
    // Actor::GetFactionRank(faction, isPlayer). The former is IsOffLimits.
    auto& db=VersionDb::Get();
    if(db.GetLoadedVersionString()!="1.6.1170.0")return {};
    return {reinterpret_cast<ResidenceNativeAccess::CrimeFn>(db.FindAddressById(19827)),
            reinterpret_cast<ResidenceNativeAccess::RankFn>(db.FindAddressById(37676))};
}
}

// Residence is granted by native ownership and access, not by a list
// of houses. For a faction-owned interior require an actual permitted
// sleeping place as well as native membership. Inn rentals have separate
// individual semantics and must not grant ownership of the entire inn.
bool ObjectService::CanAssignPersonalStorage(TESObjectREFR* ref,const char** reason) noexcept
{
    const auto refuse=[&](const char* why){if(reason)*reason=why;return false;};
    if(reason)*reason="eligible";
    auto* player=PlayerCharacter::Get();
    auto* cell=ref?ref->GetParentCellEx():nullptr;
    if (m_world.IsLoadingSave()||!player||!cell||!cell->IsAttached()||
        cell!=player->GetParentCellEx()) return refuse("cell_not_ready");
    if (!(cell->cellFlags&1)) return refuse("not_interior");
    if (!ref->baseForm||ref->baseForm->formType!=FormType::Container||
        ref->IsTemporary()||ref->IsDeleted()||ref->IsDisabled()||ref->IsStillLoading()||
        !ref->GetNiNode()) return refuse("reference_not_ready_or_not_container");
    if (!ShouldSyncObject(ref)||
        (ref->GetExtraDataList()&&ref->GetExtraDataList()->HasQuestObjectAlias()))
        return refuse("protected_or_service_container");
    if (auto* lock=ref->GetLock();lock&&lock->IsLocked()) return refuse("locked");
    auto* manager=ModManager::Get();
    if (!manager) return refuse("mod_manager_missing");
    for (const auto* faction:manager->factions)
        if (faction&&faction->merchantContainer==ref) return refuse("merchant_container");
    auto* vm=GameVM::Get();
    if (!vm||vm->inactive||!vm->virtualMachine) return refuse("vm_not_ready");
    const auto access=ResidenceAccess();
    if(!access.Crime)return refuse("native_access_unavailable");
    if(access.Crime(ref))return refuse("off_limits");
    const auto owns=[&](const TESForm* owner){return ResidencePlayer(owner,player);};
    const auto member=[&](TESForm* faction)
    {
        return access.Rank&&ResidenceFaction(faction)&&
            access.Rank(player,static_cast<TESFaction*>(faction),true)>=0;
    };
    auto* residence=InteriorResidenceOwner(cell);
    auto* chest=ExplicitResidenceOwner(ref);
    if(chest&&!owns(chest)&&
        (!ResidenceFaction(chest)||chest!=residence||!member(chest)))
        return refuse("foreign_chest_owner");
    if(owns(residence))return true;
    if(ResidenceFaction(residence)&&!access.Rank)return refuse("native_rank_unavailable");
    if(!member(residence))return refuse("residence_not_confirmed");
    // Membership alone is not a residence grant. Look for an actual
    // native sleep furniture in the cell with the same faction or player
    // owner, and respect the engine's full ownership check.
    for (auto* bed:cell->GetRefsByFormTypes({static_cast<FormType>(40)}))
    {
        if (!bed||!bed->baseForm||bed->IsTemporary()||bed->IsDeleted()||bed->IsDisabled()||
            bed->IsStillLoading()) continue;
        uint32_t flags{};
        // AE TESFurniture::furnFlags, same inspected donor ABI.
        std::memcpy(&flags,reinterpret_cast<const char*>(bed->baseForm)+0xE4,sizeof(flags));
        if(!(flags&0x80000000u)||access.Crime(bed))continue;
        auto* owner=ExplicitResidenceOwner(bed);
        if(!owner||owns(owner)||owner==residence)return true;
    }
    return refuse("residence_bed_not_confirmed");
}

TESObjectREFR* ObjectService::FindRentalBed(TESObjectREFR* ref) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    // RentRoomScript grants the native bed owner, not the entire cell.
    // The automatic personal access exists only while that grant remains.
    auto* player=PlayerCharacter::Get();
    auto* cell=ref?ref->GetParentCellEx():nullptr;
    if (m_world.IsLoadingSave()||!player||!cell||!cell->IsAttached()||
        cell!=player->GetParentCellEx()||!(cell->cellFlags&1)||
        !ref->baseForm||ref->baseForm->formType!=FormType::Container||
        ref->IsTemporary()||ref->IsDeleted()||ref->IsDisabled()||
        ref->IsStillLoading()||!ref->GetNiNode()) return nullptr;
    auto* manager=ModManager::Get();
    auto* game=GameVM::Get();
    if (!manager||!game||game->inactive||!game->virtualMachine) return nullptr;
    const auto access=ResidenceAccess();
    if(!access.Crime)return nullptr;
    const auto stashes=GetPlayerStashContainers();
    const auto* cellOwner=InteriorResidenceOwner(cell);
    const auto* cellFaction=ResidenceFaction(cellOwner)?cellOwner:nullptr;
    const auto owns=[&](const TESForm* owner){return ResidencePlayer(owner,player);};
    const auto sleep=[](const TESObjectREFR* bed)
    {
        if (!bed||!bed->baseForm||static_cast<uint32_t>(bed->baseForm->formType)!=40||
            bed->IsTemporary()||bed->IsDeleted()||bed->IsDisabled()||bed->IsStillLoading()) return false;
        uint32_t flags{};
        std::memcpy(&flags,reinterpret_cast<const char*>(bed->baseForm)+0xE4,sizeof(flags));
        return (flags&0x80000000u)!=0;
    };
    const auto distance=[](const TESObjectREFR* a,const TESObjectREFR* b)
    {
        const auto dx=a->position.x-b->position.x,dy=a->position.y-b->position.y,dz=a->position.z-b->position.z;
        return dx*dx+dy*dy+dz*dz;
    };
    const auto beds=cell->GetRefsByFormTypes({static_cast<FormType>(40)});
    const auto candidates=cell->GetRefsByFormTypes({FormType::Container});
    const auto eligible=[&](TESObjectREFR* chest,Actor* keeper)
    {
        if (!chest||!chest->baseForm||chest->baseForm->formType!=FormType::Container||
            chest->GetParentCellEx()!=cell||chest->IsTemporary()||chest->IsDeleted()||
            chest->IsDisabled()||chest->IsStillLoading()||!ShouldSyncObject(chest,stashes)||
            (chest->GetExtraDataList()&&chest->GetExtraDataList()->HasQuestObjectAlias())) return false;
        if (auto* lock=chest->GetLock();lock&&lock->IsLocked()) return false;
        for (const auto* faction:manager->factions)
            if (faction&&faction->merchantContainer==chest) return false;
        const auto* owner=ExplicitResidenceOwner(chest);
        // No change to ownership or original inventory: the rented point
        // only opens the local personal stock. Reject third-party owners.
        return !owner||owns(owner)||owner==keeper->baseForm||
            (ResidenceFaction(owner)&&owner==cellFaction);
    };
    TESObjectREFR* selected=nullptr;
    TESObjectREFR* selectedBed=nullptr;
    for (auto* entry:cell->GetRefsByFormTypes({FormType::Npc,FormType::LeveledCharacter}))
    {
        auto* keeper=Cast<Actor>(entry);
        if (!keeper||keeper==player||keeper->GetParentCellEx()!=cell) continue;
        auto* bed=NativeHomePurchase::RentalBed(keeper);
        if (!sleep(bed)||bed->GetParentCellEx()!=cell||
            !owns(ExplicitResidenceOwner(bed))||access.Crime(bed)) continue;
        // Prefer an actual authored default link, using the existing
        // signature-aware callback; if absent keep the native proximity path.
        TESObjectREFR* candidate=NativeHomePurchase::RentalLinkedStorage(bed);
        if (!eligible(candidate,keeper))
        {
            candidate=nullptr;
            // Vanilla RentRoomScript has no chest property. Only accept
            // an unambiguous nearby point on the same floor, clearly
            // nearer this bed than any other bed. No catalog, no guess
            // between competing containers. Ambiguous rooms stay native.
            for (auto* chest:candidates)
            {
                if (!chest||std::abs(chest->position.z-bed->position.z)>96.f||
                    !(distance(chest,bed)<=420.f*420.f)||!eligible(chest,keeper)) continue;
                bool competing=false;
                const auto d=std::sqrt(distance(chest,bed));
                for (auto* other:beds)
                    if (other!=bed&&sleep(other)&&
                        std::sqrt(distance(chest,other))<=d+64.f) {competing=true;break;}
                if (competing) continue;
                if (candidate&&candidate!=chest) {candidate=nullptr;break;}
                candidate=chest;
            }
        }
        if (!candidate) continue;
        if (selected&&(selected!=candidate||selectedBed!=bed)) return nullptr;
        selected=candidate;
        selectedBed=bed;
    }
    return selected==ref?selectedBed:nullptr;
#else
    return nullptr;
#endif
}

bool ObjectService::IsRentedStorage(TESObjectREFR* ref) noexcept
{
    return FindRentalBed(ref)!=nullptr;
}
bool ObjectService::HasRentalBedAccess(TESObjectREFR* bed) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    // Recheck the exact bed already identified by FindRentalBed, never
    // enumerate rooms, actors or containers during an open menu.
    auto* player=PlayerCharacter::Get();
    auto* cell=bed?bed->GetParentCellEx():nullptr;
    auto* game=GameVM::Get();
    if(m_world.IsLoadingSave()||!player||!cell||!cell->IsAttached()||
        cell!=player->GetParentCellEx()||bed->IsDeleted()||bed->IsDisabled()||
        !game||game->inactive||!game->virtualMachine)return false;
    const auto access=ResidenceAccess();
    return access.Crime&&ResidencePlayer(ExplicitResidenceOwner(bed),player)&&!access.Crime(bed);
#else
    return false;
#endif
}

void ObjectService::ResetWorldTracking() noexcept
{
    NativePersonalStorage::ResetSession();
    m_observedGenerations.clear();
    m_nativeResets.clear();
    m_pendingInventories.clear();
    m_snapshotRequests.clear();
    m_nativeObservations.clear();
    m_pendingLocalCell=0;
    ReleaseWorkbench();
    m_vendorForm=0;
    m_vendorReady=false;
    m_advertisedVendor={};
    m_vendorEvidence.clear();
    m_vendorMutations.clear();
}

void ObjectService::OnDisconnected(const DisconnectedEvent&) noexcept
{
    // Preserve unapplied native results independently of the network namespace.
    PendingInventorySave::Detach();
    ResetWorldTracking();
    m_workbench={}; // never retry an old nonce on a new connection
    const auto view=m_world.view<ObjectComponent>();
    Vector<entt::entity> objects(view.begin(),view.end());
    for (auto entity:objects) if (m_world.valid(entity)) m_world.destroy(entity);
}

namespace
{
// Skyrim FURN WBDT (CommonLibSSE-NG TESFurniture::workBenchData,
// 0xE0). This is also the donor's native classification, not a FormID list.
bool IsNativeWorkbench(const TESObjectREFR* ref) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (!ref || !ref->baseForm || static_cast<uint8_t>(ref->baseForm->formType)!=40) return false;
    uint8_t type{};
    std::memcpy(&type,reinterpret_cast<const uint8_t*>(ref->baseForm)+0xE0,sizeof(type));
    return type>=1 && type<=7;
#else
    return false;
#endif
}
bool WorkbenchContext(PlayerCharacter* player,TESObjectREFR* ref,bool construction=false) noexcept
{
    if (!player || !ref || (!construction&&!IsNativeWorkbench(ref)) || ref->IsTemporary() || ref->IsDeleted() ||
        ref->IsDisabled() || ref->IsStillLoading() || player->IsDead()) return false;
    auto* a=player->GetParentCellEx();
    auto* b=ref->GetParentCellEx();
    if (!a || !b || !a->IsAttached() || !b->IsAttached() ||
        (a!=b && (!a->worldspace || a->worldspace!=b->worldspace))) return false;
    return glm::distance(static_cast<const glm::vec3&>(player->position),
                         static_cast<const glm::vec3&>(ref->position))<=350.f;
}
bool ObservedWorkbenchUse(PlayerCharacter* player,TESObjectREFR* ref) noexcept
{
    if (auto* ui=UI::Get();ui && ui->GetMenuOpen(BSFixedString("Crafting Menu"))) return true;
    if (!player || !player->currentProcess || !player->currentProcess->middleProcess) return false;
    const auto handle=player->currentProcess->middleProcess->occupiedFurniture.handle.iBits;
    return handle && ((player->actorState.flags1>>14)&15u)!=0 && TESObjectREFR::GetByHandle(handle)==ref;
}
// CommonLibSSE-NG BarterMenu::GetTargetRefHandle (AE 403520).
// Use the actual native barter target and its already-selected vendor
// faction; do not infer a merchant from dialogue text or a chest catalog.
Actor* CurrentVendorMerchant() noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if(VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0")return nullptr;
    auto* ui=UI::Get();
    if(!ui||!ui->GetMenuOpen(BSFixedString("BarterMenu")))return nullptr;
    const auto* target=reinterpret_cast<const uint32_t*>(VersionDb::Get().FindAddressById(403520));
    auto* merchant=target&&*target?Cast<Actor>(TESObjectREFR::GetByHandle(*target)):nullptr;
    return merchant&&merchant!=PlayerCharacter::Get()&&!merchant->IsDeleted()&&
        !merchant->IsStillLoading()&&merchant->vendorFaction?merchant:nullptr;
#else
    return nullptr;
#endif
}
TESObjectREFR* CurrentVendorContainer() noexcept
{
    auto* merchant=CurrentVendorMerchant();
    auto* ref=merchant?merchant->vendorFaction->merchantContainer:nullptr;
    if(!ref||!ref->baseForm||ref->baseForm->formType!=FormType::Container||
       ref->IsTemporary()||ref->IsDeleted()||ref->IsStillLoading())return nullptr;
    return ref;
}
void RefreshVendorItems(TESObjectREFR* stock) noexcept
{
    auto* merchant=CurrentVendorMerchant();
    if(!merchant||!stock||merchant->vendorFaction->merchantContainer!=stock)return;
    // Use the engine's existing item-list invalidation on the actual
    // stock and native BarterMenu target. No SWF or synthetic transaction.
    stock->UpdateItemList(nullptr);
    merchant->UpdateItemList(nullptr);
}
bool IsReadyContainer(TESObjectREFR* ref,bool nativeVendor=false) noexcept
{
    if (!ref || !ref->baseForm || ref->baseForm->formType!=FormType::Container ||
        ref->IsTemporary() || ref->IsDeleted() || ref->IsStillLoading()) return false;
    auto* cell=ref->GetParentCellEx();
    return cell && (cell->IsAttached() || nativeVendor);
}
// Apply the observed result, not a second activation or a toggle.
// Do not create a lock merely to represent an unlocked object.
void ApplyNativeLockState(TESObjectREFR* ref,const LockData& state) noexcept
{
    if (!ref || ref->IsDeleted() || ref->IsStillLoading()) return;
    auto* cell=ref->GetParentCellEx();
    if (!cell || !cell->IsAttached()) return;
    auto* lock=ref->GetLock();
    if (!lock)
    {
        if (!state.IsLocked) return;
        lock=ref->CreateLock();
        if (!lock) return;
    }
    if (lock->IsLocked()==state.IsLocked && lock->lockLevel==state.LockLevel) return;
    lock->lockLevel=state.LockLevel;
    lock->SetLock(state.IsLocked);
    ref->LockChange(); // existing native real-function wrapper, not the outgoing hook
    RuntimeDiagnostics::RecordLazy("lock_native_readback",[&]{
        auto* actual=ref->GetLock();
        return fmt::format("form={} expected_locked={} expected_level={} known={} actual_locked={} actual_level={}",
            ref->formID,state.IsLocked,static_cast<unsigned>(state.LockLevel),actual!=nullptr,
            actual&&actual->IsLocked(),actual?static_cast<unsigned>(actual->lockLevel):0u);});
}

bool ReadContainerInventory(TESObjectREFR* ref,Inventory& inventory,bool nativeVendor=false) noexcept
{
    if (!IsReadyContainer(ref,nativeVendor)) return false;
    auto* changes=ref->GetContainerChanges();
    if (!changes || !changes->entries) return false; // unknown, not an empty inventory
    auto observed=ref->GetInventory();
    if (!KnownSharedStock(observed)) return false;
    inventory=std::move(observed);
    return true;
}

// Unknown extra data (unresolved display names, ownership, aliases, etc.) is not
// evidence of an interchangeable stack. Only remove from an actual native
// list whose represented properties can be matched; never manufacture a
// removal ExtraDataList or clear/rebuild the whole container.
struct NativeRemoval {ExtraDataList* Extra{};int32_t Count{};};
std::optional<NativeRemoval> FindNativeRemoval(TESObjectREFR* ref,TESBoundObject* base,
                                              const Inventory::Entry& wanted,bool corpse=false,
                                              int64_t required=0) noexcept
{
    auto* changes=ref->GetContainerChanges();
    if (!changes || !changes->entries || !base || wanted.Count<=0) return {};
    bool hasLists=false;
    std::optional<NativeRemoval> first;
    for (auto* change:*changes->entries)
    {
        if (!change || change->form!=base || !change->dataList) continue;
        for (auto* extra:*change->dataList)
        {
            if (!extra) continue;
            hasLists=true;
            bool supported=true;
            unsigned count=0;
            extra->lock.LockForRead();
            for (auto* p=extra->data;p;p=p->next)
            {
                if (++count>128) {supported=false;break;}
                switch (p->GetType())
                {
                    case ExtraDataType::Count: case ExtraDataType::Health:
                    case ExtraDataType::Charge: case ExtraDataType::Enchantment:
                    case ExtraDataType::Poison: case ExtraDataType::Soul:
                    case ExtraDataType::TextDisplayData: break; // Readback below rejects unresolved text
                    case ExtraDataType::Worn: case ExtraDataType::WornLeft:
                        if (!corpse) supported=false;
                        break;
                    default: supported=false;break;
                }
                if (!supported) break;
            }
            extra->lock.UnlockRead();
            if (!supported) continue;
            Inventory::Entry actual{};
            actual.BaseId=wanted.BaseId;
            actual.Count=1;
            TESObjectREFR::GetItemFromExtraData(actual,extra);
            if (corpse) actual.ExtraWorn=actual.ExtraWornLeft=false;
            if (!actual.IsQuestItem && actual.Count>0 && actual.CanBeMerged(wanted))
            {
                if(!first)first=NativeRemoval{extra,std::min(wanted.Count,actual.Count)};
                // Ordinary debit needs only the first matching native list.
                // Preflight must prove the entire requested quantity.
                required-=actual.Count;
                if(required<=0)return first;
            }
        }
    }
    // A null native list is safe only when this base has no native
    // extra-data siblings that could be selected instead. Its quantity
    // was established by the current/credited inventory readback.
    if (!hasLists && !wanted.ContainsExtraData()) return NativeRemoval{nullptr,wanted.Count};
    return {};
}
bool CanRemoveSharedStacks(World& world,TESObjectREFR* ref,const Inventory& debit,bool corpse) noexcept
{
    auto& mods=world.GetModSystem();
    for(auto it=debit.Entries.begin();it!=debit.Entries.end();++it)
    {
        if(it->Count<=0)continue;
        // Split rows may represent one native stack identity. Do not
        // count the same safe native list separately for each row.
        if(std::any_of(debit.Entries.begin(),it,[&](const auto& prior){
            return prior.Count>0&&prior.CanBeMerged(*it);
        }))continue;
        int64_t required=0;
        for(auto tail=it;tail!=debit.Entries.end();++tail)
            if(tail->Count>0&&tail->CanBeMerged(*it))required+=tail->Count;
        auto* base=Cast<TESBoundObject>(TESForm::GetById(mods.GetGameId(it->BaseId)));
        if(!FindNativeRemoval(ref,base,*it,corpse,required))return false;
    }
    return true;
}
int64_t MatchingCount(TESObjectREFR& ref,uint32_t form,const Inventory::Entry& item,bool corpse=false) noexcept
{
    // STR's native filtered reader combines base and extra counts using
    // the same metadata path as a full snapshot, without decoding,
    // merging and allocating unrelated stacks for every operation.
    auto inventory=ref.GetInventory([form](TESForm& f){return f.formID==form;});
    if(corpse)NormalizeCorpseItems(inventory);
    int64_t total=0;
    for(const auto& entry:inventory.Entries)
        if(entry.Count>0&&entry.CanBeMerged(item))total+=entry.Count;
    return total;
}
bool ApplyNativeSharedInventory(World& world,TESObjectREFR* ref,const Inventory& current,const Inventory& desired,bool corpse=false) noexcept
{
    auto& mods=world.GetModSystem();
    const auto supported=[&](const Inventory::Entry& entry)
    {
        if (entry.IsQuestItem) return true; // preserve local native originals
        if (!entry.BaseId || entry.Count<=0 || !entry.HasUsableNameData() || (!corpse && entry.IsWorn()) ||
            !std::isfinite(entry.ExtraCharge) || entry.ExtraCharge<0 ||
            !std::isfinite(entry.ExtraHealth) || entry.ExtraHealth<0 ||
            !Cast<TESBoundObject>(TESForm::GetById(mods.GetGameId(entry.BaseId)))) return false;
        if (entry.ExtraPoisonId && (entry.ExtraPoisonId.ModId==0xffffffffu ||
            !TESForm::GetById(mods.GetGameId(entry.ExtraPoisonId)))) return false;
        if (entry.ExtraEnchantId.ModId==0xffffffffu)
        {
            if (!entry.HasResolvedEnchantEffects()) return false;
            for (const auto& effect:entry.EnchantData.Effects)
                if (!TESForm::GetById(mods.GetGameId(effect.EffectId))) return false;
        }
        else if (entry.ExtraEnchantId && !TESForm::GetById(mods.GetGameId(entry.ExtraEnchantId))) return false;
        return entry.ExtraSoulLevel>=0 && entry.ExtraSoulLevel<=5;
    };
    if (!std::all_of(current.Entries.begin(),current.Entries.end(),supported) ||
        !std::all_of(desired.Entries.begin(),desired.Entries.end(),supported)) return false;
    auto before=current;
    auto after=desired;
    if (corpse) {NormalizeCorpseItems(before);NormalizeCorpseItems(after);}
    if (!KnownSharedStock(before)||!KnownSharedStock(after)) return false;
    before.RemoveByFilter([](const auto& e){return e.IsQuestItem;});
    after.RemoveByFilter([](const auto& e){return e.IsQuestItem;});
    MatchSharedStacks(before,after);
    if (SharedStacksMatched(before,after)) return true;

    // Prove the full debit across all comparable rows before mutating.
    // No pointer is kept across a native inventory mutation.
    if(!CanRemoveSharedStacks(world,ref,before,corpse))return false;

    ScopedInventoryOverride inventory;
    // Credit every missing stack before debiting anything. Verify the
    // actual intermediate inventory contains the original common stacks
    // AND the requested additions. A rejected/partial native add leaves
    // the original property intact rather than proceeding to removals.
    auto credited=current;
    if (corpse) NormalizeCorpseItems(credited);
    credited.RemoveByFilter([](const auto& e){return e.IsQuestItem;});
    for (const auto& entry:after.Entries)
    {
        if (entry.Count<=0) continue;
        const auto form=mods.GetGameId(entry.BaseId);
        const auto count=MatchingCount(*ref,form,entry,corpse);
        ref->AddOrRemoveItem(entry);
        if (MatchingCount(*ref,form,entry,corpse)!=count+entry.Count) return false;
        credited.Entries.push_back(entry);
    }
    auto actualCredit=ref->GetInventory();
    if (corpse) NormalizeCorpseItems(actualCredit);
    actualCredit.RemoveByFilter([](const auto& e){return e.IsQuestItem;});
    if (!SharedCreditConfirmed(actualCredit,credited)) return false;

    // Revalidate the full quantity after credits changed native lists.
    if(!CanRemoveSharedStacks(world,ref,before,corpse))return false;
    for (auto entry:before.Entries)
    {
        if (entry.Count<=0) continue;
        auto* base=Cast<TESBoundObject>(TESForm::GetById(mods.GetGameId(entry.BaseId)));
        // A native call either consumes a positive part of this finite
        // remainder or exits. Never retry a failed or ambiguous debit.
        while (entry.Count>0)
        {
            const auto removal=FindNativeRemoval(ref,base,entry,corpse);
            if (!removal || removal->Count<=0) return false;
            const auto count=MatchingCount(*ref,base->formID,entry,corpse);
            if (count<removal->Count) return false;
            ref->RemoveItem(base,removal->Count,ITEM_REMOVE_REASON::kRemove,removal->Extra,nullptr);
            ref->UpdateItemList(nullptr);
            if (MatchingCount(*ref,base->formID,entry,corpse)!=count-removal->Count) return false;
            entry.Count-=removal->Count;
        }
    }
    auto actual=ref->GetInventory();
    auto expected=desired;
    if (corpse) {NormalizeCorpseItems(actual);NormalizeCorpseItems(expected);}
    actual.RemoveByFilter([](const auto& e){return e.IsQuestItem;});
    expected.RemoveByFilter([](const auto& e){return e.IsQuestItem;});
    MatchSharedStacks(actual,expected);
    return SharedStacksMatched(actual,expected);
}
}

namespace
{
bool CorpseIdentity(Actor* actor,uint32_t& pick) noexcept
{
    if(!actor||actor==PlayerCharacter::Get()||actor->GetExtension()->IsPlayer()||
       actor->IsTemporary()||!actor->IsDead()||actor->IsDeleted()||actor->IsDisabled()||
       actor->IsStillLoading()||actor->IsCommandedActor()||!actor->baseForm||
       actor->GetExtension()->Reconciliation!=ActorExtension::ReconciliationStage::None)return false;
    auto* cell=actor->GetParentCellEx();
    if(!cell||!cell->IsAttached())return false;
    const auto* selected=actor->GetLeveledPick();
    pick=selected?selected->formID:0;
    if(pick>=0xff000000u||(!pick&&actor->baseForm->IsTemporary()))return false;
    const auto* changes=actor->GetContainerChanges();
    return changes&&changes->entries;
}
}
void ObjectService::PreparePendingActivation(TESObjectREFR* ref) noexcept
{
    if(!ref||m_world.IsLoadingSave()||!PendingInventorySave::Has(ref->formID))return;
    auto* player=PlayerCharacter::Get();
    auto* ui=UI::Get();
    if(!player||!ui||ui->GetMenuOpen(BSFixedString("ContainerMenu"))||
       ui->GetMenuOpen(BSFixedString("BarterMenu"))||
       ref->GetParentCellEx()!=player->GetParentCellEx()||m_nativeResets.contains(ref->formID))return;
    // Do not touch active native inventory rows or redirect a private
    // storage activation. Only already-ready pending common property.
    if(auto* actor=Cast<Actor>(ref))RestorePendingCorpse(actor);
    else RestorePendingInventory(ref);
}
bool ObjectService::RestorePendingCorpse(Actor* actor,const Inventory* confirmed) noexcept
{
    if(m_world.IsLoadingSave()||!actor||!PendingInventorySave::Has(actor->formID)||
       !PendingInventorySave::IsCorpse(actor->formID)||
       !m_world.GetCharacterService().CanRecoverCorpse(actor->formID))return false;
    uint32_t pick{};
    if(!CorpseIdentity(actor,pick))return false;
    const auto form=actor->formID;
    auto& mods=m_world.GetModSystem();
    const auto apply=[&]() noexcept
    {
        Inventory pending{};
        bool exact{},conflict{};
        if(!PendingInventorySave::Read(mods,form,actor->GetParentCellEx()->formID,false,pending,exact,true,pick,&conflict))
            return false;
        if(conflict)
        {
            auto current=actor->GetInventory();
            NormalizeCorpseItems(current);NormalizeCorpseItems(pending);
            if(!PendingInventoryCovered(current,pending))return false;
            if(!m_transport.IsOnline())return true;
            if(!confirmed)return false;
            auto canonical=*confirmed;NormalizeCorpseItems(canonical);
            return PendingInventoryCovered(current,canonical)&&PendingInventoryCovered(canonical,current);
        }
        // A saved native corpse is necessary when the session cycle is
        // unknown. A new living/dead incarnation is not a saved candidate.
        if(!exact&&!SavedInventoryEvidence::Known(form))return false;
        if(!exact)
        {
            auto current=actor->GetInventory();
            if(!MergeSavedCorpseInventory(current,pending))return false;
            pending=std::move(current);
        }
        return ApplySharedCorpseInventory(actor,pending);
    };
    bool applied=false;
    if(m_transport.IsOnline())applied=apply();
    else if(!m_transport.HasWorldSession())
    {
        ModSystem::ScopedLocalForms local;
        applied=apply();
    }
    if(applied)
    {
        PendingInventorySave::Erase(form);SavedInventoryEvidence::Remember(form);
        if(m_transport.IsOnline())
            for(auto entity:m_world.view<FormIdComponent,WaitingFor3D>())
                if(m_world.get<FormIdComponent>(entity).Id==form)
                    m_world.get<WaitingFor3D>(entity).SpawnRequest.InventoryContent=actor->GetActorInventory();
    }
    return applied;
}
void ObjectService::OnSharedCorpseSnapshot(const NotifyInventorySnapshot& message) noexcept
{
    if(m_world.IsLoadingSave()||!m_transport.IsOnline()||!message.CorpseReference||
       !message.CorpseCell||!message.CorpseGeneration||message.CorpseBasis>ObjectData::LiveInventory||
       !KnownCorpseStock(message.CurrentInventory))return;
    auto& mods=m_world.GetModSystem();
    const auto form=mods.GetGameId(message.CorpseReference);
    const auto cell=mods.GetGameId(message.CorpseCell);
    const auto pick=message.CorpsePick?mods.GetGameId(message.CorpsePick):0;
    if(!form||form==0x14||form>=0xff000000u||!cell||(message.CorpsePick&&!pick)||
       !m_world.GetCharacterService().CanRecoverCorpse(form,message.CorpseGeneration))return;
    const bool exact=message.CorpseBasis==ObjectData::LiveInventory&&
        m_world.GetCharacterService().KnownCorpseCycle(form,message.CorpseGeneration);
    auto* actor=Cast<Actor>(TESForm::GetById(form));
    uint32_t nativePick{};
    const bool ready=CorpseIdentity(actor,nativePick)&&nativePick==pick&&actor->GetParentCellEx()->formID==cell;
    // The existing actor association still guards the live fast path;
    // an unloaded or as-yet-unassigned actor uses the saved candidate.
    bool associated=false;
    if(m_world.GetCharacterService().KnownCorpseCycle(form,message.CorpseGeneration)&&
       ready&&message.ServerId&&message.OwnershipEpoch)
    {
        auto entity=OwnershipSystem::AcceptRemoteUpdate(m_world,message.ServerId,message.OwnershipEpoch);
        if(!entity)entity=OwnershipSystem::AcceptOwnerUpdate(m_world,message.ServerId,message.OwnershipEpoch);
        if(entity)
            if(const auto* local=m_world.try_get<FormIdComponent>(*entity))associated=local->Id==form;
    }
    if(associated&&!PendingInventorySave::Conflicted(form)&&(!PendingInventorySave::Has(form)||exact)&&
       ApplySharedCorpseInventory(actor,message.CurrentInventory))
    {
        PendingInventorySave::Erase(form);
        for(auto entity:m_world.view<FormIdComponent,WaitingFor3D>())
            if(m_world.get<FormIdComponent>(entity).Id==form)
                m_world.get<WaitingFor3D>(entity).SpawnRequest.InventoryContent=actor->GetActorInventory();
        return;
    }
    ObjectData data{};
    data.Id=message.CorpseReference;data.CellId=message.CorpseCell;
    data.HasInventory=true;data.InventoryGeneration=message.CorpseGeneration;
    data.InventoryBasis=message.CorpseBasis;data.CurrentInventory=message.CurrentInventory;
    if(!PendingInventorySave::Store(mods,data,exact,true,pick))
    {
        PendingInventorySave::MarkConflict(form);
        spdlog::warn("STM corpse {:X}: pending snapshot not stored",form);
        return;
    }
    if(ready)RestorePendingCorpse(actor,associated?&message.CurrentInventory:nullptr);
}
bool ObjectService::ApplySharedCorpseInventory(Actor* actor,const Inventory& desired) noexcept
{
    uint32_t pick{};
    if(!CorpseIdentity(actor,pick)||!m_world.GetCharacterService().CanRecoverCorpse(actor->formID)||
        PendingInventorySave::Conflicted(actor->formID))return false;
    return ApplyNativeSharedInventory(m_world,actor,actor->GetInventory(),desired,true);
}
bool ObjectService::IsNativeVendorStock(TESObjectREFR* ref) noexcept
{
    return ref&&World::Exists()&&World::Get().IsGameThread()&&CurrentVendorContainer()==ref;
}
void ObjectService::ObserveVendorMutation(uint32_t form) noexcept
{
    if(!m_observedGenerations.contains(form))
    {
        m_vendorMutations.insert(form);
        m_nativeObservations.insert_or_assign(form,true);
    }
}
namespace
{
bool MapPlacedObjectId(ModSystem& mods,uint32_t form,GameId& id) noexcept
{
    id={};
    GameId mapped{};
    if(!form||form>=0xff000000u||!mods.GetServerModId(form,mapped)||!mapped||
       mapped.ModId==0xffffffffu||mods.GetGameId(mapped)!=form)return false;
    id=mapped;
    return true;
}
}
GameId ObjectService::SharedContainerId(TESObjectREFR* ref,bool observedVendor) noexcept
{
    if (ref)
        if (const auto reset=m_nativeResets.find(ref->formID);reset!=m_nativeResets.end()) return {};
    const bool nativeVendor=ref && (observedVendor||CurrentVendorContainer()==ref);
    if (!IsReadyContainer(ref,nativeVendor) || !ShouldSyncObject(ref)) return {};
    GameId id{};
    if(!MapPlacedObjectId(m_world.GetModSystem(),ref->formID,id))return {};
    return id;
}

void ObjectService::OnNativeContainerObserved(const NativeContainerObservedEvent& event) noexcept
{
    if (!m_world.IsLoadingSave()&&(m_transport.IsOnline()||PendingInventorySave::Has(event.FormId)))
    {
        if(event.Generated)
            if(auto it=m_vendorEvidence.find(event.FormId);it!=m_vendorEvidence.end())it->second.Generated=true;
        m_nativeObservations.try_emplace(event.FormId,false);
    }
}

bool ObjectService::TryBeginWorkbench(TESObjectREFR* ref,uint8_t unk,bool processing) noexcept
{
    if (!m_transport.IsOnline() || !m_world.GetPartyService().IsInParty() ||
        m_world.IsLoadingSave()) return false;
    const bool construction=NativeHomePurchase::IsConstructionStation(ref)&&
        m_world.GetPartyService().GetPartyMembers().size()==2;
    if (!construction&&!IsNativeWorkbench(ref)) return false;
    auto* player=PlayerCharacter::Get();
    if (!WorkbenchContext(player,ref,construction)) return false; // native game owns normal admission
    if (m_workbench.Releasing && !construction) return false; // allow ordinary native use during network failure
    if (m_workbench.Nonce) return true;
    auto& mods=m_world.GetModSystem();
    GameId id{},cell{};
    if (!mods.GetServerModId(ref->formID,id) || !id ||
        !mods.GetServerModId(player->GetParentCellEx()->formID,cell) || !cell) return false;
    if (!++m_nextWorkbenchNonce) ++m_nextWorkbenchNonce;
    ActivateRequest request{};
    request.Id=id;
    request.CellId=cell;
    request.WorkbenchOp=construction?ActivateRequest::ReserveConstructionWorkbench:ActivateRequest::ReserveWorkbench;
    request.WorkbenchNonce=m_nextWorkbenchNonce;
    if (!m_transport.Send(request))
    {
        if (construction&&m_transport.IsOnline())
        {
            Utils::ShowHudMessage("Не удалось запросить строительный станок. Повторите активацию.");
            return true;
        }
        return false;
    }
    m_workbench.Id=id;
    m_workbench.Cell=cell;
    m_workbench.Form=ref->formID;
    m_workbench.PlayerCell=player->GetParentCellEx()->formID;
    m_workbench.Nonce=request.WorkbenchNonce;
    m_workbench.Unk=unk;
    m_workbench.Processing=processing;
    m_workbench.Construction=construction;
    if (construction)
        for (auto id:m_world.GetPartyService().GetPartyMembers())
            if (id!=m_transport.GetLocalPlayerId()) m_workbench.Peer=id;
    m_workbench.Deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    return true; // defer just this native interaction until the reply
}
void ObjectService::ReleaseWorkbench() noexcept
{
    if (!m_workbench.Nonce) return;
    if (m_transport.IsOnline())
    {
        ActivateRequest request{};
        request.Id=m_workbench.Id;
        request.CellId=m_workbench.Cell;
        request.WorkbenchOp=ActivateRequest::ReleaseWorkbench;
        request.WorkbenchNonce=m_workbench.Nonce;
        if (!m_transport.Send(request))
        {
            m_workbench.Releasing=true;
            m_workbench.Deadline=std::chrono::steady_clock::now()+std::chrono::seconds(1);
            return;
        }
    }
    m_workbench={};
}
void ObjectService::StartWorkbench(bool coordinated) noexcept
{
    auto* player=PlayerCharacter::Get();
    auto* ref=Cast<TESObjectREFR>(TESForm::GetById(m_workbench.Form));
    if (!WorkbenchContext(player,ref,m_workbench.Construction) || player->GetParentCellEx()->formID!=m_workbench.PlayerCell ||
        (m_workbench.Construction&&(!m_transport.IsOnline()||
            m_world.GetPartyService().GetPartyMembers().size()!=2||
            std::find(m_world.GetPartyService().GetPartyMembers().begin(),m_world.GetPartyService().GetPartyMembers().end(),
                m_workbench.Peer)==m_world.GetPartyService().GetPartyMembers().end())) ||
        ((player->actorState.flags1>>14)&15u)!=0)
    {ReleaseWorkbench();return;}
    const auto use=m_workbench;
    if (!coordinated) ReleaseWorkbench();
    else
    {
        m_workbench.Started=true;
        m_workbench.Deadline=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    }
    // Existing native wrapper bypasses HookActivate. Replicate the ordinary
    // activation once after success; no custom crafting/menu/material logic.
    auto& runner=m_world.GetRunner();
    const auto ticket=runner.WorldTicket();
    const ActivateEvent event(ref,player,nullptr,1,use.Processing,use.Unk,TESObjectREFR::kNone);
    const bool activated=ref->Activate(player,use.Unk,nullptr,1,use.Processing);
    if (!runner.AllowsWorldTicket(ticket)) return;
    if (!activated)
    {
        if (coordinated && m_workbench.Nonce==use.Nonce) ReleaseWorkbench();
        return;
    }
    OnActivate(event);
}
void ObjectService::OnWorkbenchReply(const NotifyActivate& reply) noexcept
{
    if (!m_workbench.Nonce || m_workbench.Releasing || m_workbench.Started ||
        reply.Id!=m_workbench.Id || reply.WorkbenchNonce!=m_workbench.Nonce) return;
    if (reply.WorkbenchOp==NotifyActivate::WorkbenchBusy)
    {
        const bool construction=m_workbench.Construction;
        ReleaseWorkbench();
        Utils::ShowHudMessage(construction?"Другой игрок уже использует строительный станок.":"Станок пока занят другим игроком.");
        return;
    }
    if (reply.WorkbenchOp==NotifyActivate::WorkbenchGranted) StartWorkbench(true);
}
void ObjectService::UpdateWorkbench() noexcept
{
    if (!m_workbench.Nonce) return;
    if (m_workbench.Releasing)
    {
        if (!m_transport.IsOnline() || std::chrono::steady_clock::now()>=m_workbench.Deadline)
            ReleaseWorkbench();
        return;
    }
    auto* player=PlayerCharacter::Get();
    auto* ref=Cast<TESObjectREFR>(TESForm::GetById(m_workbench.Form));
    if (!m_transport.IsOnline() || !m_world.GetPartyService().IsInParty() || m_world.IsLoadingSave() ||
        !WorkbenchContext(player,ref,m_workbench.Construction) || player->GetParentCellEx()->formID!=m_workbench.PlayerCell)
    {ReleaseWorkbench();return;}
    if (m_workbench.Construction)
    {
        const auto& members=m_world.GetPartyService().GetPartyMembers();
        if (members.size()!=2||std::find(members.begin(),members.end(),m_workbench.Peer)==members.end())
        {ReleaseWorkbench();return;}
    }
    const auto now=std::chrono::steady_clock::now();
    if (!m_workbench.Started)
    {
        // A missing response cannot leave ordinary native crafting blocked.
        // Fall back once, only while the original local context still exists.
        if (now>=m_workbench.Deadline)
        {
            // The agreed construction lock is group-wide, including
            // different estates. Do not silently bypass it online.
            // Solo/disconnected play continues via ordinary native activation.
            if (m_workbench.Construction)
            {
                ReleaseWorkbench();
                Utils::ShowHudMessage("Не получено разрешение на строительный станок. Повторите активацию.");
            }
            else StartWorkbench(false);
        }
        return;
    }
    if (ObservedWorkbenchUse(player,ref)) m_workbench.Observed=true;
    else if (m_workbench.Observed || now>=m_workbench.Deadline) ReleaseWorkbench();
}

void ObjectService::ObserveLocalCell(TESObjectCELL* cell) noexcept
{
    if(!PendingInventorySave::Any()){m_pendingLocalCell=0;return;}
    if(!cell||!cell->IsAttached()||cell->formID==m_pendingLocalCell)return;
    m_pendingLocalCell=cell->formID;
    const Vector<FormType> types={FormType::Container};
    for(auto* ref:cell->GetRefsByFormTypes(types))
        if(ref&&PendingInventorySave::Has(ref->formID))
            m_nativeObservations.insert_or_assign(ref->formID,true);
}
void ObjectService::OnUpdate(const UpdateEvent&) noexcept
{
    UpdateWorkbench();
    const bool online=m_transport.IsOnline();
    auto* vendor=!m_world.IsLoadingSave()&&(online||PendingInventorySave::Any())?CurrentVendorContainer():nullptr;
    const auto vendorForm=vendor?vendor->formID:0;
    if (vendorForm!=m_vendorForm) m_vendorReady=false;
    m_vendorForm=vendorForm;
    GameId view{};
    if(online&&vendor&&ShouldSyncObject(vendor))
        MapPlacedObjectId(m_world.GetModSystem(),vendorForm,view);
    // Only the currently open stock identity is advertised. This lets a
    // native reset avoid replacing the stock while a peer uses the same
    // VENC from a different merchant CELL.
    if(online&&view!=m_advertisedVendor)
    {
        AssignObjectsRequest presence{};
        presence.HasVendorView=true;presence.VendorView=view;
        if(m_transport.Send(presence))m_advertisedVendor=view;
    }
    // A native generation callback plus an advancing engine vendor
    // restock marker for the same faction/reference is stronger than a
    // menu reopen, elapsed time or a changed inventory alone.
    if(vendor)
    {
        auto* merchant=CurrentVendorMerchant();
        if(merchant&&merchant->vendorFaction->merchantContainer==vendor)
        {
            const auto* faction=merchant->vendorFaction;
            const auto it=m_vendorEvidence.find(vendorForm);
            const bool inspect=!m_vendorReady||it==m_vendorEvidence.end()||
                it->second.Generated||it->second.Faction!=faction->formID||
                it->second.LastDayReset!=faction->lastDayReset;
            const auto* changes=inspect?vendor->GetContainerChanges():nullptr;
            if(changes&&changes->entries)
            {
                const bool reset=online&&it!=m_vendorEvidence.end()&&NativeVendorRestockObserved(
                    faction->formID,it->second.Faction,it->second.LastDayReset,faction->lastDayReset,
                    it->second.Generated,m_observedGenerations.contains(vendorForm),
                    m_nativeResets.contains(vendorForm));
                if(reset)ObserveNativeReset(vendorForm);
                // Consume native generation evidence at the next ready
                // observation. Do not retain it until an unrelated future
                // marker change, or guess reset from either signal alone.
                m_vendorEvidence.insert_or_assign(vendorForm,VendorEvidence{faction->formID,faction->lastDayReset,false});
                if(!m_vendorReady)
                {
                    m_vendorReady=true;
                    m_nativeObservations.insert_or_assign(vendorForm,true);
                }
            }
        }
    }
    if (m_nativeObservations.empty()) return;
    // Consume actual observations once, after RunnerService drains native
    // change events. No periodic scan and no forced inventory generation.
    auto observed=std::move(m_nativeObservations);
    m_nativeObservations.clear();
    auto vendorMutations=std::move(m_vendorMutations);
    m_vendorMutations.clear();
    if (m_world.IsLoadingSave()||(!online&&m_transport.HasWorldSession())) return;
    AssignObjectsRequest request{};
    for (const auto& [form,force]:observed)
    {
        auto* ref=Cast<TESObjectREFR>(TESForm::GetById(form));
        // A previous ESS/session's pending data is a saved candidate, not
        // a fresh server generation. Materialize it before advertising the
        // local native inventory. Current-session pending snapshots use the
        // existing authoritative assignment route instead.
        if(PendingInventorySave::Has(form)&&(!online||PendingInventorySave::Restored(form)||PendingInventorySave::Conflicted(form)))
            RestorePendingInventory(ref);
        if(!online)continue;
        const bool observedVendor=(vendor&&vendor==ref)||vendorMutations.contains(form);
        const bool resetting=m_nativeResets.contains(form);
        if (resetting && (m_nativeResets.at(form).Conflicted||m_nativeResets.at(form).Sent)) continue;
        GameId id{};
        if (resetting)
        {
            if (!ref || !IsReadyContainer(ref,observedVendor) || !ShouldSyncObject(ref) ||
                !MapPlacedObjectId(m_world.GetModSystem(),form,id)) continue;
        }
        else id=SharedContainerId(ref,observedVendor);
        if (!id) continue;
        if (!force && m_observedGenerations.contains(form) && !m_pendingInventories.contains(id) &&
            !m_nativeResets.contains(form)) continue;
        ObjectData data{};
        if (!MakeObjectData(ref,data,observedVendor)) continue;
        // An unresolved saved candidate is not an authoritative generated
        // baseline. This does not block the native menu or the rest of play.
        if(PendingInventorySave::Restored(form))data.HasInventory=false;
        if(!force&&!data.HasInventory)continue;
        // The server returns its latest shared state, not an old client
        // pending snapshot; first native results are admitted normally.
        request.Objects.push_back(std::move(data));
    }
    SendAssignment(request);
}

bool ObjectService::MakeObjectData(TESObjectREFR* ref,ObjectData& data,bool observedVendor) noexcept
{
    if (!ref || !ref->baseForm) return false;
    auto* cell=ref->GetParentCellEx();
    if (!cell) return false;
    auto& mods=m_world.GetModSystem();
    if(!MapPlacedObjectId(mods,ref->formID,data.Id)||!MapPlacedObjectId(mods,cell->formID,data.CellId))return false;
    if(auto* space=ref->GetWorldSpace();space&&!MapPlacedObjectId(mods,space->formID,data.WorldSpaceId))return false;
    data.CurrentCoords=GridCellCoords::CalculateGridCellCoords(ref->position.x,ref->position.y);
    if (cell->IsAttached() && !ref->IsDeleted() && !ref->IsStillLoading())
    {
        data.HasLockState=true;
        if (auto* lock=ref->GetLock())
        {
            data.CurrentLockData.IsLocked=lock->IsLocked();
            data.CurrentLockData.LockLevel=lock->lockLevel;
        }
    }
    if (ref->baseForm->formType==FormType::Container)
    {
        if (ref->IsTemporary()) return false; // no canonical cross-client identity
        data.VendorInventory=observedVendor||CurrentVendorContainer()==ref;
        data.HasInventory=ReadContainerInventory(ref,data.CurrentInventory,data.VendorInventory);
        if (const auto seen=m_observedGenerations.find(ref->formID);seen!=m_observedGenerations.end())
            data.InventoryGeneration=seen->second;
        else if (data.HasInventory && SavedInventoryEvidence::Known(ref->formID))
            data.InventoryBasis=ObjectData::SavedInventory;
        if (const auto reset=m_nativeResets.find(ref->formID);reset!=m_nativeResets.end())
        {
            // No ordinary assignment may disguise an unresolved native
            // cycle or produce a second response while reset is in flight.
            if (reset->second.Sent||reset->second.Conflicted||!data.HasInventory) return false;
            data.NativeReset=true;
            data.InventoryGeneration=reset->second.Generation;
        }
    }
    return true;
}

void ObjectService::SendAssignment(AssignObjectsRequest& request) noexcept
{
    if (request.Objects.empty() || !m_transport.Send(request)) return;
    for (const auto& data:request.Objects)
        if (data.NativeReset)
        {
            const auto form=m_world.GetModSystem().GetGameId(data.Id);
            if (auto it=m_nativeResets.find(form);it!=m_nativeResets.end() &&
                it->second.Generation==data.InventoryGeneration) it->second.Sent=true;
        }
}

void ObjectService::ObserveNativeReset(uint32_t formId) noexcept
{
    if (!m_transport.IsOnline() || m_world.IsLoadingSave()) return;
    auto* ref=Cast<TESObjectREFR>(TESForm::GetById(formId));
    if (!ref || !ref->baseForm || ref->baseForm->formType!=FormType::Container || ref->IsTemporary() ||
        NativeTrade::IsServiceContainer(ref)||NativeHomePurchase::IsConstructionHoldingContainer(ref)) return;
    m_vendorEvidence.erase(formId); // a real TESResetEvent supersedes marker evidence
    const auto seen=m_observedGenerations.find(formId);
    GameId id{};
    if (m_world.GetModSystem().GetServerModId(formId,id)) m_pendingInventories.erase(id);
    PendingInventorySave::Erase(formId);
    if (seen!=m_observedGenerations.end())
    {
        m_nativeResets.try_emplace(formId,NativeReset{seen->second,false});
        // If this is the current native merchant stock, let the existing
        // menu readiness observation submit the real reset result.
        if (ref==CurrentVendorContainer()) m_vendorReady=false;
    }
}

void ObjectService::FlushNativeResets() noexcept
{
    if (m_nativeResets.empty() || !m_transport.IsOnline() || m_world.IsLoadingSave()) return;
    auto* player=PlayerCharacter::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    if (!cell) return;
    const auto stashes=GetPlayerStashContainers();
    AssignObjectsRequest request{};
    for (const auto& [form,reset]:m_nativeResets)
    {
        if (reset.Sent||reset.Conflicted) continue;
        auto* ref=Cast<TESObjectREFR>(TESForm::GetById(form));
        ObjectData data{};
        if (!ref || (ref->GetParentCellEx()!=cell&&CurrentVendorContainer()!=ref) ||
            !ShouldSyncObject(ref,stashes) || !MakeObjectData(ref,data) || !data.NativeReset) continue;
        request.Objects.push_back(std::move(data));
    }
    SendAssignment(request);
}

void ObjectService::OnCellChange(const CellChangeEvent&) noexcept
{
    if (!m_transport.IsConnected() || m_world.IsLoadingSave()) return;
    auto* player=PlayerCharacter::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    if (!cell) return;
    Vector<FormType> types={FormType::Container,FormType::Door};
    const auto stashes=GetPlayerStashContainers();
    AssignObjectsRequest request{};
    for (auto* ref:cell->GetRefsByFormTypes(types))
    {
        if (!ShouldSyncObject(ref,stashes)) continue;
        if (ref->baseForm && ref->baseForm->formType==FormType::Container)
        {
            // First read after the frame's queued deltas have been sent.
            m_nativeObservations.insert_or_assign(ref->formID,true);
            continue;
        }
        ObjectData data{};
        if (MakeObjectData(ref,data)) request.Objects.push_back(std::move(data));
    }
    SendAssignment(request);
}

bool ObjectService::ApplySharedInventory(TESObjectREFR* ref,const ObjectData& data) noexcept
{
    const bool nativeVendor=data.VendorInventory && ref && CurrentVendorContainer()==ref;
    if (!data.HasInventory || !data.InventoryGeneration || !IsReadyContainer(ref,nativeVendor) ||
        PendingInventorySave::Conflicted(ref->formID) ||
        !ShouldSyncObject(ref)) return false;
    auto& mods=m_world.GetModSystem();
    auto* cell=ref->GetParentCellEx();
    if (mods.GetGameId(data.CellId)!=cell->formID) return false;
    Inventory current{};
    if (!ReadContainerInventory(ref,current,nativeVendor)) return false;
    const bool applied=ApplyNativeSharedInventory(m_world,ref,current,data.CurrentInventory);
    RuntimeDiagnostics::RecordLazy("container_native_snapshot",[&]{return fmt::format(
        "base={} mod={} form={} generation={} vendor={} expected_rows={} previous_rows={} applied={}",
        data.Id.BaseId,data.Id.ModId,ref->formID,data.InventoryGeneration,nativeVendor,
        data.CurrentInventory.Entries.size(),current.Entries.size(),applied);});
    if(nativeVendor)RefreshVendorItems(ref);
    if(!applied)return false;
    m_observedGenerations.insert_or_assign(ref->formID,data.InventoryGeneration);
    return true;
}

bool ObjectService::RestorePendingInventory(TESObjectREFR* ref,const ObjectData* confirmed) noexcept
{
    if(m_world.IsLoadingSave()||!ref||m_nativeResets.contains(ref->formID)||
       !PendingInventorySave::Has(ref->formID))return false;
    const bool nativeVendor=CurrentVendorContainer()==ref;
    if(!IsReadyContainer(ref,nativeVendor)||!ShouldSyncObject(ref))return false;
    auto* cell=ref->GetParentCellEx();
    auto& mods=m_world.GetModSystem();
    const auto apply=[&]() noexcept
    {
        Inventory pending{},current{};
        bool exact{},conflict{};
        if(!PendingInventorySave::Read(mods,ref->formID,cell->formID,nativeVendor,pending,exact,false,0,&conflict)||
           !ReadContainerInventory(ref,current,nativeVendor))return false;
        if(conflict)
        {
            if(!PendingInventoryCovered(current,pending))return false;
            if(!m_transport.IsOnline())return true;
            // Do not retire a conflict and then accept an unrelated
            // canonical snapshot which could delete the local additions.
            return confirmed&&confirmed->HasInventory&&confirmed->InventoryGeneration&&
                mods.GetGameId(confirmed->CellId)==cell->formID&&
                PendingInventoryCovered(current,confirmed->CurrentInventory)&&
                PendingInventoryCovered(confirmed->CurrentInventory,current);
        }
        // Only a positively observed, unchanged local session cycle
        // permits exact replacement. Across ESS/restart the fallback is
        // D-12 non-destructive merge, including a known empty record.
        auto desired=pending;
        if(!exact)
        {
            desired=current;
            if(!MergeSavedInventory(desired,pending))return false;
        }
        if(!ApplyNativeSharedInventory(m_world,ref,current,desired))return false;
        return true;
    };
    bool applied=false;
    if(m_transport.IsOnline())applied=apply();
    else if(!m_transport.HasWorldSession())
    {
        ModSystem::ScopedLocalForms local;
        applied=apply();
    }
    if(nativeVendor)RefreshVendorItems(ref);
    if(!applied)return false;
    RuntimeDiagnostics::RecordLazy("container_pending_restore",[&]{return fmt::format(
        "form={} cell={} vendor={} online={} applied=true",ref->formID,cell->formID,nativeVendor,
        m_transport.IsOnline());});
    PendingInventorySave::Erase(ref->formID);
    SavedInventoryEvidence::Remember(ref->formID);
    if(confirmed&&confirmed->InventoryGeneration)m_observedGenerations.insert_or_assign(ref->formID,confirmed->InventoryGeneration);
    else m_observedGenerations.erase(ref->formID);
    if(m_transport.IsOnline())
    {
        GameId id{};
        if(mods.GetServerModId(ref->formID,id))m_pendingInventories.erase(id);
        if(!confirmed)m_nativeObservations.insert_or_assign(ref->formID,true);
    }
    return true;
}

void ObjectService::KeepPendingInventory(uint32_t form,const ObjectData& data) noexcept
{
    const bool first=!m_pendingInventories.contains(data.Id);
    m_pendingInventories.insert_or_assign(data.Id,data);
    const auto seen=m_observedGenerations.find(form);
    const bool exact=seen!=m_observedGenerations.end()&&seen->second==data.InventoryGeneration&&
        !m_nativeResets.contains(form);
    const bool stored=PendingInventorySave::Store(m_world.GetModSystem(),data,exact);
    RuntimeDiagnostics::RecordLazy("container_pending_store",[&]{return fmt::format(
        "base={} mod={} form={} generation={} exact={} known={} rows={} stored={}",
        data.Id.BaseId,data.Id.ModId,form,data.InventoryGeneration,exact,data.HasInventory,
        data.CurrentInventory.Entries.size(),stored);});
    if(!stored)
    {
        // A failed encoding must not discard the only recoverable
        // previous known property. Retain it as disputed, not exact.
        // The latest result is still available in this session.
        PendingInventorySave::MarkConflict(form);
        if(first||PendingInventorySave::Has(form))spdlog::warn("STM container {:X}: pending inventory could not be stored in optional SKSE co-save",form);
    }
}

void ObjectService::RequestSharedSnapshot(const GameId& id) noexcept
{
    if (!id || m_snapshotRequests.contains(id) || !m_transport.IsOnline()) return;
    AssignObjectsRequest request{};
    ObjectData query{};
    query.Id=id;
    query.InventoryOnly=true; // read-only request for an already-known record
    request.Objects.push_back(query);
    if (m_transport.Send(request)) m_snapshotRequests.insert(id);
}

void ObjectService::OnSharedInventoryDelta(const NotifyInventoryChanges& message) noexcept
{
    const auto& id=message.ContainerId;
    if (!id || !message.ContainerGeneration || message.Item.IsQuestItem) return;
    const auto form=m_world.GetModSystem().GetGameId(id);
    if (!form) return;
    const auto reset=m_nativeResets.find(form);
    if (reset!=m_nativeResets.end()) return;
    const auto seen=m_observedGenerations.find(form);
    auto* ref=Cast<TESObjectREFR>(TESForm::GetById(form));
    if (NativeTrade::IsServiceContainer(ref)||NativeHomePurchase::IsConstructionHoldingContainer(ref))
    {
        m_pendingInventories.erase(id);
        PendingInventorySave::Erase(form);
        m_snapshotRequests.erase(id);
        m_observedGenerations.erase(form);
        return;
    }
    if(auto it=m_pendingInventories.find(id);it!=m_pendingInventories.end()&&
        it->second.InventoryGeneration==message.ContainerGeneration)
    {
        auto next=it->second;
        if(ApplySharedContainerDelta(next.CurrentInventory,message.Item)==message.Item.Count)
        {
            next.InventoryBasis=ObjectData::LiveInventory;
            KeepPendingInventory(form,next);
        }
        else PendingInventorySave::MarkConflict(form);
        RequestSharedSnapshot(id);
        return;
    }
    Inventory current{};
    if (seen==m_observedGenerations.end() || seen->second!=message.ContainerGeneration ||
        PendingInventorySave::Has(form)||m_pendingInventories.contains(id) || !SharedContainerId(ref) ||
        !ReadContainerInventory(ref,current,CurrentVendorContainer()==ref))
    {
        RequestSharedSnapshot(id);
        return;
    }
    auto desired=current;
    const auto delta=ApplySharedContainerDelta(desired,message.Item);
    const bool applied=delta==message.Item.Count&&ApplyNativeSharedInventory(m_world,ref,current,desired);
    RuntimeDiagnostics::RecordLazy("container_native_delta",[&]{return fmt::format(
        "base={} mod={} generation={} item={} item_mod={} expected={} delta={} applied={}",
        id.BaseId,id.ModId,message.ContainerGeneration,message.Item.BaseId.BaseId,
        message.Item.BaseId.ModId,message.Item.Count,delta,applied);});
    if(!applied)
    {
        // The entire delta is known for this established cycle, even if
        // its native application failed or was partial. Retain the last
        // expected stock through the existing pending/co-save route,
        // rather than relying solely on a later network round trip.
        if(delta==message.Item.Count&&delta)
        {
            ObjectData pending{};
            pending.Id=id;
            auto& mods=m_world.GetModSystem();
            auto* cell=ref->GetParentCellEx();
            if(cell&&mods.GetServerModId(cell->formID,pending.CellId)&&pending.CellId)
            {
                pending.HasInventory=true;
                pending.InventoryGeneration=message.ContainerGeneration;
                pending.InventoryBasis=ObjectData::LiveInventory;
                pending.VendorInventory=CurrentVendorContainer()==ref;
                pending.CurrentInventory=std::move(desired);
                KeepPendingInventory(form,pending);
            }
        }
        RequestSharedSnapshot(id);
    }
    if(CurrentVendorContainer()==ref)RefreshVendorItems(ref);
}

void ObjectService::OnAssignObjectsResponse(const AssignObjectsResponse& message) noexcept
{
    if (!m_transport.IsOnline() || m_world.IsLoadingSave()) return;
    for (const auto& data:message.Objects)
    {
        m_snapshotRequests.erase(data.Id);
        const auto form=m_world.GetModSystem().GetGameId(data.Id);
        if (!form) continue;
        auto* ref=Cast<TESObjectREFR>(TESForm::GetById(form));
        if (NativeTrade::IsServiceContainer(ref)||NativeHomePurchase::IsConstructionHoldingContainer(ref))
        {
            m_pendingInventories.erase(data.Id);
            PendingInventorySave::Erase(form);
            m_observedGenerations.erase(form);
            m_nativeResets.erase(form);
            continue;
        }
        // A pre-reset assignment/catch-up may arrive before the reset
        // is sent or while it is in flight. Never store or apply its
        // older inventory over the new native cycle. Handle the direct
        // reset reply before stale-generation filtering, so a rejection
        // cannot leave Sent permanently waiting for a second response.
        if (auto reset=m_nativeResets.find(form);reset!=m_nativeResets.end())
        {
            if(reset->second.Conflicted||
               !IsNativeResetReply(reset->second.Sent,data.NativeReset,data.InventoryOnly))continue;
            const bool accepted=NativeResetAccepted(reset->second.Generation,
                data.InventoryGeneration,data.IsSenderFirst,data.HasInventory);
            if (!accepted)
            {
                reset->second.Conflicted=true;
                m_observedGenerations.erase(form);
                m_pendingInventories.erase(data.Id);
                PendingInventorySave::Erase(form);
                spdlog::warn("STM container {:X}: native reset conflicts with current shared cycle",form);
                continue;
            }
            m_nativeResets.erase(reset);
        }
        else if(data.NativeReset)continue; // obsolete direct reply
        const auto seen=m_observedGenerations.find(form);
        const bool currentCycle=seen!=m_observedGenerations.end()&&seen->second==data.InventoryGeneration;
        if (data.HasInventory && seen!=m_observedGenerations.end() &&
            data.InventoryGeneration<seen->second) continue;
        if(const auto prior=m_pendingInventories.find(data.Id);data.HasInventory&&
            prior!=m_pendingInventories.end()&&data.InventoryGeneration<prior->second.InventoryGeneration)continue;
        if (data.InventoryOnly)
        {
            if (!data.HasInventory) continue; // read-only query found no known baseline
            if(PendingInventorySave::Conflicted(form))
            {
                KeepPendingInventory(form,data);
                RestorePendingInventory(ref,&data);
                continue;
            }
            if (seen!=m_observedGenerations.end() && !m_nativeResets.contains(form) &&
                !PendingInventorySave::Conflicted(form)&&
                (!PendingInventorySave::Restored(form)||(currentCycle&&data.InventoryBasis==ObjectData::LiveInventory))&&
                ApplySharedInventory(ref,data))
            {
                m_pendingInventories.erase(data.Id);
                PendingInventorySave::Erase(form);
            }
            else
            {
                KeepPendingInventory(form,data);
                // Only an actual ready local reference can ask for normal
                // assignment. No forced loading and no retry loop.
                if (seen==m_observedGenerations.end() && !m_nativeResets.contains(form) &&
                    SharedContainerId(ref)) m_nativeObservations.try_emplace(form,false);
            }
            continue;
        }
        if (ref) CreateObjectEntity(form,data.ServerId);
        if(data.HasInventory&&PendingInventorySave::Conflicted(form))
        {
            KeepPendingInventory(form,data);
            RestorePendingInventory(ref,&data);
            continue;
        }
        if (data.IsSenderFirst)
        {
            if (data.HasInventory&&!PendingInventorySave::Restored(form)&&!PendingInventorySave::Conflicted(form))
            {
                m_observedGenerations.insert_or_assign(form,data.InventoryGeneration);
                m_pendingInventories.erase(data.Id);
                PendingInventorySave::Erase(form);
            }
            else if(data.HasInventory)KeepPendingInventory(form,data);
            continue;
        }
        if (data.HasLockState) ApplyNativeLockState(ref,data.CurrentLockData);
        if (data.HasInventory)
        {
            if(!PendingInventorySave::Conflicted(form)&&
                (!PendingInventorySave::Restored(form)||(currentCycle&&data.InventoryBasis==ObjectData::LiveInventory))&&
                ApplySharedInventory(ref,data))
            {
                m_pendingInventories.erase(data.Id);
                PendingInventorySave::Erase(form);
            }
            else KeepPendingInventory(form,data);
        }
    }
}

entt::entity ObjectService::CreateObjectEntity(uint32_t formId,uint32_t serverId) noexcept
{
    auto view=m_world.view<FormIdComponent,ObjectComponent>();
    // A placed object receives a new ECS ID when its cell is reopened.
    for (auto entity:view)
        if (view.get<FormIdComponent>(entity).Id==formId)
        {
            view.get<ObjectComponent>(entity).Id=serverId;
            return entity;
        }
    const auto entity=m_world.create();
    m_world.emplace<FormIdComponent>(entity,formId);
    m_world.emplace<ObjectComponent>(entity,serverId);
    return entity;
}

void ObjectService::OnActivate(const ActivateEvent& acEvent) noexcept
{
    auto* object=acEvent.ResolveObject();
    auto* activator=acEvent.ResolveActivator();
    if (!object||!object->baseForm||!activator||NativeTrade::IsServiceContainer(object)) return;
    if (acEvent.ActivateFlag)
    {
        auto* item=acEvent.ItemId?Cast<TESBoundObject>(TESForm::GetById(acEvent.ItemId)):nullptr;
        if (acEvent.ItemId&&!item) return;
        object->Activate(activator,acEvent.Unk1,item,acEvent.Count,acEvent.DefaultProcessing);
        // A native activation may consume the object or replace the world.
        if (m_world.IsLoadingSave()||!m_transport.IsConnected()) return;
        object=acEvent.ResolveObject();
        activator=acEvent.ResolveActivator();
        if (!object||!object->baseForm||!activator) return;
    }

    if (!m_transport.IsConnected())
        return;

    // Local script has already received the actual activation above.
    // Do not invoke the amulet-taking/collision trigger or remove its
    // required amulet through ordinary activation on a replica.
    if (QuestService::IsLocalPassageActivation(object)) return;

    // An unavailable or transitioning door state does not establish a
    // safe native toggle on the other client. Keep ordinary activation local
    // in this case; no class-wide exclusion of doors or scripted objects.
    if (object->baseForm->formType==FormType::Door &&
        acEvent.PreActivationOpenState!=TESObjectREFR::kOpen &&
        acEvent.PreActivationOpenState!=TESObjectREFR::kClosed) return;

    if (Lock* pLock = object->GetLock())
    {
        if (pLock->flags & 0xFF)
            return;
    }

    ActivateRequest request;

    if (!m_world.GetModSystem().GetServerModId(object->formID, request.Id))
    {
        spdlog::error("Server form id not found for object form id {:X}", object->formID);
        return;
    }

    TESObjectCELL* pCell = object->GetParentCellEx();
    if (!pCell)
    {
        spdlog::error("Activated object has no parent cell: {:X}", object->formID);
        return;
    }

    if (!m_world.GetModSystem().GetServerModId(pCell->formID, request.CellId))
    {
        spdlog::error("Server cell id not found for cell form id {:X}", pCell->formID);
        return;
    }

    auto view = m_world.view<FormIdComponent>();
    const auto pEntity = std::find_if(std::begin(view), std::end(view), [id = activator->formID, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (pEntity == std::end(view))
    {
        // spdlog::error("Activator entity not found for form id {:X}", activator->formID);
        return;
    }

    std::optional<uint32_t> serverIdRes = Utils::GetServerId(*pEntity);
    if (!serverIdRes.has_value())
        return;

    request.ActivatorId = serverIdRes.value();
    request.PreActivationOpenState = acEvent.PreActivationOpenState;

    m_transport.Send(request);
}

void ObjectService::OnActivateNotify(const NotifyActivate& acMessage) noexcept
{
    if (acMessage.WorkbenchOp>NotifyActivate::PersonalOwner) return;
    if (acMessage.WorkbenchOp==NotifyActivate::PersonalOwner) {NativePersonalStorage::OnOwner(acMessage);return;}
    if (acMessage.WorkbenchOp) {OnWorkbenchReply(acMessage);return;}
    Actor* pActor = Utils::GetByServerId<Actor>(acMessage.ActivatorId);
    if (!pActor)
    {
        spdlog::error("{}: could not find actor server id {:X}", __FUNCTION__, acMessage.ActivatorId);
        return;
    }

    const uint32_t cObjectId = World::Get().GetModSystem().GetGameId(acMessage.Id);
    TESObjectREFR* pObject = Cast<TESObjectREFR>(TESForm::GetById(cObjectId));
    if (!pObject)
    {
        spdlog::error("Failed to retrieve object to activate.");
        return;
    }

    if (!pObject->baseForm||NativeTrade::IsServiceContainer(pObject)||
        QuestService::IsLocalPassageActivation(pObject)) return;
    const bool protectedOriginal=!pObject->IsTemporary()&&
        IsInventoryPickupFormType(static_cast<uint8_t>(pObject->baseForm->formType))&&
        pObject->GetExtraDataList()&&pObject->GetExtraDataList()->HasQuestObjectAlias();
    if (acMessage.QuestId)
    {
        if (!protectedOriginal||!m_world.GetPartyService().IsInParty()||m_world.IsLoadingSave()||
            !pActor->GetExtension()||!pActor->GetExtension()->IsRemotePlayer()||
            pObject->IsDisabled()||pObject->IsDeleted()||!pObject->GetNiNode()||
            !acMessage.PickupCount||acMessage.PickupCount>INT32_MAX) return;
        auto* player=PlayerCharacter::Get();
        auto* cell=pObject->GetParentCellEx();
        if (!player||!cell||!cell->IsAttached()||player->GetParentCellEx()!=cell||
            pActor->GetParentCellEx()!=cell) return;
        const auto evidence=DescribeQuestOriginal(pObject);
        auto& mods=m_world.GetModSystem();
        if (!evidence||evidence.Quest!=mods.GetGameId(acMessage.QuestId)||
            evidence.Item!=mods.GetGameId(acMessage.QuestItem)||evidence.Alias!=acMessage.QuestAlias||
            evidence.Stage!=acMessage.QuestStage||
            player->GetItemCountInInventory(pObject->baseForm)!=0) return;
        // Retain STR's native placed-object path, but the actor here is
        // the actual recipient's replica, never the local player. Do not
        // re-emit its inventory change. Do not force Disable/RemoveItem.
        ScopedInventoryOverride inventory;
        pObject->Activate(pActor,0,nullptr,static_cast<int32_t>(acMessage.PickupCount),0);
        return;
    }
    if (protectedOriginal) return; // no proof of a shared native pickup

    if (pObject->baseForm->formType == FormType::Door)
    {
        auto remotePreActivationState = static_cast<TESObjectREFR::OpenState>(acMessage.PreActivationOpenState);
        TESObjectREFR::OpenState localState = pObject->GetOpenState();

        if ((remotePreActivationState!=TESObjectREFR::kOpen &&
             remotePreActivationState!=TESObjectREFR::kClosed) ||
            remotePreActivationState != localState)
        {
            // The doors are unsynced at this point. If we'll Activate the one on our side
            // it'll just continue to be unsynced (open remotely, closed locally and vice versa)
            return;
        }
    }

    // unsure if these flags are the best, but these are passed with the papyrus Activate fn
    // might be an idea to have the client send the flags through NotifyActivate
    pObject->Activate(pActor, 0, nullptr, 1, 0);
}

void ObjectService::OnLockChange(const LockChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    LockChangeRequest request;

    if (!m_world.GetModSystem().GetServerModId(acEvent.FormId, request.Id))
    {
        spdlog::error("Server form id for lock object not found, form id: {:X}", acEvent.FormId);
        return;
    }

    const auto* const pObject = Cast<TESObjectREFR>(TESForm::GetById(acEvent.FormId));
    if (!pObject || pObject->IsDeleted()) return;

    TESObjectCELL* pCell = pObject->GetParentCellEx();
    if (!pCell)
    {
        spdlog::error("Activated object has no parent cell: {:X}", pObject->formID);
        return;
    }

    if (!m_world.GetModSystem().GetServerModId(pCell->formID, request.CellId))
    {
        spdlog::error("Server cell id for cell not found, cell form id: {:X}", pCell->formID);
        return;
    }

    request.IsLocked = acEvent.IsLocked;
    request.LockLevel = acEvent.LockLevel;

    m_transport.Send(request);
}

void ObjectService::OnLockChangeNotify(const NotifyLockChange& acMessage) noexcept
{
    const auto cObjectId = World::Get().GetModSystem().GetGameId(acMessage.Id);
    if (cObjectId == 0)
    {
        spdlog::error("Failed to retrieve object id to (un)lock.");
        return;
    }

    auto* pObject = Cast<TESObjectREFR>(TESForm::GetById(cObjectId));
    if (!pObject)
    {
        spdlog::error("Failed to retrieve object to (un)lock.");
        return;
    }

    LockData state{};
    state.IsLocked=acMessage.IsLocked;
    state.LockLevel=acMessage.LockLevel;
    ApplyNativeLockState(pObject,state);
    RuntimeDiagnostics::RecordLazy("lock_native_requested",[&]{return fmt::format(
        "base={} mod={} form={} locked={} level={}",acMessage.Id.BaseId,acMessage.Id.ModId,
        cObjectId,state.IsLocked,static_cast<unsigned>(state.LockLevel));});
}

void ObjectService::OnScriptAnimationEvent(const ScriptAnimationEvent& acEvent) noexcept
{
    ScriptAnimationRequest request{};
    request.FormID = acEvent.FormID;
    request.Animation = acEvent.Animation;
    request.EventName = acEvent.EventName;

    m_transport.Send(request);
}

void ObjectService::OnNotifyScriptAnimation(const NotifyScriptAnimation& acMessage) noexcept
{
    if (acMessage.FormID == 0)
        return;

    auto* pForm = TESForm::GetById(acMessage.FormID);
    auto* pObject = Cast<TESObjectREFR>(pForm);

    if (!pObject)
    {
        spdlog::error("Failed to fetch notify script animation object, form id: {:X}", acMessage.FormID);
        return;
    }

    BSFixedString eventName(acMessage.EventName.c_str());
    if (acMessage.Animation == String{})
    {
        pObject->PlayAnimation(&eventName);
    }
    else
    {
        BSFixedString animation(acMessage.Animation.c_str());
        pObject->PlayAnimationAndWait(&animation, &eventName);
    }
}

BSTEventResult ObjectService::OnEvent(const TESActivateEvent* event,const EventDispatcher<TESActivateEvent>*)
{
    auto& runner=m_world.GetRunner();
    const auto ticket=runner.WorldTicket();
    if (m_world.IsWorldResetPending() || !runner.AllowsWorldTicket(ticket))
        return BSTEventResult::kOk;
    const auto* ref=event?event->object:nullptr;
    if (ref && ref->baseForm && ref->baseForm->formType==FormType::Container && !ref->IsTemporary())
    {
        const auto form=ref->formID;
        if (form && (m_transport.IsOnline()||PendingInventorySave::Has(form)) &&
            !m_world.IsWorldResetPending())
            runner.TriggerAt(ticket,NativeContainerObservedEvent{form});
    }
    return BSTEventResult::kOk;
}
