#pragma once
#include <Structs/Inventory.h>
#include <algorithm>
#include <cmath>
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
// A normal assignment or catch-up can have been in flight before
// native reset was observed. Only the response to the actual reset
// request can acknowledge or reject that reset.
inline constexpr bool IsNativeResetReply(bool sent,bool resetReply,bool inventoryOnly) noexcept
{
    return sent&&resetReply&&!inventoryOnly;
}
inline constexpr bool NativeResetAccepted(uint32_t oldGeneration,uint32_t received,
    bool senderFirst,bool knownInventory) noexcept
{
    // A newer snapshot from a competing reset is not acknowledgement
    // of our own candidate. Preserve the disputed native inventory.
    return knownInventory&&senderFirst&&oldGeneration&&
        oldGeneration<std::numeric_limits<uint32_t>::max()&&received==oldGeneration+1;
}

// Identical representation rules for shared snapshots, live changes
// and saved candidates. Signed quantity is checked by the caller.
inline bool ComparableSharedItem(const Inventory::Entry& entry,bool corpse=false) noexcept
{
    return entry.BaseId && entry.BaseId.ModId!=0xffffffffu &&
        entry.HasUsableNameData() && (corpse||!entry.IsWorn()) &&
        std::isfinite(entry.ExtraCharge) && entry.ExtraCharge>=0.f &&
        std::isfinite(entry.ExtraHealth) && entry.ExtraHealth>=0.f &&
        entry.ExtraSoulLevel>=0 && entry.ExtraSoulLevel<=5 &&
        (!entry.ExtraPoisonId || entry.ExtraPoisonId.ModId!=0xffffffffu) &&
        (entry.ExtraEnchantId.ModId!=0xffffffffu || entry.HasResolvedEnchantEffects()) &&
        std::all_of(entry.EnchantData.Effects.begin(),entry.EnchantData.Effects.end(),[](const auto& effect){
            return effect.EffectId && effect.EffectId.ModId!=0xffffffffu &&
                std::isfinite(effect.Magnitude) && std::isfinite(effect.RawCost);
        });
}
// A read is not a known shared stock when a common row cannot be
// represented. A known empty snapshot (zero rows) is still valid. Local
// quest originals are excluded by the native shared mutation path.
inline bool KnownSharedStock(const Inventory& inventory) noexcept
{
    return std::all_of(inventory.Entries.begin(),inventory.Entries.end(),[](const auto& entry){
        return entry.IsQuestItem || (entry.Count>0 && ComparableSharedItem(entry));
    });
}

// Worn flags describe equipment, not another corpse loot identity.
// Validate without copying or changing the incoming snapshot.
inline bool KnownCorpseStock(const Inventory& inventory,bool nativeReady=true) noexcept
{
    return nativeReady&&std::all_of(inventory.Entries.begin(),inventory.Entries.end(),[](const auto& entry){
        return entry.IsQuestItem || (entry.Count>0 && ComparableSharedItem(entry,true));
    });
}

// Only the shared remainder; never a veto or player-inventory correction.
inline int32_t ApplySharedContainerDelta(Inventory& inventory,const Inventory::Entry& item) noexcept
{
    if (!item.Count || item.Count==std::numeric_limits<int32_t>::min() ||
        item.IsQuestItem || !ComparableSharedItem(item)) return 0;
    return inventory.AddOrRemoveEntry(item);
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
    if (!KnownSharedStock(current) || !KnownSharedStock(incoming)) return false;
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
    if(!KnownSharedStock(current)||!KnownSharedStock(pending))return false;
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
