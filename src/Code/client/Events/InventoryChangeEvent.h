#pragma once

#include <Structs/Inventory.h>
#include <Structs/LiveDropWire.h>
#include <ExtraData/ExtraDataList.h>

/**
 * @brief Dispatched when the contents of an object or actor inventory changes locally.
 *
 * The event has a Drop member variable, since dropped items need to be handled differently.
 */
struct InventoryChangeEvent
{
    InventoryChangeEvent(const uint32_t aFormId, Inventory::Entry arItem)
        : FormId(aFormId)
        , Item(std::move(arItem))
    {
    }

    InventoryChangeEvent(const uint32_t aFormId, Inventory::Entry arItem, bool aDrop)
        : FormId(aFormId)
        , Item(std::move(arItem))
        , Drop(aDrop)
    {
    }

    InventoryChangeEvent(const uint32_t aFormId, Inventory::Entry arItem, bool aDrop, bool aUpdateClients)
        : FormId(aFormId)
        , Item(std::move(arItem))
        , Drop(aDrop)
        , UpdateClients(aUpdateClients)
    {
    }

    uint32_t FormId{};
    Inventory::Entry Item{};
    LiveDropWire Ground{};
    bool Drop = false;
    bool UpdateClients = true;
    // The item moved to or from the local player, e.g. looting or pickpocketing an actor owned by someone else
    bool IsPlayerTransfer = false;
    bool NativeVendorStock = false; // actual barter target at native mutation, not at event delivery
};

// Native interaction has returned; inspect readiness on the game thread.
struct NativeContainerObservedEvent { uint32_t FormId{}; bool Generated{}; };
