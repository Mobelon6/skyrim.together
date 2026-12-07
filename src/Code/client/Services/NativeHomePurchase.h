#pragma once
#include <cstdint>
#include <atomic>
#include <optional>

namespace NativeHomePurchase
{
// Actual loaded-world state, NOT the runner's network task generation:
// a disconnect invalidates queued network work while an accepted Papyrus
// fragment can continue in the same ESS. Clear only on a real world load.
inline std::atomic<uint64_t> PendingWaivers{};
inline void ClearWorld() noexcept {PendingWaivers.store(0,std::memory_order_release);}
enum class State:uint8_t { Unknown, Unowned, Owned };
uint32_t ChargeContext() noexcept;
// Runtime INFO identity, resolved from the actual HearthFires plugin slot.
bool IsFurniture(uint32_t operation) noexcept;
bool IsPlotQuest(uint32_t quest) noexcept;
State Read(uint32_t cell) noexcept;
bool Replay(uint32_t cell) noexcept;
// Only the exact native purchase stack for a shared, accepted replay can
// waive the receiver's payment. No other RemoveItem or purchase is gated.
bool Waive(uint32_t cell) noexcept;
void FinishReplay(uint32_t cell) noexcept;
void ObservedDebit(uint32_t cell) noexcept;
std::optional<uint8_t> ReadRoom(uint32_t cell) noexcept;
bool ReplayRoom(uint32_t cell,uint16_t choice) noexcept;
void ObservedRoom(uint32_t cell,uint16_t choice) noexcept;
}
