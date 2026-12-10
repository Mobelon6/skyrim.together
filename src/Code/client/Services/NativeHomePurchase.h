#pragma once
#include <cstdint>
#include <atomic>
#include <optional>
#include <vector>
namespace CityHouseBinding { enum class PieceState:uint8_t; enum class TrophyState:uint8_t; enum class ResidentState:uint8_t; enum class BuildState:uint8_t; }

struct TESObjectREFR;
struct Actor;
namespace NativeHomePurchase
{
bool IsConstructionStation(const TESObjectREFR*) noexcept;
// Native RentRoomScript's actual Bed property, not an inn/actor catalog.
TESObjectREFR* RentalBed(Actor*) noexcept;
TESObjectREFR* RentalLinkedStorage(TESObjectREFR*) noexcept;
// Exact native hidden recipe holders only, not ordinary house storage.
bool IsConstructionHoldingContainer(const TESObjectREFR*) noexcept;
// The original BYOHMaterialLog inventory item is the persisted balance.
uint32_t LumberForm() noexcept;
bool IsLumberForm(uint32_t form) noexcept;
std::optional<uint32_t> ReadLumber() noexcept;
bool ApplyLumber(uint32_t count) noexcept;
void LumberChanged() noexcept;
bool LumberSynchronized() noexcept;
bool SkipMirroredStarter(uint32_t item,int32_t count) noexcept;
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
// A verified native room order is the RoomDoneFlags transition 1 -> 2.
// 3 means the native game already completed that room; never downgrade it.
struct StewardOrder {uint32_t Plot{};uint16_t Room{};};
std::optional<StewardOrder> DescribeStewardOrder(uint32_t flag) noexcept;
enum class StewardState:uint8_t {Unknown,Ready,Ordered};
StewardState ReadStewardOrder(uint32_t plot,uint16_t room) noexcept;
bool ApplyStewardOrder(uint32_t plot,uint16_t room) noexcept;
void ObservedStewardOrder(uint32_t flag,bool completed=false) noexcept;
CityHouseBinding::PieceState ReadStewardCompletion(uint32_t plot,uint16_t room) noexcept;
bool ApplyStewardCompletion(uint32_t plot,uint16_t room) noexcept;
// Actual installed EnableRoomFurniture effect, never a guessed furniture
// list or a synthetic elapsed-time grant.
struct StewardPiece {uint32_t Plot{},Token{};uint16_t Room{},Index{};};
bool ShareEnabled() noexcept;
CityHouseBinding::PieceState ReadStewardPiece(const StewardPiece&) noexcept;
bool ApplyStewardPiece(const StewardPiece&) noexcept;
void ObservedStewardPiece(const StewardPiece&) noexcept;
// The original trophy base is the identity. Never send a temporary FF
// object reference from another ESS or replay an inventory recipe.
struct Trophy {uint32_t Base{},Token{};};
CityHouseBinding::TrophyState ReadTrophy(const Trophy&) noexcept;
bool ApplyTrophy(const Trophy&) noexcept;
void ObservedTrophy(const Trophy&) noexcept;
// Inspect only the current attached native estate cell on entry or
// explicit peer state request. Never force-load distant interiors.
uint32_t TrophyRecoveryCell() noexcept;
std::vector<Trophy> ReadSavedTrophies(uint32_t cell) noexcept;
struct ResidentPurchase {uint32_t Plot{};uint16_t Kind{},Value{};uint32_t Actor{};}; // Actor only for live bard dismissal
ResidentPurchase ResidentChargeContext() noexcept;
CityHouseBinding::ResidentState ReadResident(const ResidentPurchase&) noexcept;
bool ApplyResident(const ResidentPurchase&) noexcept;
void ObservedResidentResult(const ResidentPurchase&) noexcept;
// Native plot-specific HouseStewards alias and bHaveSteward are the
// authoritative pair. Dismissal identifies the actual former steward.
struct StewardChange {uint32_t Plot{},Actor{};uint16_t Action{};};
CityHouseBinding::ResidentState ReadStewardChange(const StewardChange&) noexcept;
bool ApplyStewardChange(const StewardChange&) noexcept;
void ObservedStewardChange(const StewardChange&) noexcept;
// Canonical recipe and its real native list position, not a crafted item
// grant or a list of world objects to be copied indiscriminately.
struct BuildPiece {uint32_t Plot{},Token{};uint16_t Slot{},Index{};};
bool ConfirmBuiltPiece(const BuildPiece&) noexcept;
CityHouseBinding::BuildState ReadBuildPiece(const BuildPiece&,bool recovery=false) noexcept;
bool DispatchBuildPiece(const BuildPiece&,bool recovery=false) noexcept;
bool FinishBuildPiece(const BuildPiece&,bool completion) noexcept;
void ObservedBuildPiece(const BuildPiece&) noexcept;
// One read of present, confirmed native estate results on pair/world
// recovery. No history, recipe catalog or saved network state.
enum class BuildFactKind:uint8_t {Built,Ordered,Furnished,Completed};
struct BuildFact {BuildFactKind Kind;BuildPiece Piece;};
std::vector<BuildFact> ReadSavedBuildFacts(uint32_t plot) noexcept;
}
