#pragma once
#include <cstdint>

namespace NativeHomePurchase
{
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
}
