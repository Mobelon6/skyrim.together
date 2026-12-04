#pragma once

#include "CampaignCheckpoint.h"
#include "LiveDropHistory.h"
#include "LiveDropRegistry.h"
#include <set>

namespace LiveDropEss
{
struct Original
{
    uint64_t Token{};
    uint32_t Form{}, Count{};
    TradeProperties::FormKey Base;
    LiveDropHistory::Placement Ground;

    std::string Encode() const
    {
        return std::to_string(Token)+" "+std::to_string(Form)+" "+std::to_string(Count)+" "+Base.Encode()+" "+Ground.Encode();
    }
};

inline std::optional<Original> Decode(std::string_view row)
{
    std::array<std::string_view,4> fields;
    for (auto& field:fields)
    {
        const auto end=row.find(' ');
        if (end==row.npos) return {};
        field=row.substr(0,end);
        row.remove_prefix(end+1);
    }
    Original item;
    const auto token=std::from_chars(fields[0].data(),fields[0].data()+fields[0].size(),item.Token);
    auto base=TradeProperties::DecodeForm(fields[3]);
    auto ground=LiveDropHistory::DecodePlacement(row);
    if (token.ec!=std::errc{} || token.ptr!=fields[0].data()+fields[0].size() || !item.Token ||
        fields[0]!=std::to_string(item.Token) || !TradeProperties::Number(fields[1],item.Form) || item.Form<=0xff000000 ||
        !TradeProperties::Number(fields[2],item.Count) || !item.Count || item.Count>9999 ||
        !base || !base->Valid() || !ground) return {};
    item.Base=std::move(*base);
    item.Ground=std::move(*ground);
    return item;
}

inline bool Matches(const Original& expected,const Original& observed)
{
    return expected.Token==observed.Token && expected.Form==observed.Form && expected.Count==observed.Count &&
        expected.Base.Plugin==observed.Base.Plugin && expected.Base.Local==observed.Base.Local &&
        expected.Ground.Cell.Plugin==observed.Ground.Cell.Plugin && expected.Ground.Cell.Local==observed.Ground.Cell.Local &&
        expected.Ground.Variant==observed.Ground.Variant && !HomePlacement::Different(expected.Ground.Pose,observed.Ground.Pose);
}

inline std::filesystem::path Directory(const std::filesystem::path& root,const CampaignIdentity::Stamp& save,std::string_view digest)
{
    return root/std::to_string(save.Campaign)/"drop-originals"/std::string(digest);
}

inline std::string Prefix(const CampaignIdentity::Stamp& save)
{
    return "drop-ess-v1 "+std::to_string(save.Applied.Revision)+" "+std::to_string(save.Applied.Tag)+" ";
}

inline bool Store(const std::filesystem::path& root,const CampaignCheckpoint::Record& save,const std::vector<Original>& originals)
{
    if (originals.empty()) return true;
    if (!root.is_absolute() || !save.Valid() || originals.size()>LiveDropRegistry::MaxRecoveryTokens) return false;
    std::set<uint32_t> forms;
    std::vector<std::string> parts(1);
    uint64_t previous{};
    for (const auto& item:originals)
    {
        const auto row=item.Encode();
        if (item.Token<=previous || !forms.insert(item.Form).second || !Decode(row)) return false;
        previous=item.Token;
        if (parts.back().size()+1+row.size()>4096) parts.emplace_back();
        if (!parts.back().empty()) parts.back()+='\t';
        parts.back()+=row;
    }
    const auto path=Directory(root,save.Save,save.Digest);
    for (uint32_t i=0;i<parts.size();++i)
        if (!QuestJournalDisk::Store(path,save.Save.Character,i+2,parts[i])) return false;
    // Publish the manifest last. An interrupted write cannot appear to cover an ESS.
    return QuestJournalDisk::Store(path,save.Save.Character,1,Prefix(save.Save)+std::to_string(parts.size()));
}

inline std::vector<Original> Read(const std::filesystem::path& root,const CampaignIdentity::Stamp& save,std::string_view digest)
{
    if (!root.is_absolute() || !CampaignIdentity::Encode(save) || !CampaignCheckpoint::DigestValid(digest)) return {};
    const auto path=Directory(root,save,digest);
    std::string row;
    const auto prefix=Prefix(save);
    uint32_t parts{};
    if (!QuestJournalDisk::Read(path,save.Character,1,row) || !row.starts_with(prefix) ||
        !TradeProperties::Number(std::string_view(row).substr(prefix.size()),parts) ||
        !parts || parts>LiveDropRegistry::MaxRecoveryTokens) return {};
    std::vector<Original> result;
    std::set<uint32_t> forms;
    for (uint32_t i=0;i<parts;++i)
    {
        if (!QuestJournalDisk::Read(path,save.Character,i+2,row)) return {};
        auto part=std::string_view(row);
        for (;;)
        {
            const auto sep=part.find('\t');
            auto item=Decode(part.substr(0,sep));
            if (!item || (!result.empty() && item->Token<=result.back().Token) || !forms.insert(item->Form).second ||
                result.size()==LiveDropRegistry::MaxRecoveryTokens) return {};
            result.push_back(std::move(*item));
            if (sep==part.npos) break;
            part.remove_prefix(sep+1);
        }
    }
    return result;
}
}
