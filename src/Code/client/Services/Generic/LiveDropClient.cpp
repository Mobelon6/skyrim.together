#include <TiltedOnlinePCH.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <Services/LiveDropClient.h>
#include <World.h>
#include <Services/RunnerService.h>
#include <Services/TransportService.h>
#include <Services/PapyrusService.h>
#include <Systems/OwnershipSystem.h>
#include <Messages/RequestInventoryChanges.h>
#include <Games/GrabbedReference.h>
#include <Games/TES.h>
#include <Structs/GridCellCoords.h>
#include <NetImmerse/NiNode.h>
#include <PlayerCharacter.h>
#include <chrono>
#include <cmath>
#include <optional>
#include <vector>
#include <Actor.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>
#include <ExtraData/ExtraDataList.h>
#include <ExtraData/ExtraCount.h>
#include <Games/Overrides.h>
#include <STMCoSaveFormat.h>
#include <SharedContainerDelta.h>
#include <Windows.h>
#include <random>
#include <climits>
#include <map>
#include <mutex>

namespace LiveDropClient
{
namespace
{
struct Stack
{
    LiveDropWire Wire{};
    uint32_t Handle{},Form{},Base{},Count{};
};
std::mutex guard;
std::map<uint64_t,Stack> stacks;
using STMCoSave::DropBinding;
template<class T> T API(const char* name) noexcept
{
    const auto dll=GetModuleHandleW(L"STMCoSave.dll");
    return dll?reinterpret_cast<T>(GetProcAddress(dll,name)):nullptr;
}
bool ReadBinding(uint32_t form,DropBinding& d) noexcept
{
    const auto read=API<bool(*)(uint32_t,DropBinding*)>("STMCoSaveDropRead");
    return read&&read(form,&d)&&STMCoSave::ValidDrop(d);
}
void EraseBinding(uint32_t form,uint64_t token) noexcept
{
    if(auto erase=API<void(*)(uint32_t,uint64_t)>("STMCoSaveDropErase"))erase(form,token);
}
bool Persist(const Stack& s,TESObjectREFR* ref) noexcept
{
    auto* cell=ref?ref->GetParentCellEx():nullptr;
    if(!cell||!s.Count)return false;
    const DropBinding d{s.Wire.Token,s.Form,s.Base,cell->formID,s.Count};
    const auto put=API<bool(*)(const DropBinding*)>("STMCoSaveDropPut");
    return put&&put(&d);
}
void UpdateBindingCount(uint32_t form,uint64_t token,uint32_t count) noexcept
{
    DropBinding d{};
    if(!ReadBinding(form,d)||d.Token!=token)return;
    if(!count){EraseBinding(form,token);return;}
    d.Count=count;d.Target=STMCoSave::NoDropTarget;
    if(auto put=API<bool(*)(const DropBinding*)>("STMCoSaveDropPut"))put(&d);
}
void SaveTarget(uint64_t token,uint32_t previous,uint32_t remaining) noexcept
{
    DropBinding d{};
    const auto find=API<bool(*)(uint64_t,DropBinding*)>("STMCoSaveDropFind");
    if(!find||!find(token,&d)||!STMCoSave::ValidDrop(d)||
        (d.Target==STMCoSave::NoDropTarget?d.Count:d.Target)!=previous||remaining>=previous)return;
    d.Target=remaining;
    if(auto put=API<bool(*)(const DropBinding*)>("STMCoSaveDropPut"))put(&d);
}
uint64_t NewToken()
{
    std::random_device random;
    return (uint64_t(random())<<32)|uint64_t(random());
}
uint32_t restoredCell{};
bool wasOnline{};
// Exact unresolved co-save bindings from the current cell only. No global
// reference scan; revisit a bounded batch on the existing pending cadence.
std::vector<std::pair<uint32_t,uint64_t>> restoreCandidates;
size_t restoreCursor{};
std::map<uint64_t,bool> restoredReports; // one report per ready connection, no saved history
// Latest desired state only, and only for already identified native stacks.
std::map<uint64_t,uint32_t> pendingCounts;
std::map<uint64_t,LiveDropWire> pendingPoses;
using Clock=std::chrono::steady_clock;
uint64_t moving{};
Clock::time_point nextMotion{},settleUntil{},nextPending{};

bool MatchesIdentity(TESObjectREFR* ref,const Stack& s) noexcept
{
    return ref&&ref->IsTemporary()&&ref->formID==s.Form&&
        ref->baseForm&&ref->baseForm->formID==s.Base;
}
TESObjectREFR* Resolve(const Stack& s) noexcept
{
    auto* ref=s.Handle?TESObjectREFR::GetByHandle(s.Handle):nullptr;
    return MatchesIdentity(ref,s)&&!ref->IsDeleted()?ref:nullptr;
}
TESObjectREFR* ResolveRetirement(const Stack& s) noexcept
{
    auto* ref=s.Handle?TESObjectREFR::GetByHandle(s.Handle):nullptr;
    if(MatchesIdentity(ref,s))return ref;
    // Never use a FormID-only match to mutate a live reference. A deleted
    // exact form is useful only as confirmation of an already observed result.
    ref=Cast<TESObjectREFR>(TESForm::GetById(s.Form));
    return MatchesIdentity(ref,s)&&ref->IsDeleted()?ref:nullptr;
}
uint32_t Count(TESObjectREFR* ref) noexcept
{
    auto* extra=ref?ref->GetExtraDataList():nullptr;
    if (!extra) return 1;
    extra->lock.LockForRead();
    uint32_t n=1;
    {
        ScopedExtraDataOverride scope;
        auto* raw=extra->GetByType(ExtraDataType::Count);
        if (raw)
        {
            const auto v=static_cast<ExtraCount*>(raw)->count;
            n=v>0?static_cast<uint32_t>(v):0;
        }
    }
    extra->lock.UnlockRead();
    return n;
}
bool Protected(TESObjectREFR* ref) noexcept
{
    auto* extra=ref?ref->GetExtraDataList():nullptr;
    return extra&&extra->HasQuestObjectAlias();
}
bool SamePhysicalItem(TESObjectREFR* ref,const Inventory::Entry& item) noexcept
{
    if(!ref||!ref->baseForm||item.IsQuestItem||!ComparableSharedItem(item,true))return false;
    // The physical reference, not the requested backpack row, is the
    // postcondition. Seed its actual base identity before reading extras
    // (dynamic enchantment reconstruction needs the native base type).
    auto& mods=World::Get().GetModSystem();
    Inventory::Entry actual{};
    if(!mods.GetServerModId(ref->baseForm->formID,actual.BaseId)||!actual.BaseId||
       mods.GetGameId(actual.BaseId)!=ref->baseForm->formID)return false;
    if(auto* extra=ref->GetExtraDataList())TESObjectREFR::GetItemFromExtraData(actual,extra);
    if(actual.IsQuestItem||!ComparableSharedItem(actual,true))return false;
    // Worn is equipment state on the actor, not a physical drop property.
    actual.ExtraWorn=item.ExtraWorn;
    actual.ExtraWornLeft=item.ExtraWornLeft;
    return actual.CanBeMerged(item);
}
bool MatchesBinding(TESObjectREFR* ref,const DropBinding& d) noexcept
{
    auto* cell=ref?ref->GetParentCellEx():nullptr;
    return ref&&ref->IsTemporary()&&!ref->IsDeleted()&&(!ref->IsDisabled()||d.Target==0)&&
        !ref->IsStillLoading()&&ref->formID==d.Form&&ref->baseForm&&ref->baseForm->formID==d.Base&&
        cell&&cell->IsAttached()&&cell->formID==d.Cell&&!Protected(ref)&&Count(ref)==d.Count;
}
enum class SavedBindingState { Matched, Unavailable, Conflict };
SavedBindingState ReconcileSavedBinding(TESObjectREFR* ref,DropBinding& d) noexcept
{
    if(MatchesBinding(ref,d))return SavedBindingState::Matched;
    // The pending positive remainder may already be present in the ESS
    // while the optional co-save still records the pre-pickup count.
    // Accept only that exact target on the same native identity. Do not
    // perform another debit or treat arbitrary differing counts as known.
    if(!d.Target||d.Target==STMCoSave::NoDropTarget)return SavedBindingState::Conflict;
    auto applied=d;
    applied.Count=d.Target;
    applied.Target=STMCoSave::NoDropTarget;
    if(!MatchesBinding(ref,applied))return SavedBindingState::Conflict;
    const auto put=API<bool(*)(const DropBinding*)>("STMCoSaveDropPut");
    if(!put||!put(&applied))return SavedBindingState::Unavailable;
    d=applied;
    return SavedBindingState::Matched;
}
bool BindSaved(World& world,TESObjectREFR* ref,const DropBinding& d) noexcept
{
    if(!MatchesBinding(ref,d))return false;
    if(!world.GetTransport().IsOnline())return false;
    auto& mods=world.GetModSystem();
    auto* space=ref->GetWorldSpace();
    LiveDropWire wire{};wire.Token=d.Token;wire.Remaining=d.Count;
    if(!mods.GetServerModId(d.Cell,wire.Cell)||(space&&!mods.GetServerModId(space->formID,wire.World)))return false;
    wire.Position=static_cast<const glm::vec3&>(ref->position);
    wire.X=ref->rotation.x;wire.Y=ref->rotation.y;wire.Z=ref->rotation.z;
    const auto handle=ref->GetHandle().handle.iBits;
    if(!handle||!wire.ValidPlacement())return false;
    std::scoped_lock lock(guard);
    if(auto it=stacks.find(d.Token);it!=stacks.end())
    {
        if(it->second.Form!=d.Form||it->second.Base!=d.Base||it->second.Count!=d.Count)return false;
        it->second.Handle=handle;return true;
    }
    if(stacks.size()>=65536)return false;
    stacks.emplace(d.Token,Stack{wire,handle,d.Form,d.Base,d.Count});
    restoredReports.emplace(d.Token,false);
    if(d.Target!=STMCoSave::NoDropTarget)pendingCounts.insert_or_assign(d.Token,d.Target);
    return true;
}
}
LiveDropWire ObserveLocal(uint32_t handle,uint32_t base,uint32_t requested,Inventory::Entry& item) noexcept
{
    try
    {
        if (!World::Exists()||!World::Get().GetTransport().IsOnline()||
            World::Get().IsLoadingSave()||!requested||item.IsQuestItem) return {};
        auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
        if (!ref||!ref->IsTemporary()||ref->IsDeleted()||!ref->baseForm||
            ref->baseForm->formID!=base||Protected(ref)||!SamePhysicalItem(ref,item)) return {};
        const auto count=Count(ref);
        if (!count||count>requested||count>INT16_MAX) return {};
        auto& world=World::Get();
        auto& mods=world.GetModSystem();
        auto* cell=ref->GetParentCellEx();
        auto* space=ref->GetWorldSpace();
        LiveDropWire wire{};
        if (!cell||!mods.GetServerModId(cell->formID,wire.Cell)||
            (space&&!mods.GetServerModId(space->formID,wire.World))) return {};
        wire.Position=static_cast<const glm::vec3&>(ref->position);
        wire.X=ref->rotation.x;wire.Y=ref->rotation.y;wire.Z=ref->rotation.z;
        wire.Token=NewToken();
        wire.Remaining=count;
        if(!world.GetTransport().GetLocalPlayerId()||!wire.ValidPlacement())return {};
        {
            std::scoped_lock lock(guard);
            for (const auto& [id,s]:stacks)
                if (s.Count&&s.Handle==handle&&s.Form==ref->formID&&s.Base==base) return {};
            if (stacks.size()>=65536||!stacks.emplace(wire.Token,Stack{wire,handle,ref->formID,base,count}).second) return {};
            if(!Persist(stacks.at(wire.Token),ref))spdlog::debug("STM drop {}: co-save binding unavailable",wire.Token);
        }
        // Keep the native inventory instance data used to create the drop.
        // Count is set by the caller from the observed physical reference.
        RuntimeDiagnostics::RecordLazy("drop_native_origin",[&]{return fmt::format(
            "token={} player={} form={} base={} cell={} world={} requested={} observed={}",wire.Token,
            world.GetTransport().GetLocalPlayerId(),ref->formID,base,wire.Cell.BaseId,wire.World.BaseId,requested,count);});
        return wire;
    }
    catch (...) { return {}; }
}
LiveDropWire DescribePickup(TESObjectREFR* ref) noexcept
{
    if (!ref||!ref->IsTemporary()||!ref->baseForm) return {};
    const auto handle=ref->GetHandle().handle.iBits;
    if (!handle) return {};
    {
        std::scoped_lock lock(guard);
        for (const auto& [id,s]:stacks)
            if (s.Count&&s.Handle==handle&&s.Form==ref->formID&&s.Base==ref->baseForm->formID)
                return !ref->IsDeleted()&&!ref->IsDisabled()&&!Protected(ref)&&Count(ref)==s.Count?s.Wire:LiveDropWire{};
    }
    DropBinding d{};
    if(!World::Exists()||World::Get().IsLoadingSave()||!ReadBinding(ref->formID,d)||
        ReconcileSavedBinding(ref,d)!=SavedBindingState::Matched)return {};
    auto& world=World::Get();
    if(!world.GetTransport().IsOnline())
    {
        LiveDropWire wire{};wire.Token=d.Token;wire.Remaining=d.Count;return wire;
    }
    if(!BindSaved(world,ref,d))return {};
    std::scoped_lock lock(guard);
    const auto it=stacks.find(d.Token);
    return it==stacks.end()?LiveDropWire{}:it->second.Wire;
}
void ObservedPickup(uint64_t token,uint32_t count) noexcept
{
    if (!token||!count) return;
    std::scoped_lock lock(guard);
    if (auto it=stacks.find(token);it!=stacks.end())
    {
        auto& s=it->second;
        s.Count=count>=s.Count?0:s.Count-count;
        s.Wire.Remaining=s.Count;
        UpdateBindingCount(s.Form,token,s.Count);
        if (!s.Count) {pendingCounts.erase(token);pendingPoses.erase(token);restoredReports.erase(token);}
    }
}
void ObserveSoloPickup(uint32_t form,uint64_t token,uint32_t count) noexcept
{
    DropBinding d{};
    if(!token||!count||!ReadBinding(form,d)||d.Token!=token)return;
    UpdateBindingCount(form,token,count>=d.Count?0:d.Count-count);
}
bool Seen(uint64_t token) noexcept
{
    std::scoped_lock lock(guard);
    if(!token)return false;
    if(stacks.contains(token))return true;
    const auto seen=API<bool(*)(uint64_t)>("STMCoSaveDropSeen");
    return seen&&seen(token);
}
bool BindRemote(const LiveDropWire& wire,uint32_t handle,uint32_t base,uint32_t count,const Inventory::Entry& item) noexcept
{
    try
    {
        auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
        if (!wire.ValidPlacement()||!count||!ref||!ref->IsTemporary()||ref->IsDeleted()||
            !ref->baseForm||ref->baseForm->formID!=base||Count(ref)!=count||Protected(ref)||!SamePhysicalItem(ref,item)) return false;
        // Real native dropped references remain eligible for ordinary saves.
        std::scoped_lock lock(guard);
        if(stacks.size()>=65536||!stacks.emplace(wire.Token,Stack{wire,handle,ref->formID,base,count}).second)return false;
        if(!Persist(stacks.at(wire.Token),ref))spdlog::debug("STM drop {}: co-save binding unavailable",wire.Token);
        RuntimeDiagnostics::RecordLazy("drop_native_replica",[&]{return fmt::format(
            "token={} form={} base={} expected={} observed={}",wire.Token,ref->formID,base,wire.Remaining,count);});
        return true;
    }
    catch (...) {return false;}
}
namespace
{
enum class Applied { Done, Unavailable, Conflict };

bool RetireNative(const Stack& s,TESObjectREFR* ref) noexcept
{
    if(ref->IsDeleted())return true;
    const auto binding=World::Get().ctx().at<PapyrusService>().Get("ObjectReference","Delete");
    const auto* vm=GameVM::Get();
    if(!binding||!vm||!vm->virtualMachine)return false;
    if(!ref->IsDisabled())
    {
        // Pickup has no fade to await. Use STR's existing native disable
        // virtual instead of a latent Papyrus callback with stack ID zero.
        ref->DisableImpl();
        ref=ResolveRetirement(s);
        if(!ref)return false;
        if(ref->IsDeleted())return true;
        if(!ref->IsDisabled())return false;
    }
    PapyrusFunction<void,TESObjectREFR> deleteRef(binding);
    deleteRef(ref);
    ref=ResolveRetirement(s);
    return ref&&ref->IsDeleted();
}

Applied Retire(uint64_t token,uint32_t remaining) noexcept
{
    Stack s;
    {
        std::scoped_lock lock(guard);
        auto it=stacks.find(token);
        if (it==stacks.end()||remaining>=it->second.Count) return Applied::Done;
        s=it->second;
    }
    auto* ref=remaining?Resolve(s):ResolveRetirement(s);
    if(!ref)return Applied::Unavailable;
    if(!ref->IsDeleted())
    {
        // A reference can be temporarily unavailable while its cell is detached.
        // Keep the latest known count, never substitute another form/handle.
        auto* cell=ref->GetParentCellEx();
        if (!cell||!cell->IsAttached()||ref->IsStillLoading()) return Applied::Unavailable;
        if (Protected(ref)) return Applied::Conflict;
        const auto actual=Count(ref);
        if (actual!=s.Count&&actual!=remaining) return Applied::Conflict;
        ScopedInventoryOverride scope;
        if (!remaining)
        {
            // Missing bindings, an unconfirmed native result or a detached
            // reference must not erase the saved identity/target as success.
            if(!RetireNative(s,ref))return Applied::Unavailable;
        }
        else if (actual!=remaining)
        {
            auto* extra=ref->GetExtraDataList();
            if (!extra||remaining>INT16_MAX) return Applied::Conflict;
            {
                BSWriteLockGuard lock(extra->lock);
                ScopedExtraDataOverride suppress;
                auto* raw=extra->GetByType(ExtraDataType::Count);
                if (!raw||static_cast<ExtraCount*>(raw)->count!=static_cast<int16_t>(s.Count))
                    return Applied::Conflict;
                static_cast<ExtraCount*>(raw)->count=static_cast<int16_t>(remaining);
            }
            // REFR item extra data change flag (CommonLibSSE-NG
            // TESObjectREFR::ChangeFlags::kItemExtraData). Mark after
            // releasing the extra-data lock so Skyrim can serialize it.
            constexpr uint32_t itemExtraDataChanged = 1u << 10;
            if (!ref->MarkChanged(itemExtraDataChanged))
                spdlog::debug("STM drop {}: native MarkChanged returned false", token);
            // Do not advance the co-save count from the requested write
            // alone. Re-resolve the exact native reference and read back.
            ref=Resolve(s);
            if(!ref||Count(ref)!=remaining)return Applied::Unavailable;
        }
    }
    std::scoped_lock lock(guard);
    if (auto it=stacks.find(token);it!=stacks.end()&&it->second.Handle==s.Handle&&
        it->second.Form==s.Form&&it->second.Count==s.Count)
    {
        it->second.Count=remaining;it->second.Wire.Remaining=remaining;UpdateBindingCount(s.Form,token,remaining);
        if(!remaining)restoredReports.erase(token);
    }
    return Applied::Done;
}

std::optional<Stack> FindStack(uint64_t token) noexcept
{
    std::scoped_lock lock(guard);
    const auto it=stacks.find(token);
    if (it==stacks.end()||!it->second.Count) return {};
    return it->second;
}

bool CapturePose(World& world,TESObjectREFR* ref,LiveDropWire& wire) noexcept
{
    auto* parent=ref?ref->GetParentCellEx():nullptr;
    const auto* node=parent&&parent->IsAttached()&&!ref->IsDisabled()?ref->GetNiNode():nullptr;
    if (!node) return false;
    auto& mods=world.GetModSystem();
    auto* space=ref->GetWorldSpace();
    GameId cell{},worldId{};
    if (!mods.GetServerModId(parent->formID,cell)||
        (space&&!mods.GetServerModId(space->formID,worldId))) return false;
    // Do not MoveTo across cells using an unverified transition.
    if (cell!=wire.Cell||worldId!=wire.World) return false;
    const auto& p=node->worldPosition;
    const auto& r=node->worldRotation;
    const float rz=r[0][2];
    if (!std::isfinite(rz)||std::abs(rz)>1.01f) return false;
    wire.Position=static_cast<const glm::vec3&>(p);
    wire.X=std::atan2(r[1][2],r[2][2]);
    wire.Y=-std::asin(std::clamp(rz,-1.f,1.f));
    wire.Z=std::atan2(r[0][1],r[0][0]);
    if (std::abs(rz)>=.999999f)
    {wire.X=std::copysign(1.f,rz)*std::atan2(r[1][0],r[1][1]);wire.Z=0.f;}
    return wire.ValidPlacement();
}

struct PlacedGrab
{
    uint32_t handle{},form{};
    Clock::time_point next{},until{};
} placedGrab;

bool Loose(TESObjectREFR* ref) noexcept
{
    if(!ref || ref->IsTemporary() || ref->IsDeleted() || ref->IsDisabled() ||
       !ref->baseForm || ref->IsStillLoading() || !ref->GetNiNode() || Protected(ref))return false;
    switch(static_cast<unsigned>(ref->baseForm->formType))
    {
    case 23: case 26: case 27: case 30: case 32: // scroll, armor, book, ingredient, misc
    case 41: case 42: case 45: case 46: case 52: // weapon, ammo, key, alchemy, soul gem
        return true;
    default:return false;
    }
}

void TrackPlaced(World& world,PlayerCharacter& player,TESObjectREFR* held,uint32_t handle,Clock::time_point now) noexcept
{
    if(held && handle!=placedGrab.handle && Loose(held))
    {
        if(placedGrab.handle)
        {
            // Complete the previous reference before switching targets.
            placedGrab.next={};placedGrab.until=now;
            TrackPlaced(world,player,nullptr,0,now);
            if(TESObjectREFR::GetByHandle(handle)!=held)return;
        }
        placedGrab={handle,held->formID,{},{}};
    }
    auto& track=placedGrab;
    if(!track.handle || now<track.next)return;
    const bool active=handle==track.handle && held;
    if(active)track.until={};
    else if(track.until==Clock::time_point{})track.until=now+std::chrono::milliseconds(1200);
    const bool final=!active && (now>=track.until || held);
    auto* ref=TESObjectREFR::GetByHandle(track.handle);
    if(!Loose(ref)||ref->formID!=track.form){track={};return;}
    track.next=now+std::chrono::milliseconds(50);
    if(final)track={};
    auto* cell=ref->GetParentCellEx();
    auto* space=ref->GetWorldSpace();
    GameId id{};
    auto& mods=world.GetModSystem();
    RequestInventoryChanges request{};
    auto& wire=request.Ground;
    if(!cell || !mods.GetServerModId(ref->formID,id) || !id || id.ModId==0xffffffffu ||
       !mods.GetServerModId(ref->baseForm->formID,request.Item.BaseId) ||
       !mods.GetServerModId(cell->formID,wire.Cell) ||
       (space&&!mods.GetServerModId(space->formID,wire.World)))return;
    wire.Token=id.LogFormat();
    wire.Remaining=Count(ref);
    wire.Motion=active?LiveDropWire::PlacedHeld:final?LiveDropWire::PlacedReleased:LiveDropWire::PlacedSettling;
    if(!wire.Remaining || !CapturePose(world,ref,wire))return;
    for(auto entity:world.view<FormIdComponent,LocalComponent>())
    {
        if(world.get<FormIdComponent>(entity).Id!=player.formID)continue;
        const auto owner=OwnershipSystem::GetOutgoingOwnership(world,entity,false);
        if(!owner)return;
        request.ServerId=owner->ServerId;request.OwnershipEpoch=owner->OwnershipEpoch;
        const bool sent=world.GetTransport().Send(request);
        if(final)RuntimeDiagnostics::RecordLazy("placed_release",[&]{return fmt::format("token={} sent={} xyz={},{},{}",wire.Token,sent,wire.Position.x,wire.Position.y,wire.Position.z);});
        return;
    }
}

bool SendPose(World& world,PlayerCharacter& player,uint64_t token,uint8_t phase) noexcept
{
    auto s=FindStack(token);
    if (!s) return false;
    auto wire=s->Wire;
    wire.Remaining=s->Count;
    wire.Motion=phase;
    auto* ref=Resolve(*s);
    if (!ref||Protected(ref)||!CapturePose(world,ref,wire)) return false;
    RequestInventoryChanges request{};
    request.Ground=wire;
    if (!world.GetModSystem().GetServerModId(s->Base,request.Item.BaseId)) return false;
    for (auto entity:world.view<FormIdComponent,LocalComponent>())
    {
        if (world.get<FormIdComponent>(entity).Id!=player.formID) continue;
        const auto ownership=OwnershipSystem::GetOutgoingOwnership(world,entity,false);
        if (!ownership) return false;
        request.ServerId=ownership->ServerId;request.OwnershipEpoch=ownership->OwnershipEpoch;
        return world.GetTransport().Send(request);
    }
    return false;
}

// SetPosition enqueues a latent MoveTo. Do not mix it with another
// teleport on every packet. Warp the existing loaded 3D while moving,
// then let Skyrim commit the final pose once on release.
static_assert(offsetof(TESObjectREFR,position)==0x54);
static_assert(offsetof(TESObjectREFR,rotation)==0x48);
bool CorrectLoosePose(TESObjectREFR* ref,const LiveDropWire& wire) noexcept
{
    const auto* node=ref->GetNiNode();
    if(!node)return false;
    const auto& p=node->worldPosition;
    const float x=p.x-wire.Position.x,y=p.y-wire.Position.y,z=p.z-wire.Position.z;
    const float distance2=x*x+y*y+z*z;
    if(!(distance2<16384.f*16384.f))return false;
    auto* cell=ref->GetParentCellEx();
    if(!cell||!cell->IsAttached())return false;
    if(auto* space=ref->GetWorldSpace())
    {
        const auto coords=GridCellCoords::CalculateGridCellCoords(wire.Position.x,wire.Position.y);
        auto* mods=ModManager::Get();
        if(!mods||mods->GetCellFromCoordinates(coords.X,coords.Y,space,false)!=cell)return false;
    }
    const NiPoint3 target(glm::vec3(wire.Position.x,wire.Position.y,wire.Position.z));
    if(wire.Motion==LiveDropWire::PlacedReleased||wire.Motion==LiveDropWire::Released)
        ref->MoveTo(cell,target);
    else
    {
        ref->position=target;
        ref->rotation=NiPoint3(glm::vec3(wire.X,wire.Y,wire.Z));
        ref->Update3DPosition(true);
    }
    return true;
}

Applied PositionStack(World& world,const LiveDropWire& wire) noexcept
{
    auto s=FindStack(wire.Token);
    if (!s) return Applied::Conflict;
    const auto ticket=world.GetRunner().WorldTicket();
    auto* ref=Resolve(*s);
    const auto validate=[&]() -> Applied
    {
        if(!world.GetRunner().AllowsWorldTicket(ticket)||world.IsLoadingSave()||
           !world.GetTransport().IsOnline())return Applied::Conflict;
        const auto current=FindStack(wire.Token);
        if(!current||current->Handle!=s->Handle||current->Form!=s->Form||
           current->Base!=s->Base||current->Count!=s->Count||Resolve(*current)!=ref)
            return Applied::Conflict;
        auto* cell=ref?ref->GetParentCellEx():nullptr;
        auto* player=PlayerCharacter::Get();
        if (!ref||!cell||!cell->IsAttached()||!player||!ref->GetNiNode()||ref->IsStillLoading())
            return Applied::Unavailable;
        if (ref->IsDisabled()||Protected(ref)||Count(ref)!=s->Count||wire.Remaining!=s->Count)
            return Applied::Conflict;
        if (GrabbedHandle(*player)==s->Handle) return Applied::Conflict;
        auto& mods=world.GetModSystem();
        if (mods.GetGameId(wire.Cell)!=cell->formID||wire.Cell!=s->Wire.Cell||
            wire.World!=s->Wire.World) return Applied::Conflict;
        if (ref->GetWorldSpace()!=player->GetWorldSpace()||
            (!wire.World&&cell!=player->GetParentCellEx())) return Applied::Unavailable;
        return Applied::Done;
    };
    if(const auto result=validate();result!=Applied::Done)return result;
    if(!CorrectLoosePose(ref,wire))return Applied::Unavailable;
    if(const auto result=validate();result!=Applied::Done)return result;
    if(wire.Motion==LiveDropWire::Released)
    {
        ref->SetRotation(wire.X,wire.Y,wire.Z);
        if(const auto result=validate();result!=Applied::Done)return result;
    }
    // Keep the most recent pose, without changing the stack's identity.
    {
        std::scoped_lock lock(guard);
        if (auto it=stacks.find(wire.Token);it!=stacks.end()&&it->second.Handle==s->Handle&&it->second.Count==s->Count)
        {
            it->second.Wire=wire;
            it->second.Wire.Motion=LiveDropWire::None;
        }
    }
    return Applied::Done;
}
}

void ApplyRemaining(uint64_t token,uint32_t remaining,uint32_t previous) noexcept
{
    {
        std::scoped_lock lock(guard);
        auto it=stacks.find(token);
        if (it==stacks.end()||remaining>=it->second.Count)
        {
            if(it==stacks.end()&&previous)SaveTarget(token,previous,remaining);
            if (auto pending=pendingCounts.find(token);pending!=pendingCounts.end()&&
                (it==stacks.end()||pending->second>=it->second.Count)) pendingCounts.erase(pending);
            return;
        }
        // A live pickup is only authority over the matching previous count.
        // An older/different ESS may have a conflicting native remainder.
        if(previous&&previous!=it->second.Count)
        {
            const auto prior=pendingCounts.find(token);
            if(prior==pendingCounts.end()||prior->second!=previous)return;
        }
        if(previous)SaveTarget(token,previous,remaining);
        auto [p,inserted]=pendingCounts.emplace(token,remaining);
        if (!inserted) p->second=std::min(p->second,remaining);
        remaining=p->second;
        if (!remaining) pendingPoses.erase(token);
    }
    const auto result=Retire(token,remaining);
    RuntimeDiagnostics::RecordLazy("drop_native_retire",[&]{return fmt::format(
        "token={} previous={} remaining={} result={}",token,previous,remaining,
        result==Applied::Done?"done":result==Applied::Conflict?"conflict":"unavailable");});
    if (result!=Applied::Unavailable)
    {
        std::scoped_lock lock(guard);
        const auto p=pendingCounts.find(token);
        if (p!=pendingCounts.end()&&p->second==remaining) pendingCounts.erase(p);
        if (result==Applied::Conflict)
        {
            // The earlier proof no longer describes the local item. Retain
            // the native reference and do not replay this debit on next load.
            if(const auto it=stacks.find(token);it!=stacks.end())
                UpdateBindingCount(it->second.Form,token,it->second.Count);
            spdlog::warn("STM drop {}: local count or quest state differs, retaining native item",token);
        }
    }
}

static void ApplyPlaced(World& world,const LiveDropWire& wire,const GameId& base) noexcept
{
    if(!wire.IsPlaced()||!wire.ValidPlacement()||!base||!wire.Remaining||wire.PreviousRemaining||
       wire.PlacedId().ModId==0xffffffffu)return;
    const auto ticket=world.GetRunner().WorldTicket();
    auto& mods=world.GetModSystem();
    const auto id=mods.GetGameId(wire.PlacedId());
    auto* ref=id?Cast<TESObjectREFR>(TESForm::GetById(id)):nullptr;
    const auto ready=[&](){
        if(!world.GetRunner().AllowsWorldTicket(ticket)||world.IsLoadingSave()||!world.GetTransport().IsOnline()||
           !ref||Cast<TESObjectREFR>(TESForm::GetById(id))!=ref||!Loose(ref)||
           ref->baseForm->formID!=mods.GetGameId(base)||Count(ref)!=wire.Remaining)return false;
        auto* player=PlayerCharacter::Get();
        auto* cell=ref->GetParentCellEx();
        return player&&cell&&cell->IsAttached()&&cell->formID==mods.GetGameId(wire.Cell)&&
            ref->GetWorldSpace()==player->GetWorldSpace()&&
            (wire.World?(cell->worldspace&&cell->worldspace->formID==mods.GetGameId(wire.World)):
                !cell->worldspace&&cell==player->GetParentCellEx())&&
            GrabbedHandle(*player)!=ref->GetHandle().handle.iBits;
    };
    if(!ready())return;
    const bool corrected=CorrectLoosePose(ref,wire);
    if(!corrected||!ready()||wire.Motion!=LiveDropWire::PlacedReleased)return;
    ref->SetRotation(wire.X,wire.Y,wire.Z);
    if(wire.Motion==LiveDropWire::PlacedReleased && ready())
    {
        const auto p=ref->GetNiNode()->worldPosition;
        RuntimeDiagnostics::RecordLazy("placed_receive",[&]{return fmt::format(
            "token={} form={} xyz={},{},{} model={},{},{} corrected={}",wire.Token,id,
            wire.Position.x,wire.Position.y,wire.Position.z,p.x,p.y,p.z,corrected);});
    }
}

namespace
{
// One remote hand in a duo. Only value snapshots survive a frame.
// Interpolate for one sender interval and never extrapolate past it.
struct HandMotion
{
    LiveDropWire From{},To{};
    GameId Base{};
    Clock::time_point Start{};
    uint64_t Ticket{};
    bool Pending{};
    unsigned Packets{},Frames{};

