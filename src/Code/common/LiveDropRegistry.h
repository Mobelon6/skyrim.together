#pragma once
#include <cstdint>
#include <map>
#include <optional>

// Live, ordinary dropped references: no disk IO, no wallet or journal gate.
// Token refers to one native drop, not to an item type or a player's inventory.
// The caller has already checked actor ownership and campaign admission.
namespace LiveDropRegistry
{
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
    bool Drop(uint64_t token,uint64_t creator,Base item,uint32_t count)
    {
        if (!token||!creator||!item.Form||!count||m_stacks.size()>=65536) return false;
        return m_stacks.emplace(token,Stack{creator,item,count}).second;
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
