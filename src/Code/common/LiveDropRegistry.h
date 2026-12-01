#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

// Live, ordinary dropped references: no disk IO, no wallet or journal gate.
// Token refers to one native drop, not to an item type or a player's inventory.
// The caller has already checked actor ownership and campaign admission.
namespace LiveDropRegistry
{
inline constexpr uint32_t MaxRecoveryTokens=256;
struct Status
{
    uint64_t Token{};
    uint32_t Remaining{};
    bool operator==(const Status&) const = default;
};
struct Base
{
    uint32_t Mod{},Form{};
    bool operator==(const Base&) const = default;
};
struct Stack
{
    uint64_t Creator{};
    Base Item{};
    uint32_t Remaining{};
};
class State
{
    std::map<uint64_t,Stack> m_stacks;
public:
    std::optional<uint32_t> Remaining(uint64_t token) const noexcept
    {
        const auto it=m_stacks.find(token);
        if (it==m_stacks.end()) return {};
        return it->second.Remaining;
    }
    std::vector<Status> Reconcile(const std::vector<uint64_t>& tokens) const
    {
        std::vector<Status> result;
        if (tokens.size()>MaxRecoveryTokens) return result;
        result.reserve(tokens.size());
        for (const auto token:tokens)
            if (const auto remaining=Remaining(token))
                result.push_back({token,*remaining});
        // Unknown does not mean consumed (e.g. after a server restart).
        return result;
    }
    bool Drop(uint64_t token,uint64_t creator,Base item,uint32_t count)
    {
        if (!token||!creator||!item.Form||!count||m_stacks.size()>=65536) return false;
        return m_stacks.emplace(token,Stack{creator,item,count}).second;
    }
    struct Claim {uint32_t Accepted{},Remaining{};};
    // Ordinary pickup has already executed natively. Limit only the known
    // stack; an unknown token after restart is not proof of duplication.
    std::optional<Claim> ClaimPickup(uint64_t token,Base item,uint32_t count)
    {
        const auto it=m_stacks.find(token);
        if (!token||it==m_stacks.end()||it->second.Item!=item||!count) return {};
        const auto accepted=count<it->second.Remaining?count:it->second.Remaining;
        it->second.Remaining-=accepted;
        return Claim{accepted,it->second.Remaining};
    }
    std::optional<uint32_t> PickUp(uint64_t token,Base item,uint32_t count)
    {
        const auto it=m_stacks.find(token);
        if (!token||it==m_stacks.end()||it->second.Item!=item||!count||count>it->second.Remaining) return {};
        it->second.Remaining-=count;
        // Keep the zero-count tombstone until server restart: a retransmitted
        // drop cannot recreate a consumed reference.
        return it->second.Remaining;
    }
};
}
