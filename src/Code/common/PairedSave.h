#pragma once
#include <cstdint>
namespace PairedSave
{
enum Phase : uint8_t { Idle, Prepare, Write, Complete, Partial, Cancelled, QuickStart };
// The loopback host and server use the same wall clock. Reject stale or
// implausibly future tokens instead of poisoning the server sequence.
constexpr bool ValidQuickToken(uint64_t token,uint64_t last,uint64_t wall) noexcept
{return token>last&&token!=0&&token>= (wall>60000?wall-60000:0)&&
    (token<=wall||token-wall<=60000);}
// A selected live player is independent of admin, leader and address.
constexpr uint32_t QuickInitiator(uint32_t selected,uint32_t first,uint32_t second,bool firstLocal,bool secondLocal) noexcept
{
    if(!first||!second||first==second)return 0;
    if(selected)return selected==first||selected==second?selected:0;
    return firstLocal==secondLocal?0:firstLocal?first:second;
}
// One short retry per interval, only before any write was authorized.
inline void RetryPreparation(Phase result,bool skip,uint64_t now,uint64_t& next,bool& retried) noexcept
{
    if(result==Cancelled&&!skip&&!retried&&next>now+30000)
    {
        next=now+30000;
        retried=true;
    }
}
struct Round
{
    uint64_t Token{},Deadline{};
    uint32_t First{},Second{};
    Phase Stage{Idle};
    uint8_t Received{},Succeeded{};
    bool Quick{};
    bool Retry{};
    void Start(uint64_t token,uint32_t first,uint32_t second,uint64_t now,bool quick=false) noexcept
    { *this={token,now+5000,first,second,Prepare,0,0,quick}; }
    bool SameMembers(uint32_t first,uint32_t second) const noexcept
    {return (First==first&&Second==second)||(First==second&&Second==first);}
    Phase Reply(uint64_t token,uint32_t player,uint8_t phase,bool ok,uint64_t now) noexcept
    {
        if(!Token||Token!=token||phase!=Stage||now>=Deadline||
            (Stage!=Prepare&&Stage!=Write))return Idle;
        const uint8_t bit=player==First?1:player==Second?2:0;
        if(!bit||(Received&bit))return Idle;
        Received|=bit;if(ok)Succeeded|=bit;
        if(Stage==Prepare&&!ok)return Cancelled;
        if(Received!=3)return Idle;
        if(Stage==Write)return Succeeded==3?Complete:Partial;
        Stage=Write;Received=Succeeded=0;Deadline=now+30000;return Write;
    }
    Phase Expired(uint64_t now) const noexcept
    {return Token&&now>=Deadline?(Stage==Write?Partial:Cancelled):Idle;}
};
}
