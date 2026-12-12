#include "TESContainer.h"

// Use the same base entries as TESObjectREFR::GetInventory. The upstream
// wrapper called relocation 14529 with only "this", dropping the item argument.
int64_t TESContainer::GetItemCount(TESForm* apItem) const noexcept
{
    if (!apItem || (count && !entries)) return -1;
    int64_t total = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* entry = entries[i];
        if (!entry || !entry->form) continue;
        if (entry->form == apItem)
        {
            if (entry->count > INT32_MAX || total > INT32_MAX - entry->count) return -1;
            total += entry->count;
        }
    }
    return total;
}
