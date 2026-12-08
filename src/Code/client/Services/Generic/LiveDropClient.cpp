#include <TiltedOnlinePCH.h>
#include <Services/LiveDropClient.h>
#include <World.h>
#include <Services/TransportService.h>
#include <Services/PapyrusService.h>
#include <Systems/OwnershipSystem.h>
#include <Messages/RequestInventoryChanges.h>
#include <Games/GrabbedReference.h>
#include <NetImmerse/NiNode.h>
#include <PlayerCharacter.h>
#include <chrono>
#include <optional>
#include <vector>
#include <Actor.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>
#include <ExtraData/ExtraDataList.h>
#include <ExtraData/ExtraCount.h>
#include <Games/Overrides.h>
#include <atomic>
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
std::atomic<uint32_t> sequence{0};
// Latest desired state only, and only for already identified native stacks.
std::map<uint64_t,uint32_t> pendingCounts;
std::map<uint64_t,LiveDropWire> pendingPoses;
using Clock=std::chrono::steady_clock;
uint64_t moving{};
Clock::time_point nextMotion{},settleUntil{},nextPending{};

TESObjectREFR* Resolve(const Stack& s) noexcept
{
    auto* ref=s.Handle?TESObjectREFR::GetByHandle(s.Handle):nullptr;
    return ref&&ref->IsTemporary()&&!ref->IsDeleted()&&ref->formID==s.Form&&
        ref->baseForm&&ref->baseForm->formID==s.Base?ref:nullptr;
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
bool SamePhysicalName(TESObjectREFR* ref,const Inventory::Entry& item) noexcept
{
    if (!ref||!item.HasUsableNameData()) return false;
    Inventory::Entry actual{};
    if (auto* extra=ref->GetExtraDataList()) TESObjectREFR::GetItemFromExtraData(actual,extra);
    return actual.HasUsableNameData()&&actual.ExtraName==item.ExtraName;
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
            ref->baseForm->formID!=base||Protected(ref)||!SamePhysicalName(ref,item)) return {};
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
        const auto player=world.GetTransport().GetLocalPlayerId();
        auto next=++sequence;
        if (!next) next=++sequence;
        wire.Token=(static_cast<uint64_t>(player)<<32)|next;
        wire.Remaining=count;
        if (!player||!wire.ValidPlacement()) return {};
        {
            std::scoped_lock lock(guard);
            for (const auto& [id,s]:stacks)
                if (s.Count&&s.Handle==handle&&s.Form==ref->formID&&s.Base==base) return {};
            if (stacks.size()>=65536||!stacks.emplace(wire.Token,Stack{wire,handle,ref->formID,base,count}).second) return {};
        }
        // Keep the native inventory instance data used to create the drop.
        // Count is set by the caller from the observed physical reference.
        return wire;
    }
    catch (...) { return {}; }
}
LiveDropWire DescribePickup(TESObjectREFR* ref) noexcept
{
    if (!ref||!ref->IsTemporary()||!ref->baseForm) return {};
    const auto handle=ref->GetHandle().handle.iBits;
    if (!handle) return {};
    std::scoped_lock lock(guard);
    for (const auto& [id,s]:stacks)
        if (s.Count&&s.Handle==handle&&s.Form==ref->formID&&s.Base==ref->baseForm->formID)
            return s.Wire;
    return {};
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
        if (!s.Count) {pendingCounts.erase(token);pendingPoses.erase(token);}
    }
}
bool Seen(uint64_t token) noexcept
{
    std::scoped_lock lock(guard);
    return token&&stacks.contains(token);
}
bool BindRemote(const LiveDropWire& wire,uint32_t handle,uint32_t base,uint32_t count,const Inventory::Entry& item) noexcept
{
    try
    {
        auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
        if (!wire.ValidPlacement()||!count||!ref||!ref->IsTemporary()||ref->IsDeleted()||
            !ref->baseForm||ref->baseForm->formID!=base||Count(ref)!=count||Protected(ref)||!SamePhysicalName(ref,item)) return false;
        // Real native dropped references remain eligible for ordinary saves.
        std::scoped_lock lock(guard);
        return stacks.size()<65536&&stacks.emplace(wire.Token,Stack{wire,handle,ref->formID,base,count}).second;
    }
    catch (...) {return false;}
}
namespace
{
enum class Applied { Done, Unavailable, Conflict };

Applied Retire(uint64_t token,uint32_t remaining) noexcept
{
    Stack s;
    {
        std::scoped_lock lock(guard);
        auto it=stacks.find(token);
        if (it==stacks.end()||remaining>=it->second.Count) return Applied::Done;
        s=it->second;
    }
    auto* ref=Resolve(s);
    // A reference can be temporarily unavailable while its cell is detached.
    // Keep the latest known count, never substitute another form/handle.
    auto* cell=ref?ref->GetParentCellEx():nullptr;
    if (!ref||!cell||!cell->IsAttached()) return Applied::Unavailable;
    if (Protected(ref)) return Applied::Conflict;
    const auto actual=Count(ref);
    if (actual!=s.Count&&actual!=remaining) return Applied::Conflict;
    ScopedInventoryOverride scope;
    if (actual!=remaining)
    {
        if (!remaining) {ref->Disable();ref->Delete();}
        else
        {
            auto* extra=ref->GetExtraDataList();
            if (!extra||remaining>INT16_MAX) return Applied::Conflict;
            BSWriteLockGuard lock(extra->lock);
            ScopedExtraDataOverride suppress;
            auto* raw=extra->GetByType(ExtraDataType::Count);
            if (!raw||static_cast<ExtraCount*>(raw)->count!=static_cast<int16_t>(s.Count))
                return Applied::Conflict;
            static_cast<ExtraCount*>(raw)->count=static_cast<int16_t>(remaining);
        }
        if (remaining)
        {
            // REFR item extra data change flag (CommonLibSSE-NG
            // TESObjectREFR::ChangeFlags::kItemExtraData). Mark after
            // releasing the extra-data lock so Skyrim can serialize it.
            constexpr uint32_t itemExtraDataChanged = 1u << 10;
            if (!ref->MarkChanged(itemExtraDataChanged))
                spdlog::debug("STM drop {}: native MarkChanged returned false", token);
        }
    }
    std::scoped_lock lock(guard);
    if (auto it=stacks.find(token);it!=stacks.end()&&it->second.Handle==s.Handle&&
        it->second.Form==s.Form&&it->second.Count==s.Count)
    {it->second.Count=remaining;it->second.Wire.Remaining=remaining;}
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

Applied PositionStack(World& world,const LiveDropWire& wire) noexcept
{
    auto s=FindStack(wire.Token);
    if (!s) return Applied::Conflict;
    auto* ref=Resolve(*s);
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
    const auto* setPosition=world.ctx().at<PapyrusService>().Get("ObjectReference","SetPosition");
    if (!setPosition||!GameVM::Get()||!GameVM::Get()->virtualMachine) return Applied::Unavailable;
    // Existing native setter; no raw NiNode/physics writes, no teleport or
    // forcibly loaded cell. Final pose is sent by the actual grabbing client.
    PapyrusFunction<void,TESObjectREFR,float,float,float>{setPosition}(ref,wire.Position.x,wire.Position.y,wire.Position.z);
    ref->SetRotation(wire.X,wire.Y,wire.Z);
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

void ApplyRemaining(uint64_t token,uint32_t remaining) noexcept
{
    {
        std::scoped_lock lock(guard);
        auto it=stacks.find(token);
        if (it==stacks.end()||remaining>=it->second.Count)
        {
            if (auto pending=pendingCounts.find(token);pending!=pendingCounts.end()&&
                (it==stacks.end()||pending->second>=it->second.Count)) pendingCounts.erase(pending);
            return;
        }
        auto [p,inserted]=pendingCounts.emplace(token,remaining);
        if (!inserted) p->second=std::min(p->second,remaining);
        remaining=p->second;
        if (!remaining) pendingPoses.erase(token);
    }
    const auto result=Retire(token,remaining);
    if (result!=Applied::Unavailable)
    {
        std::scoped_lock lock(guard);
        const auto p=pendingCounts.find(token);
        if (p!=pendingCounts.end()&&p->second==remaining) pendingCounts.erase(p);
        if (result==Applied::Conflict)
            spdlog::warn("STM drop {}: local count or quest state differs, retaining native item",token);
    }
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
    const auto result=PositionStack(world,wire);
    std::scoped_lock lock(guard);
    // Only the final pose remains pending when a known reference is not
    // ready. Never accumulate a playback history or stale held samples.
    if (result==Applied::Unavailable&&wire.Motion==LiveDropWire::Released)
        pendingPoses.insert_or_assign(wire.Token,wire);
    else pendingPoses.erase(wire.Token);
}

void Update(World& world) noexcept
{
    if (world.IsLoadingSave()||!world.GetTransport().IsOnline()) return;
    auto* player=PlayerCharacter::Get();
    if (!player) return;
    const auto now=Clock::now();
    if (now>=nextPending)
    {
        nextPending=now+std::chrono::milliseconds(250);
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

void Clear() noexcept
{
    std::scoped_lock lock(guard);
    stacks.clear();pendingCounts.clear();pendingPoses.clear();
    moving=0;nextMotion={};settleUntil={};nextPending={}; // never delete native references on disconnect/load
}
}
