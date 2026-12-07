#pragma once
struct TESObjectREFR;
struct World;
struct TESBoundObject;
struct ExtraDataList;
struct NotifyTrade;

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
void Update(World&) noexcept;
void OnMessage(const NotifyTrade&) noexcept;
bool TryActivate(TESObjectREFR* peer) noexcept;
bool BlockAdd(const TESObjectREFR* to,const TESObjectREFR* from) noexcept;
bool InterceptRemove(TESObjectREFR* from,TESObjectREFR* to,TESBoundObject*,int32_t,ExtraDataList*) noexcept;
}
