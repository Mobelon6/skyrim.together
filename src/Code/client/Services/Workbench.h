#pragma once
#include <cstdint>
#include <vector>
namespace HomeLumber {struct Exterior;}
namespace HomeSnapshot {struct Item;}
struct TESObjectREFR;
namespace Workbench
{
// Native FURN WorkBenchData, not a catalog of FormIDs or ordinary seats.
bool IsStandard(const TESObjectREFR*) noexcept;
// Main-thread recognition of the native Hearthfire construction script.
bool Construction(const TESObjectREFR*) noexcept;
// Native master quest updates the existing globals and visible log piles.
bool RefreshLumberCount() noexcept;
bool LumberBusy() noexcept;
// Reuse the native PlayerCharacter inventory guard. Only the original
// ConstructibleObjectMenu call stack can supply observed construction debits.
bool MaterialObserverReady() noexcept;
uint64_t MaterialObservationLease() noexcept;
void ObserveMaterialDebit(uint64_t lease,const std::vector<HomeSnapshot::Item>& items,
                          uint32_t logs,bool valid) noexcept;
void ObserveMaterialActivity(uint64_t lease) noexcept;
enum class MaterialRecovery {Waiting,Applied,Failed};
MaterialRecovery RecoverMaterials(const std::vector<HomeSnapshot::Item>&) noexcept;
// Native exterior effect and hidden recipe token, resolved from the original
// bound house scripts. Unknown is never treated as proof of completion.
enum class ExteriorState {Unknown, Missing, NeedsToken, Complete, Deferred};
ExteriorState ReadExterior(const HomeLumber::Exterior&) noexcept;
bool DispatchExterior(const HomeLumber::Exterior&) noexcept;
bool RestoreExteriorToken(const HomeLumber::Exterior&) noexcept;
void ObserveExterior(uint32_t plot,uint32_t token,uint32_t index,uint32_t marker,uint64_t epoch) noexcept;
bool DescribeStructure(HomeLumber::Exterior&) noexcept;
void ObserveStructure(uint32_t plot,uint32_t token,uint32_t part,uint32_t finish,uint32_t start,uint64_t epoch,bool layout) noexcept;
// Capture the actual lower native room/variant and the later master tail.
void ObserveInterior(uint32_t plot,uint32_t token,uint32_t part,uint32_t room,
    uint32_t variant,uint32_t index,uint32_t marker,uint64_t epoch,bool completed) noexcept;
bool FinishInteriorContext(const HomeLumber::Exterior&) noexcept;
bool DescribeTrophy(HomeLumber::Exterior&) noexcept;
void ObserveTrophy(uint32_t plot,uint32_t token,uint32_t part,uint32_t base,
    uint32_t marker,uint32_t idle,uint64_t epoch) noexcept;
bool DescribeRemodel(HomeLumber::Exterior&) noexcept;
void ObserveRemodel(uint32_t plot,uint32_t token,uint32_t part,uint32_t marker,uint64_t epoch) noexcept;
bool OrdinaryRoute(const TESObjectREFR*) noexcept;
bool Owns(const TESObjectREFR*) noexcept;
// Called only for a local, non-replayed ordinary activation.
bool Defer(TESObjectREFR*,uint8_t,bool) noexcept;
}
