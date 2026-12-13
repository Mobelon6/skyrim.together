#pragma once
#include <cstdint>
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
// Synchronous scope only. The native Goodbye must be allowed to finish
// even though STR normally suppresses responses from a player clone.
struct DialogueScope
{
    inline static thread_local uint32_t Speaker{};
    uint32_t previous=Speaker;
    explicit DialogueScope(uint32_t form) noexcept {Speaker=form;}
    ~DialogueScope(){Speaker=previous;}
};
void PrepareDialogue(TESObjectREFR*) noexcept;
uint32_t PeerFaction() noexcept;
bool IsTradeOption(uint32_t quest,uint32_t info) noexcept;
void QueueDialogueTrade(uint32_t handle,uint32_t form) noexcept;
bool TryActivate(TESObjectREFR* peer) noexcept;
bool BlockAdd(const TESObjectREFR* to,const TESObjectREFR* from) noexcept;
bool InterceptRemove(TESObjectREFR* from,TESObjectREFR* to,TESBoundObject*,int32_t,ExtraDataList*) noexcept;
}
