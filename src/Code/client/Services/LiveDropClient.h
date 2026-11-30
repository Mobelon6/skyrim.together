#pragma once
#include <cstdint>
#include <vector>
struct TESObjectREFR;
namespace LiveDropClient
{
// Both hooks observe actual native results; never defer the native action.
uint64_t RecordLocal(uint32_t handle,uint32_t count) noexcept;
uint64_t TokenFor(const TESObjectREFR*) noexcept;
void ObservedPickup(uint64_t token,uint32_t count) noexcept;
void RecordRemote(uint64_t token,uint32_t handle,uint32_t count) noexcept;
bool Seen(uint64_t token) noexcept;
void ApplyPickup(uint64_t token,uint32_t remaining) noexcept;
// Same-world reconnect only: do not carry FF handles across an ESS load.
std::vector<uint64_t> KnownTokens();
void Forget() noexcept;
}
