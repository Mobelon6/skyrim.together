#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Structs/Inventory.h>
#include <optional>

struct WaitingForAssignmentComponent
{
    uint32_t Cookie;
    bool Cancelled{false};
    std::optional<Inventory> CorpseInventoryAtRequest;
};
