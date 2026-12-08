#pragma once
#include <Structs/Inventory.h>
#include <algorithm>
#include <cstdint>
#include <limits>

// A real native reset of an already known physical stock, never an
// inferred timer, unknown stock or an ordinary inventory assignment.
inline constexpr bool CanAcceptNativeReset(uint32_t current,uint32_t observed,bool sameStock,
    bool inStockCell,bool observedHiddenVendor,bool otherInCell) noexcept
{
    return current&&current==observed&&current<std::numeric_limits<uint32_t>::max()&&
        sameStock&&(inStockCell||observedHiddenVendor)&&!otherInCell;
}
// The faction's engine reset marker alone, or initialization alone, is
// insufficient. Admit a candidate only after both native observations
// describe the same previously known stock/faction in this session.
inline constexpr bool NativeVendorRestockObserved(uint32_t faction,uint32_t previousFaction,
    uint32_t previousMarker,uint32_t marker,bool generated,bool knownCycle,bool resetPending) noexcept
{
    return faction&&faction==previousFaction&&marker>previousMarker&&
        generated&&knownCycle&&!resetPending;
}
inline constexpr bool NativeResetAccepted(uint32_t oldGeneration,uint32_t received,
    bool senderFirst,bool knownInventory) noexcept
{
    // A newer snapshot from a competing reset is not acknowledgement
    // of our own candidate. Preserve the disputed native inventory.
    return knownInventory&&senderFirst&&oldGeneration&&
        oldGeneration<std::numeric_limits<uint32_t>::max()&&received==oldGeneration+1;
}

// Only the shared remainder; never a veto or player-inventory correction.
inline int32_t ApplySharedContainerDelta(Inventory& inventory,const Inventory::Entry& item) noexcept
{
    if (!item.BaseId || !item.HasUsableNameData() || item.Count==0 || item.Count==std::numeric_limits<int32_t>::min()) return 0;
    if (item.Count>0)
    {
        for (auto& entry:inventory.Entries)
            if (entry.Count>0 && entry.CanBeMerged(item) &&
                item.Count<=std::numeric_limits<int32_t>::max()-entry.Count)
            {
                entry.Count+=item.Count;
                return item.Count;
            }
        inventory.Entries.push_back(item);
        return item.Count;
    }
    int32_t remaining=-item.Count;
    for (auto it=inventory.Entries.begin();it!=inventory.Entries.end() && remaining;)
    {
        if (it->Count<=0 || !it->CanBeMerged(item)) {++it;continue;}
        const auto debit=std::min(it->Count,remaining);
        it->Count-=debit;
        remaining-=debit;
        if (!it->Count) it=inventory.Entries.erase(it);
        else ++it;
    }
    return item.Count+remaining;
}

// Match positive counts across split native stacks. Callers retain the
// unmatched portions. This is not a max-merge of live inventories.
inline void MatchSharedStacks(Inventory& left,Inventory& right) noexcept
{
    for (auto& a:left.Entries)
        for (auto& b:right.Entries)
        {
            if (a.Count<=0) break;
            if (b.Count<=0 || !a.CanBeMerged(b)) continue;
            const auto count=std::min(a.Count,b.Count);
            a.Count-=count;
            b.Count-=count;
        }
}
inline bool SharedStacksMatched(const Inventory& left,const Inventory& right) noexcept
{
    const auto empty=[](const auto& entry){return entry.Count==0;};
    return std::all_of(left.Entries.begin(),left.Entries.end(),empty) &&
           std::all_of(right.Entries.begin(),right.Entries.end(),empty);
}

// Confirm all original common stacks plus additions before any deletion.
// Compare split stacks and exact represented extra data, not base totals.
// This is an intermediate readback, not a transaction or permanent merge.
inline bool SharedCreditConfirmed(Inventory actual,Inventory credited) noexcept
{
    MatchSharedStacks(actual,credited);
    return SharedStacksMatched(actual,credited);
}

// Only used for a genuine conflict of known saved common inventories.
// Exact compatible counts are matched across split stacks. Append only
// the unmatched incoming count, not the sum of both saves. Local quest
// originals never become an additional common award.
inline bool MergeSavedInventory(Inventory& current,const Inventory& incoming) noexcept
{
    const auto comparable=[](const Inventory::Entry& e)
    {
        return e.IsQuestItem || (e.BaseId && e.Count>0 && e.HasUsableNameData() &&
            (e.ExtraEnchantId.ModId!=0xffffffffu || e.HasResolvedEnchantEffects()));
    };
    if (!std::all_of(current.Entries.begin(),current.Entries.end(),comparable) ||
        !std::all_of(incoming.Entries.begin(),incoming.Entries.end(),comparable)) return false;
    auto left=current;
    auto right=incoming;
    left.RemoveByFilter([](const auto& e){return e.IsQuestItem;});
    right.RemoveByFilter([](const auto& e){return e.IsQuestItem;});
    MatchSharedStacks(left,right);
    for (const auto& entry:right.Entries)
        if (entry.Count>0) ApplySharedContainerDelta(current,entry);
    return true;
}


// A disputed pending result can be retired without native mutation only
// when every comparable common stack is already present in the actual
// native inventory. Extra local items and protected originals stay local.
inline bool PendingInventoryCovered(Inventory current,Inventory pending) noexcept
{
    const auto comparable=[](const Inventory::Entry& e)
    {
        return e.IsQuestItem||(e.BaseId&&e.Count>0&&e.HasUsableNameData()&&
            (e.ExtraEnchantId.ModId!=0xffffffffu||e.HasResolvedEnchantEffects()));
    };
    if(!std::all_of(current.Entries.begin(),current.Entries.end(),comparable)||
       !std::all_of(pending.Entries.begin(),pending.Entries.end(),comparable))return false;
    current.RemoveByFilter([](const auto& e){return e.IsQuestItem;});
    pending.RemoveByFilter([](const auto& e){return e.IsQuestItem;});
    MatchSharedStacks(current,pending);
    return std::all_of(pending.Entries.begin(),pending.Entries.end(),
        [](const auto& e){return e.Count==0;});
}

// Worn markers are not a second loot instance. Do not copy equipment state
// from a different saved corpse or change any other item property.
inline void NormalizeCorpseItems(Inventory& inventory) noexcept
{
    for (auto& entry:inventory.Entries) entry.ExtraWorn=entry.ExtraWornLeft=false;
}
inline bool MergeSavedCorpseInventory(Inventory& current,const Inventory& incoming) noexcept
{
    auto merged=current;
    auto candidate=incoming;
    NormalizeCorpseItems(merged);
    NormalizeCorpseItems(candidate);
    if (!MergeSavedInventory(merged,candidate)) return false;
    current=std::move(merged);
    return true;
}
