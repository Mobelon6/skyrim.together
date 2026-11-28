#pragma once
#include "HomeCityPurchase.h"
#include <limits>

// One hidden native material; use the existing campaign journal, not a
// separate inventory or per-estate balance. Plot starter credits are derived
// from the actual purchase receipt. Other mutations are signed deltas.
namespace HomeLumber
{
inline constexpr uint32_t Operation=13;
struct Change
{
    uint64_t Character{};
    uint32_t Sequence{};
    int32_t Delta{};
    uint64_t Lease{};
    bool operator==(const Change&)const=default;
    std::string Id()const
    {return "home-lumber-"+std::to_string(Character)+"-"+std::to_string(Sequence);}
    std::string Encode()const
    {return std::to_string(Character)+" "+std::to_string(Sequence)+" "+std::to_string(Delta)+" "+std::to_string(Lease);}
};
inline bool Valid(const Change& c)
{return c.Character&&c.Sequence&&c.Delta&&c.Delta!=INT32_MIN&&(c.Delta>0?!c.Lease:c.Lease!=0);}
inline std::optional<Change> Decode(std::string_view raw)
{
    Change c;std::string extra;std::istringstream in{std::string(raw)};
    if(!(in>>c.Character>>c.Sequence>>c.Delta>>c.Lease)||in>>extra||!Valid(c)||c.Encode()!=raw)return {};
    return c;
}
struct State
{
    uint32_t Revision{},Count{},Plots{};
    std::map<uint64_t,Change> Last;
    bool Has(const Change& c)const
    {
        const auto it=Last.find(c.Character);
        return it!=Last.end()&&it->second==c;
    }
    uint32_t Next(uint64_t author)const
    {
        const auto it=Last.find(author);
        if(it==Last.end())return 1;
        return it->second.Sequence==UINT32_MAX?0:it->second.Sequence+1;
    }
};
inline bool Apply(State& s,const Change& c,uint32_t revision)
{
    if(!Valid(c)||!s.Plots||c.Sequence!=s.Next(c.Character)||revision<=s.Revision)return false;
    const auto count=int64_t(s.Count)+c.Delta;
    if(count<0||count>INT32_MAX)return false;
    s.Count=static_cast<uint32_t>(count);s.Revision=revision;s.Last[c.Character]=c;
    return true;
}
inline std::optional<State> Read(const CampaignJournal::Journal& j)
{
    if(!j.Ready())return {};
    State s;std::map<uint32_t,HomeCityPurchase::State> plots;
    uint32_t revision=0;
    for(const auto& row:j.Operations())
    {
        ++revision;
        if(row.Kind=="home-city-purchase-v1")
        {
            const auto c=HomeCityPurchase::Decode(row.Payload);
            if(!c||row.Id!="home-city-"+std::to_string(revision))return {};
            const auto* op=HomeCityPurchase::Find(c->Cell);
            if(!op||!op->EstateQuest)continue;
            if(!HomeCityPurchase::Apply(plots[c->Cell],*c,revision))return {};
            if(c->Op==HomeCityPurchase::Action::Confirm)
            {
                if(s.Count>INT32_MAX-HomeCityPurchase::InitialPlotLogs)return {};
                s.Count+=HomeCityPurchase::InitialPlotLogs;++s.Plots;s.Revision=revision;
            }
        }
        else if(row.Kind=="home-lumber-v1")
        {
            const auto c=Decode(row.Payload);
            if(!c||row.Id!=c->Id()||!Apply(s,*c,revision))return {};
        }
    }
    return s;
}
inline bool Recorded(const CampaignJournal::Journal& j,const Change& c)
{
    const auto* row=j.Find(c.Id());
    return row&&row->Kind=="home-lumber-v1"&&row->Payload==c.Encode();
}
inline bool Publish(CampaignJournal::Journal& j,const Change& c)
{
    if(!Valid(c))return false;
    if(const auto* row=j.Find(c.Id()))return row->Kind=="home-lumber-v1"&&row->Payload==c.Encode();
    auto s=Read(j);const auto head=j.Current();
    if(!s||head.Revision==UINT32_MAX||!Apply(*s,c,head.Revision+1))return false;
    return j.Append(head,{c.Id(),"home-lumber-v1",c.Encode()})==CampaignJournal::Result::Committed;
}
}
