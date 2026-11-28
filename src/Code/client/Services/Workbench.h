#pragma once
#include <cstdint>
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
bool OrdinaryRoute(const TESObjectREFR*) noexcept;
bool Owns(const TESObjectREFR*) noexcept;
// Called only for a local, non-replayed ordinary activation.
bool Defer(TESObjectREFR*,uint8_t,bool) noexcept;
}
