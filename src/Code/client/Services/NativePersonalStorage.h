#pragma once
#include <optional>
#include <cstdint>
struct TESObjectREFR;

namespace NativePersonalStorage
{
// The common reference stays an ordinary shared container. Only the local
// ESS FormList controls redirection to one native non-respawning inventory.
TESObjectREFR* Storage() noexcept;
std::optional<bool> Assigned(TESObjectREFR*) noexcept;
bool SetAssigned(TESObjectREFR*,bool assigned) noexcept;
bool TryActivate(TESObjectREFR*) noexcept;
// The visible reference from which the current native menu was opened.
TESObjectREFR* MenuPoint() noexcept;
void UpdateHud() noexcept;
uint32_t HudMode() noexcept;
}
