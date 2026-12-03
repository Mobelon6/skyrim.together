#pragma once
#include "CampaignJournal.h"
#include <charconv>
#include <string>
#include <string_view>
#include <optional>
#include <algorithm>

// Opaque server-authenticated evidence of one accepted ordinary quest row.
// Not a second authority, a durable ACK or an instruction to run scripts.
namespace QuestRecoveryWitness
{
inline constexpr size_t Limit=800;
inline constexpr std::string_view Prefix="quest-recover ";
inline bool HexDigest(std::string_view value)
{
    return value.size()==64&&std::all_of(value.begin(),value.end(),[](char ch){
        return (ch>='0'&&ch<='9')||(ch>='a'&&ch<='f');});
}
struct Receipt
{
    uint64_t Campaign{};
    uint32_t Ordinal{};
    std::string Prior,Signature,Payload;
    std::string Body() const
    {
        return std::to_string(Campaign)+" "+std::to_string(Ordinal)+" "+Prior+" "+Payload;
    }
    std::string Encode() const
    {
        return std::string(Prefix)+Signature+" "+Body();
    }
    uint64_t Stream() const
    {
        if(!HexDigest(Signature)) return 0;
        uint64_t result{};
        const auto parsed=std::from_chars(Signature.data(),Signature.data()+16,result,16);
        return parsed.ec==std::errc{}?result:0;
    }
};
template<class T> bool Number(std::string_view s,T& value)
{
    if(s.empty()) return false;
    const auto result=std::from_chars(s.data(),s.data()+s.size(),value);
    return result.ec==std::errc{}&&result.ptr==s.data()+s.size()&&std::to_string(value)==s;
}
inline std::optional<Receipt> Decode(std::string_view value)
{
    if(value.size()>Limit||!value.starts_with(Prefix)||value.find_first_of("\r\n")!=value.npos) return {};
    value.remove_prefix(Prefix.size());
    auto token=[&](){
        const auto n=value.find(' ');
        if(n==value.npos) return std::string_view{};
        const auto first=value.substr(0,n);value.remove_prefix(n+1);return first;
    };
    Receipt r;
    r.Signature=token();
    if(!HexDigest(r.Signature)||!r.Stream()||!Number(token(),r.Campaign)||!r.Campaign||
        !Number(token(),r.Ordinal)||!r.Ordinal||r.Ordinal==UINT32_MAX) return {};
    r.Prior=token();
    if(!HexDigest(r.Prior)||value.empty()) return {};
    r.Payload=value;
    return r;
}
// Checkpoint rows describe local saves, not gameplay decisions. They may be
// appended on reconnect before the other participant returns a lost row.
// Estate door poses and ordinary ground stack observations can still be pending on disk.
// Other gameplay operations are included, in order; IDs/revisions are storage
// coordinates and may change when a proven missing row is appended again.
template<class Digest>
std::string Advance(std::string prior,const CampaignJournal::Operation& op,Digest digest)
{
    if(op.Kind=="save-checkpoint-v1"||op.Kind=="estate-door-v1"||op.Kind=="live-drop-v1") return prior;
    return digest(prior+std::to_string(op.Kind.size())+":"+op.Kind+
        std::to_string(op.Payload.size())+":"+op.Payload);
}
inline bool Recorded(const CampaignJournal::Journal& journal,const Receipt& r)
{
    for(const auto& op:journal.Operations())
        if(op.Kind=="quest-progress-v1"&&op.Payload==r.Payload) return true;
    return false;
}
enum class Decision { Append,AlreadyRecorded,Conflict };
inline Decision Classify(const CampaignJournal::Journal& journal,const Receipt& r,std::string_view prior)
{
    if(!journal.Ready()) return Decision::Conflict;
    if(Recorded(journal,r)) return Decision::AlreadyRecorded;
    return prior==r.Prior?Decision::Append:Decision::Conflict;
}
}
