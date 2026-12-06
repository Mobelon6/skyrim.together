#pragma once
#include <cstdint>
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <optional>
#include <QuestRunMember.h>

namespace QuestPhysicalStage
{
// Observe calls from a real quest fragment; no form/quest catalogue.
// Player movement takes precedence over geometry in the same stage so a
// mandatory shared travel scene is still executed natively by both.
enum class Effect : uint8_t { None, Geometry, PlayerTravel };
enum class Disposition : uint8_t { Shared, Physical, Unconfirmed };
struct Observation
{
    uint32_t Remaining{};
    bool Geometry{},Travel{};
    void Seen(Effect effect)
    {
        Geometry|=effect==Effect::Geometry;
        Travel|=effect==Effect::PlayerTravel;
    }
    void Done(){if(Remaining) --Remaining;}
    Disposition Classify() const
    {
        if (Remaining) return Disposition::Unconfirmed;
        return Geometry&&!Travel ? Disposition::Physical : Disposition::Shared;
    }
};
inline constexpr std::string_view LocalProgressKind = "quest-local-progress-v1";
inline constexpr std::string_view LocalAttainmentKind = "quest-local-stage-v1";
inline bool IsProgress(std::string_view kind)
{return kind=="quest-progress-v1"||kind==LocalProgressKind;}

struct Stage
{
    std::set<uint64_t> Participants;
    bool RequiresBoth{};
};
using Stages=std::map<uint16_t,Stage>;
using Records=std::map<std::pair<std::string,uint32_t>,Stages>;
template<class Operations>
std::optional<Records> Read(const Operations& ops)
{
    Records records;
    for(const auto& op:ops)
    {
        const bool localProgress=op.Kind==LocalProgressKind;
        const bool localAttainment=op.Kind==LocalAttainmentKind;
        if(!localProgress&&!localAttainment&&op.Kind!="quest-physical-stage-v1") continue;
        std::istringstream row(op.Payload);
        std::string key,extra;
        uint32_t run{},stage{};
        uint64_t who{};
        if(!(row>>key>>run)||key.empty()||key.size()>3072||!run) return {};
        if(localProgress)
        {
            uint32_t status{},type{};
            std::string targets;
            std::optional<uint32_t> instance;
            if(!(row>>status>>stage>>type>>who)||status!=0||type>UINT8_MAX||
                !QuestRunMember::ReadTail(row,targets,instance)||targets.size()>2048||
                key.ends_with('~')!=!targets.empty()) return {};
            if(!targets.empty()) key+=targets;
        }
        else if(!(row>>stage>>who)||row>>extra) return {};
        if(stage>UINT16_MAX||!who) return {};
        auto& barrier=records[{key,run}][static_cast<uint16_t>(stage)];
        barrier.Participants.insert(who);
        barrier.RequiresBoth|=localProgress||localAttainment;
    }
    return records;
}
inline bool Any(const Records& r,const std::string& key,uint32_t run)
{return r.contains({key,run});}
inline const Stage* Find(const Records& r,const std::string& key,uint32_t run,uint16_t stage)
{
    const auto it=r.find({key,run});
    if(it==r.end()) return nullptr;
    const auto s=it->second.find(stage);
    return s==it->second.end()?nullptr:&s->second;
}
// Guard a fresh stage with the actual preceding native stage bits. This
// is not a request to execute historical stages. Unknown/ambiguous barriers
// must retain the existing recovery path. Bound the direct packet size.
template<class Sequence,class Output>
bool DirectTail(const Records& records,const std::string& key,uint32_t run,
    const Sequence& prior,const std::set<uint64_t>& participants,Output& required)
{
    required.clear();
    const auto found=records.find({key,run});
    if (found==records.end()) return true;
    if (run!=1||participants.size()!=2||prior.empty()||prior.size()>255) return false;
    for (const auto& [stage,barrier]:found->second)
    {
        if (std::find(prior.begin(),prior.end(),stage)==prior.end()) return false;
        if (barrier.RequiresBoth)
            for (auto who:participants)
                if (!barrier.Participants.contains(who)) return false;
    }
    required.assign(prior.begin(),prior.end());
    return true;
}
inline std::string Payload(const std::string& key,uint32_t run,uint16_t stage,uint64_t who)
{return key+" "+std::to_string(run)+" "+std::to_string(stage)+" "+std::to_string(who);}
inline bool Blocks(const Stage* barrier,uint64_t character,bool reached,bool pending)
{
    return barrier&&(!reached||pending||(barrier->RequiresBoth&&
        (barrier->Participants.size()<2||!barrier->Participants.contains(character))));
}
}
