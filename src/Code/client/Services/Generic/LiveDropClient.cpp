#include <Services/LiveDropClient.h>
#include <Services/CampaignAccess.h>
#include <CampaignIdentity.h>
#include <LiveDropEss.h>
#include <LiveDropHistory.h>
#include <LiveDropRegistry.h>
#include <World.h>
#include <TiltedOnlinePCH.h>
#include <Forms/TESObjectCELL.h>
#include <Games/Skyrim/TESObjectREFR.h>
#include <Games/Skyrim/ExtraData/ExtraDataList.h>
#include <Games/Skyrim/ExtraData/ExtraCount.h>
#include <Games/Overrides.h>
#include <chrono>
#include <map>
#include <mutex>

namespace LiveDropClient
{
namespace
{
struct Entry
{
    uint32_t Handle{},Form{},Base{},Remaining{};
    bool Original{};
};
std::mutex guard;
std::map<uint64_t,Entry> drops;
std::map<uint64_t,uint32_t> pendingPickups;
struct PendingProjection {LiveDropHistory::Snapshot Snapshot;uint64_t LocationEpoch{};bool ExistingOnly{};};
std::map<uint64_t,PendingProjection> pendingProjections;
// Rebound only during authentication and frame updates. The load boundary
// excludes both before discarding the old world's candidates.
std::vector<LiveDropEss::Original> loadedOriginals;
std::set<uint64_t> originalProofs;
bool preparedEss{};
std::chrono::steady_clock::time_point nextPickupRetry{};
TESObjectREFR* Resolve(const Entry& e)
{
    auto* ref=e.Handle?TESObjectREFR::GetByHandle(e.Handle):nullptr;
    return ref&&ref->formID==e.Form&&ref->IsTemporary()&&!ref->IsDeleted()&&
        ref->baseForm&&ref->baseForm->formID==e.Base?ref:nullptr;
}
// STR ExtraDataList::GetCount counts linked BSExtraData nodes, NOT items.
uint32_t StackCount(const ExtraDataList* extra)
{
    const auto* count=extra?static_cast<const ExtraCount*>(extra->GetByType(ExtraDataType::Count)):nullptr;
    return count?(count->count>0?static_cast<uint32_t>(count->count):0u):1u;
}
Entry Describe(uint32_t handle,uint32_t count)
{
    auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
    if (!count||!ref||!ref->IsTemporary()||ref->IsDeleted()||!ref->baseForm) return {};
    return {handle,ref->formID,ref->baseForm->formID,count};
}

void ResolveLoadedOriginals(bool announce)
{
    for (auto it=loadedOriginals.begin();it!=loadedOriginals.end();)
    {
        const auto& expected=*it;
        auto* ref=Cast<TESObjectREFR>(TESForm::GetById(expected.Form));
        const auto* cell=ref?ref->GetParentCellEx():nullptr;
        if (!cell || !cell->IsAttached())
        {
            ++it;
            continue;
        }
        LiveDropEss::Original observed;
        const auto handle=ref->GetHandle().handle.iBits;
        if (!handle || TESObjectREFR::GetByHandle(handle)!=ref ||
            !InspectEssOriginal(expected.Token,*ref,observed) || !LiveDropEss::Matches(expected,observed))
        {
            spdlog::info("STM drop: loaded original did not match token {}, reference {:X}",expected.Token,expected.Form);
            it=loadedOriginals.erase(it);
            continue;
        }
        if (const auto token=TokenFor(ref);!token || token==expected.Token)
        {
            const auto entry=Describe(handle,observed.Count);
            if (entry.Handle)
            {
                std::scoped_lock lock(guard);
                if (const auto [row,inserted]=drops.try_emplace(expected.Token,Entry{entry.Handle,entry.Form,entry.Base,entry.Remaining,true});inserted)
                {
                    if (announce) originalProofs.insert(row->first);
                    spdlog::info("STM drop: restored original token {} from exact ESS, reference {:X}",row->first,entry.Form);
                }
            }
        }
        it=loadedOriginals.erase(it);
    }
}
}

std::vector<LiveDropEss::Original> CaptureEssOriginals() noexcept
{
    try
    {
        std::vector<std::pair<uint64_t,Entry>> candidates;
        {
            std::scoped_lock lock(guard);
            for (const auto& [token,entry]:drops)
            {
                if (!entry.Original || !entry.Remaining) continue;
                candidates.emplace_back(token,entry);
                if (candidates.size()==LiveDropRegistry::MaxRecoveryTokens) break;
            }
        }
        std::vector<LiveDropEss::Original> result;
        for (const auto& [token,entry]:candidates)
        {
            auto* ref=Resolve(entry);
            LiveDropEss::Original observed;
            if (ref && InspectEssOriginal(token,*ref,observed) && observed.Count==entry.Remaining)
                result.push_back(std::move(observed));
        }
        return result;
    }
    catch (...) {return {};}
}

void StoreEssOriginals(const std::filesystem::path& root,const CampaignCheckpoint::Record& save,
    std::vector<LiveDropEss::Original> originals) noexcept
{
    if (originals.empty()) return;
    try
    {
        const auto after=CaptureEssOriginals();
        std::erase_if(originals,[&](const auto& item)
        {
            const auto it=std::lower_bound(after.begin(),after.end(),item.Token,
                [](const auto& actual,uint64_t token){return actual.Token<token;});
            return it==after.end() || !LiveDropEss::Matches(item,*it);
        });
        if (!LiveDropEss::Store(root,save,originals)) spdlog::warn("STM drop: write of ESS originals failed");
    }
    catch (...) {spdlog::warn("STM drop: could not store ESS originals");}
}

bool PrepareLoadedOriginals(const std::filesystem::path& root,const CampaignIdentity::Stamp& save,std::string_view digest) noexcept
{
    if (!CampaignCheckpoint::DigestValid(digest)) return false;
    try
    {
        if (!preparedEss)
        {
            loadedOriginals=LiveDropEss::Read(root,save,digest);
            preparedEss=true;
            if (!loadedOriginals.empty()) spdlog::info("STM drop: loaded {} original locators for exact ESS",loadedOriginals.size());
        }
        ResolveLoadedOriginals(false);
        return true;
    }
    catch (...) {spdlog::warn("STM drop: could not prepare originals for the loaded ESS");return false;}
}

std::optional<OriginalProof> PendingOriginalProof() noexcept
{
    std::scoped_lock lock(guard);
    for (auto it=originalProofs.begin();it!=originalProofs.end();)
    {
        const auto row=drops.find(*it);
        if (row==drops.end() || !row->second.Remaining)
        {it=originalProofs.erase(it);continue;}
        if (Resolve(row->second)) return OriginalProof{row->first,row->second.Base};
        ++it;
    }
    return {};
}

void MarkOriginalProofSent(uint64_t token) noexcept
{
    std::scoped_lock lock(guard);
    originalProofs.erase(token);
}
uint64_t RecordLocal(uint32_t handle,uint32_t count) noexcept
{
    try
    {
        if (!World::Exists()||!World::Get().GetTransport().IsOnline()) return 0;
        auto entry=Describe(handle,count);
        if (!entry.Handle) return 0;
        entry.Original=true;
        std::scoped_lock lock(guard);
        for (const auto& [id,e]:drops)
            if (e.Handle==handle&&e.Form==entry.Form&&e.Base==entry.Base&&e.Remaining)
            {spdlog::warn("STM: native drop returned an already tracked handle, token {}",id);return 0;}
        for (unsigned attempt=0;attempt<16;++attempt)
        {
            const auto token=CampaignIdentity::RandomId();
            if (token&&drops.emplace(token,entry).second) return token;
        }
    }
    catch (...) {spdlog::error("STM: cannot track native drop");}
    return 0;
}
Observation ObserveLocal(uint32_t handle,uint32_t base,int32_t requested,int64_t debit) noexcept
{
    if (!World::Exists()||!World::Get().GetTransport().IsOnline()) return {};
    if (requested<=0||debit<0||debit>requested)
    {
        spdlog::warn("STM drop: invalid native debit {}, requested {}",debit,requested);
        return {};
    }
    auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
    if (ref&&ref->IsTemporary()&&!ref->IsDeleted()&&ref->baseForm&&ref->baseForm->formID==base)
    {
        const auto* extra=ref->GetExtraDataList();
        const uint32_t count=StackCount(extra);
        if (count&&count<=static_cast<uint32_t>(requested)&&(!debit||debit==count))
        {
            // A second observation of the same physical reference is not
            // another world drop. In particular do not synthesize a debit
            // if the enclosing native hook already reported the reference.
            if (TokenFor(ref))
            {
                spdlog::warn("STM drop: already observed native handle {:X}, debit {}",handle,debit);
                return {static_cast<int32_t>(debit),0,false};
            }
            const auto token=RecordLocal(handle,count);
            spdlog::info("STM drop observed: handle {:X}, base {:X}, count {}, debit {}, token {}",handle,base,count,debit,token);
            return {static_cast<int32_t>(count),token,true};
        }
        spdlog::warn("STM drop: native stack count {}, debit {}, requested {} disagree",count,debit,requested);
    }
    else
        spdlog::warn("STM drop: no matching native ground reference for handle {:X}, base {:X}, debit {}",handle,base,debit);
    // Keep an independently verified inventory change, but never spawn an
    // unverified ground stack. A failed native action sends nothing.
    return {static_cast<int32_t>(debit),0,false};
}
StackCheck InspectStack(uint32_t handle,uint32_t expectedBase,uint32_t expectedCount) noexcept
{
    auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
    if(!ref||!ref->IsTemporary()||ref->IsDeleted()||!ref->baseForm)
        return {};
    const auto* extra=ref->GetExtraDataList();
    const auto count=StackCount(extra);
    const auto base=ref->baseForm->formID;
    const auto state=base!=expectedBase?StackCheck::State::WrongBase:
        count!=expectedCount?StackCheck::State::WrongCount:StackCheck::State::Match;
    return {state,base,count};
}
uint64_t TokenFor(const TESObjectREFR* object) noexcept
{
    if (!object||!object->IsTemporary()||!object->baseForm) return 0;
    std::scoped_lock lock(guard);
    if (drops.empty()) return 0;
    const auto handle=object->GetHandle().handle.iBits;
    for (const auto& [token,e]:drops)
        if (e.Remaining&&e.Handle==handle&&e.Form==object->formID&&e.Base==object->baseForm->formID) return token;
    return 0;
}
TESObjectREFR* Reference(uint64_t token) noexcept
{
    std::scoped_lock lock(guard);
    const auto it=drops.find(token);
    return it!=drops.end()&&it->second.Remaining?Resolve(it->second):nullptr;
}
void ObservedPickup(uint64_t token,uint32_t count) noexcept
{
    if (!token||!count) return;
    std::scoped_lock lock(guard);
    if (auto it=drops.find(token);it!=drops.end())
    {
        it->second.Remaining=count>=it->second.Remaining?0:it->second.Remaining-count;
        spdlog::info("STM pickup check: token {}, native inventory credit {}, tracked remaining {}",token,count,it->second.Remaining);
    }
}
bool Seen(uint64_t token) noexcept
{
    std::scoped_lock lock(guard);
    return token&&drops.contains(token);
}
bool RecordRemote(uint64_t token,uint32_t handle,uint32_t count) noexcept
{
    if (!token) return false;
    try
    {
        auto entry=Describe(handle,count);
        if (!entry.Handle) return false;
        auto* ref=Resolve(entry);
        if (!ref) return false;
        // The remote copy is a network projection, not a second ESS object.
        ref->SetSkipSaveFlag(true);
        std::scoped_lock lock(guard);
        return drops.emplace(token,entry).second;
    }
    catch (...) {spdlog::error("STM: cannot track remote native drop");}
    return false;
}
static void ApplyPendingPickup(uint64_t token, bool retry) noexcept
{
    Entry entry;
    uint32_t remaining{};
    {
        std::scoped_lock lock(guard);
        const auto pending=pendingPickups.find(token);
        if (pending==pendingPickups.end()) return;
        const auto it=drops.find(token);
        remaining=pending->second;
        if (it==drops.end()||remaining>=it->second.Remaining)
        {
            pendingPickups.erase(pending);
            return;
        }
        entry=it->second;
    }
    auto* ref=Resolve(entry);
    if (!ref)
    {
        if (!retry) spdlog::info("STM pickup retire: token {}, expected {}, status UNAVAILABLE",token,remaining);
        return;
    }
    // Commit local tracking only after updating the exact physical copy.
    ScopedInventoryOverride scope;
    if (!remaining) {ref->Disable();ref->Delete();}
    else
    {
        auto* extra=ref->GetExtraDataList();
        auto* count=extra?extra->GetByType(ExtraDataType::Count):nullptr;
        if (count&&remaining<=INT16_MAX&&StackCount(extra)==entry.Remaining)
            static_cast<ExtraCount*>(count)->count=static_cast<int16_t>(remaining);
        else if (StackCount(extra)!=remaining)
        {
            if (!retry)
            {
                spdlog::warn("STM: native drop partial count cannot be applied, token {}",token);
                spdlog::info("STM pickup retire: token {}, expected {}, status COUNT_MISMATCH",token,remaining);
            }
            return;
        }
    }
    // Do not dereference a deleted native object. Re-resolve the exact
    // original identity; absence is observed, not a proof of visual state.
    if(!remaining)
        spdlog::info("STM pickup retire: token {}, expected 0, status {}",token,Resolve(entry)?"STILL_RESOLVES":"REF_ABSENT");
    else
    {
        const auto check=InspectStack(entry.Handle,entry.Base,remaining);
        spdlog::info("STM pickup retire: token {}, expected {}, status {}",token,remaining,
            check.Result==StackCheck::State::Match?"COUNT_MATCH":"UNVERIFIED");
    }
    std::scoped_lock lock(guard);
    if (auto it=drops.find(token);it!=drops.end()&&it->second.Handle==entry.Handle&&
        it->second.Form==entry.Form&&it->second.Base==entry.Base&&remaining<it->second.Remaining)
    {
        it->second.Remaining=remaining;
        if (const auto pending=pendingPickups.find(token);pending!=pendingPickups.end()&&pending->second>=remaining)
            pendingPickups.erase(pending);
    }
}
void ApplyPickup(uint64_t token,uint32_t remaining) noexcept
{
    if (!token||!World::Exists()||World::Get().IsLoadingSave()) return;
    try
    {
        {
            std::scoped_lock lock(guard);
            const auto it=drops.find(token);
            if (auto snapshot=pendingProjections.find(token);snapshot!=pendingProjections.end())
            {
                if (!remaining) pendingProjections.erase(snapshot);
                else if (remaining<snapshot->second.Snapshot.Remaining) snapshot->second.Snapshot.Remaining=remaining;
            }
            if (it==drops.end())
            {
                if (!remaining) drops.try_emplace(token);
                return;
            }
            if (remaining>=it->second.Remaining) return;
            const auto [pending,inserted]=pendingPickups.try_emplace(token,remaining);
            if (!inserted&&remaining<pending->second) pending->second=remaining;
        }
        ApplyPendingPickup(token,false);
    }
    catch (...) {spdlog::error("STM pickup retire: could not queue token {}",token);}
}
void ReceiveSnapshot(uint64_t token,std::string_view payload,uint64_t locationEpoch) noexcept
{
    try
    {
        if (!token || payload.size()>1800 || !World::Exists() || World::Get().IsLoadingSave() ||
            !CampaignAccess::Automatic()) return;
        const bool existingOnly=payload.starts_with(LiveDropHistory::ExistingReferencePrefix);
        if (existingOnly) payload.remove_prefix(LiveDropHistory::ExistingReferencePrefix.size());
        auto snapshot=LiveDropHistory::Decode(payload);
        if (!snapshot || snapshot->Token!=token || !snapshot->Remaining || !snapshot->Ground) return;
        bool known=false;
        {
            std::scoped_lock lock(guard);
            const auto entry=drops.find(token);
            known=entry!=drops.end();
            if ((known && entry->second.Remaining && snapshot->Settled) || (!known && !existingOnly))
            {
                if (known) snapshot->Remaining=(std::min)(snapshot->Remaining,entry->second.Remaining);
                if (const auto it=pendingProjections.find(token);it!=pendingProjections.end() && it->second.LocationEpoch==locationEpoch)
                    snapshot->Remaining=(std::min)(snapshot->Remaining,it->second.Snapshot.Remaining);
                pendingProjections.insert_or_assign(token,PendingProjection{*snapshot,locationEpoch,existingOnly||known});
            }
        }
        if (known) ApplyPickup(token,snapshot->Remaining);
    }
    catch (...) {spdlog::error("STM drop receive: could not queue snapshot for token {}",token);}
}

static void ApplyProjection(uint64_t token,uint64_t locationEpoch,
    const std::function<bool(const LiveDropHistory::Snapshot&)>& reposition)
{
    LiveDropHistory::Snapshot snapshot;
    bool known=false;
    {
        std::scoped_lock lock(guard);
        const auto it=pendingProjections.find(token);
        if (it==pendingProjections.end()) return;
        const auto entry=drops.find(token);
        known=entry!=drops.end();
        if (it->second.LocationEpoch!=locationEpoch ||
            (known && (!entry->second.Remaining || !it->second.Snapshot.Settled)) ||
            (!known && it->second.ExistingOnly))
        {pendingProjections.erase(it);return;}
        snapshot=it->second.Snapshot;
    }
    if (known)
    {
        if (reposition && reposition(snapshot))
            ForgetSettledPosition(token);
        return;
    }
    const auto handle=SpawnProjection(snapshot);
    if (!handle) return;
    if (!RecordRemote(token,handle,snapshot.Remaining))
    {
        if (auto* ref=TESObjectREFR::GetByHandle(handle);ref && ref->IsTemporary() && !ref->IsDeleted())
        {
            ScopedInventoryOverride suppress;
            ref->Disable();ref->Delete();
        }
        return;
    }
    std::scoped_lock lock(guard);
    pendingProjections.erase(token);
    spdlog::info("STM drop receive: projected token {}, count {}, native handle {:X}",token,snapshot.Remaining,handle);
}

void UpdateRecovery(uint64_t locationEpoch,
    const std::function<bool(const LiveDropHistory::Snapshot&)>& reposition) noexcept
{
    if (!World::Exists()||World::Get().IsLoadingSave()||!World::Get().GetTransport().IsOnline()||
        !CampaignAccess::Automatic()) return;
    try
    {
        std::vector<uint64_t> tokens;
        std::vector<uint64_t> projections;
        {
            std::scoped_lock lock(guard);
            if (pendingPickups.empty() && pendingProjections.empty() && loadedOriginals.empty()) return;
            const auto now=std::chrono::steady_clock::now();
            if (now<nextPickupRetry) return;
            nextPickupRetry=now+std::chrono::milliseconds(250);
            tokens.reserve(pendingPickups.size());
            for (const auto& pending:pendingPickups) tokens.push_back(pending.first);
            projections.reserve(pendingProjections.size());
            for (const auto& pending:pendingProjections) projections.push_back(pending.first);
        }
        ResolveLoadedOriginals(true);
        for (const auto token:tokens) ApplyPendingPickup(token,true);
        for (const auto token:projections) ApplyProjection(token,locationEpoch,reposition);
    }
    catch (...) {spdlog::error("STM pickup retire: could not retry pending references");}
}
void ForgetSettledPosition(uint64_t token) noexcept
{
    std::scoped_lock lock(guard);
    if (drops.contains(token)) pendingProjections.erase(token);
}
void ForgetPendingProjections() noexcept
{
    std::scoped_lock lock(guard);
    pendingProjections.clear();
}
std::vector<uint64_t> KnownTokens()
{
    std::vector<uint64_t> result;
    std::scoped_lock lock(guard);
    for (const auto& [token,entry]:drops)
    {
        if (!entry.Remaining) continue;
        result.push_back(token);
        if (result.size()==LiveDropRegistry::MaxRecoveryTokens) break;
    }
    return result;
}
std::vector<uint64_t> KnownOriginalTokens()
{
    std::vector<uint64_t> result;
    std::scoped_lock lock(guard);
    unsigned considered=0;
    for (const auto& [token,entry]:drops)
    {
        if (!entry.Remaining) continue;
        if (entry.Original && Resolve(entry)) result.push_back(token);
        if (++considered==LiveDropRegistry::MaxRecoveryTokens) break;
    }
    return result;
}
void Forget() noexcept
{
    // An ESS load invalidates the old world's handles. Never delete them here.
    std::scoped_lock lock(guard);
    drops.clear();
    pendingPickups.clear();
    pendingProjections.clear();
    loadedOriginals.clear();
    originalProofs.clear();
    preparedEss=false;
    nextPickupRetry={};
}
}
