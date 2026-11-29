#pragma once
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <bit>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace HomeStewardArrival
{
inline constexpr uint32_t Operation=15;
using Clock=std::chrono::steady_clock;
inline constexpr auto Freshness=std::chrono::seconds(5);
struct Cycle
{
    bool Known{},Away{};
    uint8_t Present{},Returned{},Pending{};
    uint64_t Number{};
    double Left{},Elapsed{},Last{};
    // First observation of both outside is not proof of a shared departure.
    uint8_t Observe(uint8_t present,double now) noexcept
    {
        if(present>3||!std::isfinite(now)||now<0)return 0;
        if(!Known||now<Last)
        {*this={};Known=true;Present=present;Last=now;return 0;}
        Last=now;
        if(!present&&Present)
        {
            if(Number==UINT64_MAX){*this={};return 0;}
            ++Number;Away=true;Returned=Pending=0;Left=now;Elapsed=0;
        }
        if(present&&Away){Away=false;Elapsed=now-Left;}
        const uint8_t entered=Number?static_cast<uint8_t>(present&~Present&~Returned):0;
        Returned|=entered;Pending|=entered;Present=present;return entered;
    }
};
// One admitted return in the existing construction journal. No furniture
// identities: the original script selects and builds the furniture itself.
struct Step
{
    uint32_t Sequence{},Plot{},DaysBits{},Rooms{};
    uint64_t Character{};
    bool operator==(const Step&)const=default;
    float Days()const noexcept{return std::bit_cast<float>(DaysBits);}
    bool Valid()const noexcept
    {return Sequence&&Sequence<=INT32_MAX&&Plot&&Plot<=0xFFFFFFu&&Character&&Rooms&&Rooms<4096&&
        std::isfinite(Days())&&Days()>=0.f;}
    std::string Id()const{return "home-steward-"+std::to_string(Sequence);}
    std::string Encode()const{return std::to_string(Sequence)+" "+std::to_string(Plot)+" "+
        std::to_string(DaysBits)+" "+std::to_string(Rooms)+" "+std::to_string(Character);}
};
inline std::optional<Step> Decode(std::string_view raw)
{
    Step s;std::string extra;std::istringstream in{std::string(raw)};
    if(!(in>>s.Sequence>>s.Plot>>s.DaysBits>>s.Rooms>>s.Character)||in>>extra||
        !s.Valid()||s.Encode()!=raw)return {};
    return s;
}
struct Peer
{
    uint64_t Character{},Connection{};
    bool operator==(const Peer&)const=default;
};
struct Sample
{
    bool Seen{},Known{};
    uint64_t SaveEpoch{},LocationEpoch{};
    uint32_t Plot{};
    Clock::time_point At{};
};
struct Cohort
{
    std::array<Peer,2> Members{};
    std::array<Sample,2> Reports{};
    std::array<Cycle,3> Plots{};
    Clock::time_point Last{};
    void Reset() noexcept {Reports={};Plots={};}
    void Report(unsigned index,Sample sample,Clock::time_point now) noexcept
    {
        if(index>=2)return;
        for(const auto& r:Reports)
            if(r.Seen&&(now<r.At||now-r.At>Freshness)){Reset();break;}
        if(!sample.Known||(Reports[index].Seen&&Reports[index].SaveEpoch!=sample.SaveEpoch))Reset();
        Reports[index]=sample;Last=now;
    }
    bool Ready(const std::array<uint64_t,2>& locations,Clock::time_point now)const noexcept
    {
        for(unsigned i=0;i<2;++i)
        {
            const auto& r=Reports[i];
            if(!r.Seen||!r.Known||!r.SaveEpoch||r.LocationEpoch!=locations[i]||
                now<r.At||now-r.At>Freshness)return false;
        }
        return true;
    }
    std::array<uint8_t,3> Observe(const std::array<uint32_t,3>& ids,double days) noexcept
    {
        std::array<uint8_t,3> result{};
        for(unsigned i=0;i<3;++i)
        {
            uint8_t present=0;
            for(unsigned p=0;p<2;++p)if(Reports[p].Plot==ids[i])present|=uint8_t(1u<<p);
            result[i]=Plots[i].Observe(present,days);
        }
        return result;
    }
};
}