    LiveDropWire Sample(Clock::time_point now) const noexcept
    {
        auto result=To;
        const float t=std::clamp(std::chrono::duration<float>(now-Start).count()*20.f,0.f,1.f);
        if(t>=1.f)return result;
        result.Position.x=std::lerp(From.Position.x,To.Position.x,t);
        result.Position.y=std::lerp(From.Position.y,To.Position.y,t);
        result.Position.z=std::lerp(From.Position.z,To.Position.z,t);
        const auto angle=[t](float a,float b){return a+t*std::remainder(b-a,6.283185307f);};
        result.X=angle(From.X,To.X);result.Y=angle(From.Y,To.Y);result.Z=angle(From.Z,To.Z);
        return result;
    }
    void Push(const LiveDropWire& wire,GameId base,uint64_t ticket,Clock::time_point now) noexcept
    {
        const bool same=To.Token==wire.Token&&To.IsPlaced()==wire.IsPlaced()&&Ticket==ticket&&
            Base==base&&To.Cell==wire.Cell&&To.World==wire.World&&To.Remaining==wire.Remaining&&
            now-Start<std::chrono::milliseconds(250);
        if(!same){Packets=0;Frames=0;}
        ++Packets;
        From=same?Sample(now):wire;
        To=wire;Start=now;Ticket=ticket;Base=base;Pending=true;
    }
    void Release(const LiveDropWire& wire) noexcept
    {
        if(To.Token==wire.Token&&To.IsPlaced()==wire.IsPlaced())*this={};
    }
};
HandMotion hand;
void EndHand(const LiveDropWire& wire) noexcept
{
    if(hand.To.Token==wire.Token&&hand.To.IsPlaced()==wire.IsPlaced())
        RuntimeDiagnostics::RecordLazy("hand_motion",[&]{return fmt::format(
            "token={} placed={} packets={} samples={}",wire.Token,wire.IsPlaced(),hand.Packets,hand.Frames);});
    hand.Release(wire);
}
void AdvanceHand(World& world,Clock::time_point now) noexcept
{
    if(!hand.Pending)return;
    if(!world.GetRunner().AllowsWorldTicket(hand.Ticket)){hand={};return;}
    ++hand.Frames;
    auto wire=hand.Sample(now);
    const auto base=hand.Base;
    if(now-hand.Start>=std::chrono::milliseconds(50))hand.Pending=false;
    if(!wire.ValidPlacement())return;
    if(wire.IsPlaced())ApplyPlaced(world,wire,base);
    else PositionStack(world,wire);
}
}
void ReceivePlaced(World& world,const LiveDropWire& wire,const GameId& base) noexcept
{
    if(!wire.IsPlaced()||!wire.ValidPlacement()||!base||!wire.Remaining||wire.PreviousRemaining)return;
    if(wire.Motion!=LiveDropWire::PlacedReleased)
    {
        hand.Push(wire,base,world.GetRunner().WorldTicket(),Clock::now());
        return;
    }
    EndHand(wire);
    ApplyPlaced(world,wire,base);
}

void ReceiveMotion(const LiveDropWire& wire) noexcept
{
    if (!wire.ValidPlacement()||!wire.Remaining||wire.Motion<LiveDropWire::Held||
        wire.Motion>LiveDropWire::Released||!World::Exists()) return;
    if (!FindStack(wire.Token))
    {
        std::scoped_lock lock(guard);
        pendingPoses.erase(wire.Token);
        return;
    }
    auto& world=World::Get();
    if (world.IsLoadingSave()||!world.GetTransport().IsOnline()) return;
    if(wire.Motion!=LiveDropWire::Released)
    {
        {std::scoped_lock lock(guard);pendingPoses.erase(wire.Token);}
        hand.Push(wire,{},world.GetRunner().WorldTicket(),Clock::now());
        return;
    }
    EndHand(wire);
    const auto result=PositionStack(world,wire);
    std::scoped_lock lock(guard);
    if(wire.Motion==LiveDropWire::Released && (result!=Applied::Unavailable || !pendingPoses.contains(wire.Token)))
        RuntimeDiagnostics::RecordLazy("drop_motion_final",[&]{return fmt::format(
            "token={} applied={} pending={}",wire.Token,result==Applied::Done,result==Applied::Unavailable);});
    // Only the final pose remains pending when a known reference is not
    // ready. Never accumulate a playback history or stale held samples.
    if (result==Applied::Unavailable&&wire.Motion==LiveDropWire::Released)
        pendingPoses.insert_or_assign(wire.Token,wire);
    else pendingPoses.erase(wire.Token);
}

namespace
{
// true = no further readiness retry in this visit. A conflict is not proof
// of absence: keep the original co-save record and native property intact.
bool RestoreCandidate(World& world,uint32_t cell,uint32_t form,uint64_t token,bool online) noexcept
{
    DropBinding d{};
    if(!ReadBinding(form,d)||d.Token!=token||d.Cell!=cell)return true;
    if(!online&&d.Target==STMCoSave::NoDropTarget)return true;
    auto* ref=Cast<TESObjectREFR>(TESForm::GetById(form));
    auto* parent=ref?ref->GetParentCellEx():nullptr;
    if(!ref||ref->IsStillLoading()||!parent||!parent->IsAttached())return false;
    if(d.Target==0&&ref->IsDeleted()&&ref->IsTemporary()&&ref->formID==d.Form&&
        ref->baseForm&&ref->baseForm->formID==d.Base&&parent->formID==d.Cell)
    {
        EraseBinding(d.Form,d.Token);
        return true;
    }
    const auto state=ReconcileSavedBinding(ref,d);
    if(state!=SavedBindingState::Matched)return state==SavedBindingState::Conflict;
    if(!online&&d.Target==STMCoSave::NoDropTarget)return true; // target already present
    const auto handle=ref->GetHandle().handle.iBits;
    if(!handle)return false;
    if(online)
    {
        return BindSaved(world,ref,d);
    }
    {
        std::scoped_lock lock(guard);
        LiveDropWire wire{};wire.Token=d.Token;wire.Remaining=d.Count;
        if(!stacks.emplace(d.Token,Stack{wire,handle,d.Form,d.Base,d.Count}).second)return true;
    }
    const auto applied=Retire(d.Token,d.Target);
    {std::scoped_lock lock(guard);stacks.erase(d.Token);}
    return applied!=Applied::Unavailable;
}

void RestoreSavedCell(World& world,PlayerCharacter& player,bool online,bool pendingTick) noexcept
{
    auto* cell=player.GetParentCellEx();
    const auto id=cell&&cell->IsAttached()?cell->formID:0u;
    const bool changed=id!=restoredCell;
    if(changed)
    {
        restoredCell=id;restoreCandidates.clear();restoreCursor=0;
        if(id)
        {
            try
            {
                const auto list=API<uint32_t(*)(uint32_t,DropBinding*,uint32_t)>("STMCoSaveDropList");
                const auto n=list?list(id,nullptr,0):0u;
                if(n&&n<=65536)
                {
                    std::vector<DropBinding> records(n);
                    const auto actual=list(id,records.data(),n);
                    if(actual<=n)
                        for(uint32_t i=0;i<actual;++i)
                            if(online||records[i].Target!=STMCoSave::NoDropTarget)
                                restoreCandidates.emplace_back(records[i].Form,records[i].Token);
                }
            }
            catch(...) {}
        }
    }
    if(!id||(!changed&&!pendingTick)||restoreCandidates.empty())return;
    // Do not re-enumerate the DLL or process the same unresolved candidate
    // twice in one frame. Completed/conflicting entries leave the list.
    const auto budget=std::min<size_t>(32,restoreCandidates.size());
    for(size_t i=0;i<budget&&!restoreCandidates.empty();++i)
    {
        if(restoreCursor>=restoreCandidates.size())restoreCursor=0;
        const auto [form,token]=restoreCandidates[restoreCursor];
        if(RestoreCandidate(world,id,form,token,online))
        {
            restoreCandidates[restoreCursor]=restoreCandidates.back();
            restoreCandidates.pop_back();
        }
        else ++restoreCursor;
    }
}
}

namespace
{
void ReportRestoredDrops(World& world,PlayerCharacter& player) noexcept
{
    {
        std::scoped_lock lock(guard);
        if (restoredReports.empty()) return;
    }
    // Register a recovered reference only after native actor assignment.
    // The report itself never changes either player's inventory.
    auto* playerCell=player.GetParentCellEx();
    if (!playerCell) return;
    for(auto entity:world.view<FormIdComponent,LocalComponent>())
    {
        if(world.get<FormIdComponent>(entity).Id!=player.formID)continue;
        const auto owner=OwnershipSystem::GetOutgoingOwnership(world,entity,false);
        if(!owner)break;
        std::scoped_lock lock(guard);
        for(auto reportIt=restoredReports.begin();reportIt!=restoredReports.end();)
        {
            const auto token=reportIt++->first;
            if(pendingCounts.contains(token))continue;
            const auto it=stacks.find(token);
            if(it==stacks.end()||!it->second.Count)continue;
            auto* ref=Resolve(it->second);
            if(!ref||ref->IsDisabled()||Protected(ref)||Count(ref)!=it->second.Count)continue;
            auto* cell=ref->GetParentCellEx();
            if(!cell||!cell->IsAttached()||cell!=playerCell)continue;
            RequestInventoryChanges report{};
            report.ServerId=owner->ServerId;report.OwnershipEpoch=owner->OwnershipEpoch;
            report.Ground=it->second.Wire;report.Ground.Motion=LiveDropWire::Restore;
            if(!world.GetModSystem().GetServerModId(it->second.Base,report.Item.BaseId))continue;
            if(world.GetTransport().Send(report))restoredReports.erase(token);
        }
        break;
    }

}
}

void Update(World& world) noexcept
{
    if(world.IsLoadingSave())return;
    const bool online=world.GetTransport().IsOnline();
    if(!online&&wasOnline){Clear();wasOnline=false;}
    if(online&&!wasOnline){restoredCell=0;restoreCandidates.clear();restoreCursor=0;wasOnline=true;}
    auto* player=PlayerCharacter::Get();
    if(!player)return;
    if(!online&&world.GetTransport().HasWorldSession())return;
    const auto now=Clock::now();
    const bool pendingTick=now>=nextPending;
    if(pendingTick)nextPending=now+std::chrono::milliseconds(250);
    const auto previousCell=restoredCell;
    RestoreSavedCell(world,*player,online,pendingTick);
    if(!online)return;
    AdvanceHand(world,now);
    if(world.IsLoadingSave()||!world.GetTransport().IsOnline()||PlayerCharacter::Get()!=player)return;
    // Recovery reports describe previously saved references, not live drops.
    // Retry on the existing pending cadence, immediately on entering a cell.
    if (pendingTick||restoredCell!=previousCell) ReportRestoredDrops(world,*player);
    if (pendingTick)
    {
        // Retry only confirmed updates for already known references, not
        // a scan of all objects and not a delay in live drop/pickup handling.
        std::vector<std::pair<uint64_t,uint32_t>> counts;
        std::vector<LiveDropWire> poses;
        {
            std::scoped_lock lock(guard);
            for (const auto& entry:pendingCounts) counts.emplace_back(entry.first,entry.second);
            for (const auto& [id,pose]:pendingPoses) poses.push_back(pose);
        }
        for (const auto& [id,n]:counts) ApplyRemaining(id,n);
        for (const auto& pose:poses) ReceiveMotion(pose);
    }
    const auto grabbed=GrabbedHandle(*player);
    auto* held=grabbed?TESObjectREFR::GetByHandle(grabbed):nullptr;
    TrackPlaced(world,*player,held,grabbed,now);
    const auto token=held?DescribePickup(held).Token:0;
    if (token&&token!=moving)
    {
        if (moving) SendPose(world,*player,moving,LiveDropWire::Released);
        moving=token;settleUntil={};nextMotion=now;
        std::scoped_lock lock(guard);
        pendingPoses.erase(token);
    }
    if (!moving) return;
    if (token==moving) settleUntil={};
    else if (settleUntil==Clock::time_point{}) settleUntil=now+std::chrono::milliseconds(1200);
    if (now<nextMotion) return;
    nextMotion=now+std::chrono::milliseconds(50);
    const auto phase=token==moving?LiveDropWire::Held:
        now>=settleUntil?LiveDropWire::Released:LiveDropWire::Settling;
    const bool sent=SendPose(world,*player,moving,phase);
    if (phase==LiveDropWire::Released&&
        (sent||now>=settleUntil+std::chrono::milliseconds(500)))
    {moving=0;settleUntil={};}
}

void ForgetNative(uint32_t form) noexcept
{
    if(form<0xff000000u)return;
    std::scoped_lock lock(guard);
    DropBinding d{};
    if(ReadBinding(form,d))EraseBinding(form,d.Token);
    for(auto it=stacks.begin();it!=stacks.end();)
    {
        if(it->second.Form!=form){++it;continue;}
        pendingCounts.erase(it->first);pendingPoses.erase(it->first);restoredReports.erase(it->first);
        it=stacks.erase(it);
    }
}
void Clear() noexcept
{
    std::scoped_lock lock(guard);
    stacks.clear();pendingCounts.clear();pendingPoses.clear();restoredReports.clear();restoredCell=0;restoreCandidates.clear();restoreCursor=0;wasOnline=false;
    placedGrab={};hand={};
    moving=0;nextMotion={};settleUntil={};nextPending={}; // never delete native references on disconnect/load
}
}
