#pragma once
#include <cstdint>
#include <optional>
struct World;
struct TESObjectREFR;
namespace HomeStewardArrival {struct Step;}
namespace CityHomeClient
{
// Verified native HousePurchaseScript/quest readback; no world pointers
// retained by the VM observer. Unknown/partial state must not be replayed.
enum class Local:uint8_t { Unknown, Unowned, Owned, Partial };
Local ReadNative(uint32_t cell) noexcept;
bool FinishGuestDecor(uint32_t operation) noexcept;
bool DispatchNative(uint32_t cell) noexcept;
// Direct native TIF is preferred. The legacy known-effect fallback is only
// allowed if no VM dispatch was attempted, never after a rejected invocation.
enum class TifDispatch:uint8_t { Unavailable, Dispatched, Rejected };
TifDispatch TryTif(uint32_t operation) noexcept;
uint32_t RuntimeInfo(uint32_t operation) noexcept;
bool NativeReady() noexcept;
// Resolve the exact runtime INFO through its original plugin, never a fixed DLC slot.
uint32_t OperationForInfo(uint32_t info) noexcept;
uint32_t OperationForDialogue(uint32_t quest,uint32_t info,uint32_t target=0) noexcept;
uint32_t StewardOperation(uint32_t target,uint32_t room) noexcept;
uint32_t StewardPrice(uint32_t operation) noexcept;
// Original plot QUST local ID; zero outside, nullopt unknown.
std::optional<uint32_t> StewardLocation() noexcept;
// Main-thread admission of an actual visible container; no saved catalog.
bool EstateStorageCandidate(uint32_t plot,TESObjectREFR*) noexcept;
// Only the locally patched script exposes the save-persistent cursor.
std::optional<uint32_t> StewardRevision() noexcept;
TifDispatch DispatchSteward(const HomeStewardArrival::Step&) noexcept;
uint32_t PlotQuestId(uint32_t operation) noexcept;
bool ManagedPlotQuest(uint32_t quest) noexcept;
uint32_t PlotPrice(uint32_t operation) noexcept;
void PlotStageDone(uint32_t quest,uint16_t stage,uint64_t epoch) noexcept;
uint32_t ChargeContext() noexcept;
bool SkipCharge(uint32_t cell) noexcept;
void ObservedDebit(uint32_t cell,uint32_t amount,uint64_t epoch) noexcept;
bool DeferPurchase(uint32_t quest,uint32_t info,uint32_t target) noexcept;
// Bit 0: child room enabled, bit 1: alternative enabled.
std::optional<uint8_t> RoomMarkers(uint32_t cell) noexcept;
bool ReplayRoom(uint32_t cell,bool child) noexcept;
void ReconcileRooms(World& world);
void ObservedRoom(uint32_t cell,bool child,uint64_t epoch);
bool Busy() noexcept;
}
