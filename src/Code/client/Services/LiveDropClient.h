#pragma once
#include <Structs/LiveDropWire.h>
#include <Structs/Inventory.h>
struct TESObjectREFR;
struct World;
namespace LiveDropClient
{
// All identity is scoped to the current connection/world, not to an ESS.
LiveDropWire ObserveLocal(uint32_t handle,uint32_t base,uint32_t requested,Inventory::Entry& item) noexcept;
LiveDropWire DescribePickup(TESObjectREFR* ref) noexcept;
void ObservedPickup(uint64_t token,uint32_t count) noexcept;
bool Seen(uint64_t token) noexcept;
bool BindRemote(const LiveDropWire& wire,uint32_t handle,uint32_t base,uint32_t count,const Inventory::Entry& item) noexcept;
void ApplyRemaining(uint64_t token,uint32_t remaining) noexcept;
void ReceiveMotion(const LiveDropWire& wire) noexcept;
void Update(World& world) noexcept;
void Clear() noexcept;
}
