#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
struct TESObjectREFR;
namespace LiveDropHistory { struct Snapshot; }
namespace LiveDropMotion { struct Sample; }
namespace LiveDropEss { struct Original; }
namespace CampaignIdentity { struct Stamp; }
namespace CampaignCheckpoint { struct Record; }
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
bool RecordRemote(uint64_t token,uint32_t handle,uint32_t count) noexcept;
bool Seen(uint64_t token) noexcept;
void ApplyPickup(uint64_t token,uint32_t remaining) noexcept;
std::string CapturePlacement(TESObjectREFR& ref, const LiveDropMotion::Sample* release = nullptr) noexcept;
uint32_t SpawnProjection(const LiveDropHistory::Snapshot&) noexcept;
bool ReadSettledMotion(const LiveDropHistory::Snapshot&, LiveDropMotion::Sample&) noexcept;
void ReceiveSnapshot(uint64_t token,std::string_view payload,uint64_t locationEpoch) noexcept;
void UpdateRecovery(uint64_t locationEpoch,
    const std::function<bool(const LiveDropHistory::Snapshot&)>& reposition = {}) noexcept;
void ForgetSettledPosition(uint64_t token) noexcept;
void ForgetPendingProjections() noexcept;
bool InspectEssOriginal(uint64_t token,TESObjectREFR&,LiveDropEss::Original&) noexcept;
std::vector<LiveDropEss::Original> CaptureEssOriginals() noexcept;
void StoreEssOriginals(const std::filesystem::path&,const CampaignCheckpoint::Record&,
    std::vector<LiveDropEss::Original>) noexcept;
bool PrepareLoadedOriginals(const std::filesystem::path&,const CampaignIdentity::Stamp&,std::string_view digest) noexcept;
struct OriginalProof {uint64_t Token{};uint32_t Base{};};
std::optional<OriginalProof> PendingOriginalProof() noexcept;
void MarkOriginalProofSent(uint64_t token) noexcept;
// Reconnect retains live handles. Loading an exact ESS must resolve each original again.
std::vector<uint64_t> KnownTokens();
std::vector<uint64_t> KnownOriginalTokens();
void Forget() noexcept;
}
