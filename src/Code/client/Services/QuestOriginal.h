#pragma once
#include <cstdint>
struct TESObjectREFR;
struct TESBoundObject;
// Native protected inventory stack, not a base-form quest catalog.
bool HasNativeQuestStack(const TESObjectREFR*,const TESBoundObject*) noexcept;
// Native Skyrim inventory form types, not a list of quest objects. A
// protected alias may also be a door, actor or container; those retain STR's
// ordinary activation path. The Actor::PickUpObject hook proves actual pickup.
inline constexpr bool IsInventoryPickupFormType(uint8_t type) noexcept
{
    switch (type)
    {
    case 23: // Scroll
    case 26: // Armor
    case 27: // Book
    case 30: // Ingredient
    case 32: // Misc
    case 41: // Weapon
    case 42: // Ammo
    case 45: // Key
    case 46: // Alchemy
    case 52: // Soul gem
        return true;
    default:
        return false;
    }
}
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
