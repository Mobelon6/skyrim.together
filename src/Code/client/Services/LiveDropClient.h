#pragma once
#include <cstdint>
#include <vector>
struct TESObjectREFR;
namespace LiveDropClient
{
// Both hooks observe actual native results; never defer the native action.
uint64_t RecordLocal(uint32_t handle,uint32_t count) noexcept;
struct Observation
{
    int32_t Count{};
    uint64_t Token{};
    bool Drop{};
};
// The native drop may create the reference before (or after) the enclosing
// RemoveItem updates inventory counts. A matching physical stack is evidence
// independent of that timing. Never infer a ground stack from a request alone.
Observation ObserveLocal(uint32_t handle,uint32_t base,int32_t requested,int64_t debit) noexcept;
// Read-only evidence of a real reference, not an assertion based on the
// requested count, a server message or a nonzero handle.
struct StackCheck
{
    enum class State {Unavailable, WrongBase, WrongCount, Match};
    State Result{State::Unavailable};
    uint32_t ActualBase{},ActualCount{};
};
StackCheck InspectStack(uint32_t handle,uint32_t expectedBase,uint32_t expectedCount) noexcept;
uint64_t TokenFor(const TESObjectREFR*) noexcept;
TESObjectREFR* Reference(uint64_t token) noexcept;
void ObservedPickup(uint64_t token,uint32_t count) noexcept;
void RecordRemote(uint64_t token,uint32_t handle,uint32_t count) noexcept;
bool Seen(uint64_t token) noexcept;
void ApplyPickup(uint64_t token,uint32_t remaining) noexcept;
void RetryPickups() noexcept;
// Same-world reconnect only: do not carry FF handles across an ESS load.
std::vector<uint64_t> KnownTokens();
void Forget() noexcept;
}
