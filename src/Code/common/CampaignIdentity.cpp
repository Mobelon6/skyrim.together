#include "CampaignIdentity.h"
#include <cmath>
#include <charconv>
#include <fstream>
#include <algorithm>
#include <limits>
#include <random>
#include "QuestJournalDisk.h"

namespace CampaignIdentity
{
namespace
{
constexpr uint32_t Mask=(1u<<22)-1;
bool Part(float f,uint32_t limit,uint64_t& v)
{
    if (!std::isfinite(f)||f<0.f||f>static_cast<float>(limit)||std::floor(f)!=f) return false;
    v=static_cast<uint64_t>(f);return true;
}
bool Read64(const Fields& f,unsigned offset,uint64_t& out)
{
    uint64_t a{},b{},c{};
    if (!Part(f[offset],Mask,a)||!Part(f[offset+1],Mask,b)||!Part(f[offset+2],(1u<<20)-1,c)) return false;
    out=a|(b<<22)|(c<<44);return true;
}
void Write64(Fields& f,unsigned offset,uint64_t value)
{
    for(unsigned i=0;i<3;++i) f[offset+i]=static_cast<float>((value>>(22*i))&Mask);
}
bool SecretValid(std::string_view value)
{
    return value.size()==64 && std::all_of(value.begin(),value.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');});
}
bool ParseId(std::string_view text,uint64_t& value)
{
    const auto r=std::from_chars(text.data(),text.data()+text.size(),value);
    return r.ec==std::errc{} && r.ptr==text.data()+text.size() && value && text==std::to_string(value);
}
bool ReadEntry(std::istream& in,Credential& value)
{
    std::string id;
    return (in>>id>>value.Secret) && ParseId(id,value.Character) && SecretValid(value.Secret);
}
bool EqualSecret(std::string_view a,std::string_view b)
{
    if(a.size()!=64||b.size()!=64) return false;
    unsigned diff{};
    for(unsigned i=0;i<64;++i) diff|=static_cast<unsigned char>(a[i])^static_cast<unsigned char>(b[i]);
    return diff==0;
}
}
SaveState Decode(const Fields& f, Stamp& out)
{
    out={};
    if(std::all_of(f.begin(),f.end(),[](float x){return x==0.f;})) return SaveState::Empty;
    Stamp value;
    uint64_t low{},high{};
    if(f[11]!=1.f||!Read64(f,0,value.Campaign)||!Read64(f,3,value.Character)||
        !Part(f[6],Mask,low)||!Part(f[7],1023,high)||!Read64(f,8,value.Applied.Tag)||
        !value.Campaign||!value.Character||!value.Applied.Tag) return SaveState::Invalid;
    value.Applied.Revision=static_cast<uint32_t>(low|(high<<22));
    if(value.Applied.Revision==UINT32_MAX) return SaveState::Invalid;
    out=value;return SaveState::Valid;
}
std::optional<Fields> Encode(const Stamp& value)
{
    if(!value.Campaign||!value.Character||!value.Applied.Tag||value.Applied.Revision==UINT32_MAX) return {};
    Fields f{};
    Write64(f,0,value.Campaign);Write64(f,3,value.Character);
    f[6]=static_cast<float>(value.Applied.Revision&Mask);f[7]=static_cast<float>(value.Applied.Revision>>22);
    Write64(f,8,value.Applied.Tag);f[11]=1.f;
    return f;
}
bool Known(const CampaignJournal::Journal& journal,uint64_t campaign,const Stamp& stamp)
{
    const auto head=journal.At(stamp.Applied.Revision);
    return campaign && stamp.Campaign==campaign && stamp.Character && head && *head==stamp.Applied;
}
std::optional<Credential> ReadCredential(const std::filesystem::path& root)
{
    try
    {
        const auto path=root/"CharacterLink.txt";
        if(!std::filesystem::is_regular_file(path)||std::filesystem::file_size(path)>512) return {};
        std::ifstream in(path);
        Credential value;
        std::string extra;
        if(!ReadEntry(in,value)||in>>extra||in.bad()) return {};
        return value;
    }
    catch(...) {return {};}
}
bool ValidSecret(std::string_view secret){return SecretValid(secret);}
uint64_t RandomId()
{
    std::random_device random;
    for (unsigned attempt=0;attempt<16;++attempt)
    {
        const auto id=(uint64_t(random())<<32)|uint64_t(random());
        if (id) return id;
    }
    return 0;
}
std::string RandomSecret()
{
    std::random_device random;
    constexpr char hex[]="0123456789abcdef";
    std::string value;
    for (unsigned i=0;i<32;++i)
    {
        const unsigned v=random()&255u;
        value+=hex[v>>4];value+=hex[v&15u];
    }
    return value;
}
std::optional<std::string> InstallationSecret(const std::filesystem::path& root)
{
    try
    {
        if (!root.is_absolute()) return {};
        const auto dir=root/"identity";
        std::string value;
        if (QuestJournalDisk::Read(dir,1,1,value))
            return SecretValid(value)?std::optional<std::string>{value}:std::nullopt;
        if (std::filesystem::exists(dir/"1")) return {};
        value=RandomSecret();
        if (!QuestJournalDisk::Store(dir,1,1,value)) return {};
        return value;
    }
    catch (...) {return {};}
}
bool Admission::LoadAutomatic(const std::filesystem::path& root,uint64_t campaign,bool newCampaign)
{
    m_credentials.clear();m_active.clear();
    try
    {
        if (!campaign||!root.is_absolute()) return false;
        const auto dir=root/std::to_string(campaign)/"participants";
        if (!std::filesystem::exists(dir)) return newCampaign;
        if (!std::filesystem::is_directory(dir)) return false;
        std::map<uint64_t,std::string> next;
        for (const auto& entry:std::filesystem::directory_iterator(dir))
        {
            uint64_t id{};
            const auto name=entry.path().filename().string();
            std::string secret;
            if (!entry.is_directory()||!ParseId(name,id)||next.size()>=2||
                !QuestJournalDisk::Read(dir,id,1,secret)||!SecretValid(secret)) return false;
            for (const auto& other:next) if (EqualSecret(other.second,secret)) return false;
            next.emplace(id,std::move(secret));
        }
        if (next.empty()&&!newCampaign) return false;
        m_credentials=std::move(next);return true;
    }
    catch (...) {return false;}
}
std::optional<uint64_t> Admission::FindSecret(std::string_view secret) const
{
    if (!SecretValid(secret)) return {};
    for (const auto& [id,key]:m_credentials) if (EqualSecret(key,secret)) return id;
    return {};
}
std::optional<uint64_t> Admission::RegisterAutomatic(const std::filesystem::path& root,uint64_t campaign,std::string_view secret)
{
    try
    {
        if (!campaign||!root.is_absolute()||!SecretValid(secret)) return {};
        if (const auto known=FindSecret(secret)) return known;
        if (m_credentials.size()>=2) return {};
        const auto dir=root/std::to_string(campaign)/"participants";
        for (unsigned attempt=0;attempt<16;++attempt)
        {
            const auto id=RandomId();
            if (!id||m_credentials.contains(id)||std::filesystem::exists(dir/std::to_string(id))) continue;
            if (!QuestJournalDisk::Store(dir,id,1,secret)) return {};
            m_credentials.emplace(id,secret);
            return id;
        }
    }
    catch (...) {}
    return {};
}
bool Admission::Load(const std::filesystem::path& root)
{
    m_credentials.clear();m_active.clear();
    try
    {
        const auto path=root/"Participants.txt";
        if(!std::filesystem::is_regular_file(path)||std::filesystem::file_size(path)>8192) return false;
        std::ifstream in(path);
        std::map<uint64_t,std::string> next;
        for(;;)
        {
            in>>std::ws;
            if(in.eof()) break;
            Credential c;
            if(!ReadEntry(in,c)||next.size()>=32||next.contains(c.Character)) return false;
            for(const auto& entry:next) if(EqualSecret(entry.second,c.Secret)) return false;
            next.emplace(c.Character,std::move(c.Secret));
        }
        if(in.bad()||next.empty()) return false;
        m_credentials=std::move(next);return true;
    }
    catch(...) {return false;}
}
bool Admission::Claim(uint32_t connection,const Credential& c)
{
    if(!connection) return false;
    const auto entry=m_credentials.find(c.Character);
    if(entry==m_credentials.end()||!EqualSecret(entry->second,c.Secret)) return false;
    for(const auto& [who,character]:m_active)
        if((who==connection&&character!=c.Character)||(who!=connection&&character==c.Character)) return false;
    m_active.insert_or_assign(connection,c.Character);return true;
}
bool Admission::ClaimLive(uint32_t connection,const Credential& c)
{
    if (!connection||!c.Character||!SecretValid(c.Secret)) return false;
    if (m_credentials.contains(c.Character)) return Claim(connection,c);
    if (m_credentials.size()>=2||m_active.contains(connection)||FindSecret(c.Secret)) return false;
    m_credentials.emplace(c.Character,c.Secret);
    if (Claim(connection,c)) return true;
    m_credentials.erase(c.Character);
    return false;
}
void Admission::Release(uint32_t connection){m_active.erase(connection);}
}
