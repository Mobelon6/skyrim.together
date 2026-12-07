#include <TiltedOnlinePCH.h>
#include <Services/LiveDropClient.h>
#include <World.h>
#include <Services/TransportService.h>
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
}
LiveDropWire ObserveLocal(uint32_t handle,uint32_t base,uint32_t requested,Inventory::Entry& item) noexcept
{
    try
    {
        if (!World::Exists()||!World::Get().GetTransport().IsOnline()||
            World::Get().IsLoadingSave()||!requested||item.IsQuestItem) return {};
        auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
        if (!ref||!ref->IsTemporary()||ref->IsDeleted()||!ref->baseForm||
            ref->baseForm->formID!=base||Protected(ref)) return {};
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
    }
}
bool Seen(uint64_t token) noexcept
{
    std::scoped_lock lock(guard);
    return token&&stacks.contains(token);
}
bool BindRemote(const LiveDropWire& wire,uint32_t handle,uint32_t base,uint32_t count) noexcept
{
    try
    {
        auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
        if (!wire.ValidPlacement()||!count||!ref||!ref->IsTemporary()||ref->IsDeleted()||
            !ref->baseForm||ref->baseForm->formID!=base||Count(ref)!=count||Protected(ref)) return false;
        // Real native dropped references remain eligible for ordinary saves.
        std::scoped_lock lock(guard);
        return stacks.size()<65536&&stacks.emplace(wire.Token,Stack{wire,handle,ref->formID,base,count}).second;
    }
    catch (...) {return false;}
}
void ApplyRemaining(uint64_t token,uint32_t remaining) noexcept
{
    Stack s;
    {
        std::scoped_lock lock(guard);
        auto it=stacks.find(token);
        if (it==stacks.end()||remaining>=it->second.Count) return;
        s=it->second;
    }
    auto* ref=Resolve(s);
    // Never delete a different same-base reference or a protected original.
    if (!ref||Protected(ref)) return;
    const auto actual=Count(ref);
    if (actual!=s.Count&&actual!=remaining) return;
    ScopedInventoryOverride scope;
    if (actual!=remaining)
    {
        if (!remaining) {ref->Disable();ref->Delete();}
        else
        {
            auto* extra=ref->GetExtraDataList();
            if (!extra||remaining>INT16_MAX) return;
            BSWriteLockGuard lock(extra->lock);
            ScopedExtraDataOverride suppress;
            auto* raw=extra->GetByType(ExtraDataType::Count);
            if (!raw||static_cast<ExtraCount*>(raw)->count!=static_cast<int16_t>(s.Count)) return;
            static_cast<ExtraCount*>(raw)->count=static_cast<int16_t>(remaining);
        }
    }
    std::scoped_lock lock(guard);
    if (auto it=stacks.find(token);it!=stacks.end()&&it->second.Handle==s.Handle&&
        it->second.Form==s.Form&&it->second.Count==s.Count)
    {it->second.Count=remaining;it->second.Wire.Remaining=remaining;}
}
void Clear() noexcept
{
    std::scoped_lock lock(guard);
    stacks.clear(); // never delete native references on disconnect/load
}
}
