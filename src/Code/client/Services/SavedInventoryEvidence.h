#pragma once
#include <cstdint>
#include <mutex>
#include <unordered_set>

// Native local FormIDs only, for the current loaded world. This is
// provenance, not another inventory store, a revision or a save ledger.
namespace SavedInventoryEvidence
{
inline std::mutex Mutex;
inline std::unordered_set<uint32_t> Loaded;
inline void Clear() noexcept {std::lock_guard lock(Mutex);Loaded.clear();}
inline void Remember(uint32_t form) noexcept
{
    if (!form || form>=0xff000000u) return;
    std::lock_guard lock(Mutex);Loaded.insert(form);
}
inline void Forget(uint32_t form) noexcept {std::lock_guard lock(Mutex);Loaded.erase(form);}
inline bool Known(uint32_t form) noexcept {std::lock_guard lock(Mutex);return Loaded.contains(form);}
}
