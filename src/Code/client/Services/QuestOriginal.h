#pragma once
#include <cstdint>
struct TESObjectREFR;
struct QuestOriginal
{
    uint32_t Quest{},Reference{},Item{},Alias{},Instance{};
    uint16_t Stage{};
    explicit operator bool() const noexcept {return Quest&&Reference&&Item;}
};
// Only a currently assigned native protected reference of a visible,
// non-repeatable quest. No name or base-form-only matching.
QuestOriginal DescribeQuestOriginal(TESObjectREFR*) noexcept;

// Native PickupObject can call both Actor and REFR AddInventoryItem.
// Suppress only the nested publication for the same owner/item, never
// suppress the native mutation or unrelated fragment inventory changes.
inline thread_local uint32_t g_originalPickupOwner{},g_originalPickupItem{};
struct OriginalPickupScope
{
    uint32_t Owner,Item;
    OriginalPickupScope(uint32_t owner,uint32_t item) noexcept
        :Owner(g_originalPickupOwner),Item(g_originalPickupItem)
    {g_originalPickupOwner=owner;g_originalPickupItem=item;}
    ~OriginalPickupScope(){g_originalPickupOwner=Owner;g_originalPickupItem=Item;}
};
inline bool IsNestedOriginalPickup(uint32_t owner,uint32_t item) noexcept
{return owner&&item&&g_originalPickupOwner==owner&&g_originalPickupItem==item;}
