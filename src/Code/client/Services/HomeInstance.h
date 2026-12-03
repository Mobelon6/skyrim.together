#pragma once
#include <cstdint>
struct World;
struct TESObjectCELL;
namespace HomeInstance
{
// Called on the game thread before discovery encodes the current cell.
void Prepare(World&,TESObjectCELL*) noexcept;
bool Encode(uint32_t local,uint32_t& mod,uint32_t& base) noexcept;
bool Tagged(uint32_t mod) noexcept;
bool Foreign(uint32_t mod) noexcept;
uint32_t Decode(uint32_t mod,uint32_t base) noexcept;
bool PrivateCell(uint32_t local) noexcept;
bool ProjectionForm(uint32_t local) noexcept;
bool ManagedCell(uint32_t local) noexcept;
bool SharedEstateInterior(uint32_t local) noexcept;
void ResetAfterLoad() noexcept;
}
