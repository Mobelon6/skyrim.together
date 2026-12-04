#pragma once
#include <cstdint>
#include <chrono>
#include <map>
#include <optional>
#include <vector>
#include "LiveDropMotion.h"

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
struct Scope
{
    Base Location{};
    bool Exterior{};
    bool operator==(const Scope&) const = default;
};
struct Stack
{
    uint64_t Creator{};
    Base Item{};
    uint32_t Remaining{};
    Scope Origin{};
    uint64_t Mover{};
    LiveDropMotion::Phase Phase{};
    std::chrono::steady_clock::time_point LastMotion{};
    uint32_t CreatorPlayer{};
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
    bool IsMoving(uint64_t token, std::chrono::steady_clock::time_point now) const noexcept
    {
        const auto it=m_stacks.find(token);
        return it!=m_stacks.end() && it->second.Mover && now-it->second.LastMotion<std::chrono::milliseconds(1500);
    }
    void ConfirmCreator(uint64_t token,uint64_t character,uint32_t player) noexcept
    {
        const auto it=m_stacks.find(token);
        if (it!=m_stacks.end() && it->second.Creator==character) it->second.CreatorPlayer=player;
    }
    uint32_t CreatorPlayer(uint64_t token) const noexcept
    {
        const auto it=m_stacks.find(token);
        return it==m_stacks.end()?0:it->second.CreatorPlayer;
    }
    std::optional<uint32_t> VerifyOriginal(uint64_t token,uint64_t character,Base item) const noexcept
    {
        const auto it=m_stacks.find(token);
        if (it==m_stacks.end() || it->second.Creator!=character || it->second.Item!=item) return {};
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
    bool Restore(uint64_t token,uint64_t creator,Base item,uint32_t count,Scope scope)
    {
        if (!token||!creator||!item.Form) return false;
        return m_stacks.emplace(token,Stack{creator,item,count,scope}).second;
    }
    bool Drop(uint64_t token,uint64_t creator,Base item,uint32_t count,Scope scope={})
    {
        return count && m_stacks.size()<65536 && Restore(token,creator,item,count,scope);
    }
    // At most one holder per reference. After release, another player can
    // take over immediately while the previous client's physics settles.
    bool Move(uint64_t token,uint64_t sender,Scope scope,LiveDropMotion::Phase phase,
              std::chrono::steady_clock::time_point now) noexcept
    {
        using namespace std::chrono_literals;
        using LiveDropMotion::Phase;
        const auto it=m_stacks.find(token);
        if (!sender || !scope.Location.Form || it==m_stacks.end() || !it->second.Remaining ||
            it->second.Origin!=scope || phase<Phase::Held || phase>Phase::Released) return false;
        auto& stack=it->second;
        const bool same=stack.Mover==sender;
        const bool recent=now-stack.LastMotion<1500ms;
        if (phase==Phase::Held)
        {
            if (!same && recent && stack.Phase==Phase::Held) return false;
        }
        else if (!same || !recent) return false;
        if (recent && now-stack.LastMotion<25ms && stack.Phase==phase) return false;
        stack.Mover=phase==Phase::Released?0:sender;
        stack.Phase=phase;
        stack.LastMotion=now;
        return true;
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
        // A retransmitted drop cannot recreate a consumed reference.
        return it->second.Remaining;
    }
};
}
