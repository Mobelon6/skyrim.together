#pragma once
struct TESObjectREFR;
struct World;

namespace NativeTrade
{
// These two placed refs are local per ESS. Display is only projection;
// actual unclaimed contributions are in Escrow, never a shared world chest.
TESObjectREFR* Escrow() noexcept;
TESObjectREFR* Display() noexcept;
bool IsServiceContainer(const TESObjectREFR*) noexcept;
enum class ReturnResult { NotReady, Complete, Incomplete };
ReturnResult ReturnEscrow(World&) noexcept;
void RequestIdleRecovery() noexcept;
void RecoverIdleEscrow(World&) noexcept;
}
