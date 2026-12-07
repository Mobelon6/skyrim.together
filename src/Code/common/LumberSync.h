#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <limits>

// Current two-player session only; no persisted resource history.
namespace LumberSync
{
inline constexpr uint32_t Logs=0x300E;
inline constexpr int64_t Max=std::numeric_limits<int32_t>::max();
inline constexpr uint16_t Unknown=0,Known=1,Add=1,Spend=2;
constexpr uint32_t Clamp(int64_t count) noexcept
{return static_cast<uint32_t>(std::clamp(count,int64_t{0},Max));}
struct Report
{
    uint32_t Player{},Ticket{},Sequence{};
    std::optional<uint32_t> Count;
};
struct Pool
{
    std::array<Report,2> Members{};
    std::optional<uint32_t> Balance;
    bool Live{};
    void SetMembers(uint32_t a,uint32_t b) noexcept
    {
        if (a>b) std::swap(a,b);
        if (Members[0].Player==a&&Members[1].Player==b) return;
        *this={};Members[0].Player=a;Members[1].Player=b;
    }
    Report* Find(uint32_t player) noexcept
    {for (auto& m:Members) if (m.Player==player&&player) return &m;return nullptr;}
    bool BothKnown() const noexcept
    {return Members[0].Count.has_value()&&Members[1].Count.has_value();}
    bool Observe(uint32_t player,uint32_t ticket,std::optional<uint32_t> count) noexcept
    {
        auto* m=Find(player);
        if (!m||!ticket||(count&&*count>Max)) return false;
        if (m->Ticket==ticket&&m->Count) return true;
        m->Ticket=ticket;m->Sequence=0;m->Count=count;
        if (count&&(!Balance||!Live))
            Balance=Balance?std::max(*Balance,*count):*count;
        return true;
    }
    bool Ready() const noexcept
    {return Balance.has_value()&&Members[0].Ticket&&Members[1].Ticket;}
    bool Change(uint32_t player,uint32_t ticket,uint32_t sequence,uint16_t kind,uint32_t amount) noexcept
    {
        auto* m=Find(player);
        if (!Ready()||!m||m->Ticket!=ticket||!m->Count||!sequence||!amount||amount>Max||
            (kind!=Add&&kind!=Spend)) return false;
        if (sequence<=m->Sequence) return true;
        if (m->Sequence==UINT32_MAX||sequence!=m->Sequence+1) return false;
        const auto delta=kind==Add?int64_t(amount):-int64_t(amount);
        *Balance=Clamp(int64_t(*Balance)+delta);
        m->Sequence=sequence;
        // A live change against incomplete initial stock cannot prove
        // freshness of the other participant's unobserved saved stock.
        Live=Live||BothKnown();
        return true;
    }
};
constexpr uint32_t Target(uint32_t balance,int64_t pending,int64_t inFlight) noexcept
{return Clamp(int64_t(balance)+pending+inFlight);}
}
