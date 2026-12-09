#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <type_traits>
#include <vector>

// The optional SKSE adapter and client exchange only bounded local FormID
// records. No session GameId, pointers, operation history or native ABI data.
namespace STMCoSave
{
using Bytes=std::vector<uint8_t>;
inline constexpr uint32_t MaxRecord=1024u*1024u;
inline constexpr uint32_t MaxEntries=8192,MaxEffects=128,MaxName=1024;
inline constexpr uint32_t Vendor=1u,Conflict=2u,ExactCycle=4u,Restored=8u,Corpse=16u;
// A confirmed solo addition or withdrawal unrelated to the pending
// property permits only the existing saved merge. Prior conflicts are sticky.
inline constexpr uint32_t AfterLocalMutation(uint32_t flags,bool mergeSafe) noexcept
{return (flags|Restored|(mergeSafe?0u:Conflict))&~ExactCycle;}
enum ItemFlags : uint32_t { ChargePresent=1, DynamicEnchant=2, Weapon=4, RemoveUnequip=8 };
struct Header {uint32_t Form,Cell,Count,Flags;};
struct Item
{
    uint32_t Base,Enchant,Poison;
    int32_t Count;
    float Charge,Health;
    uint32_t PoisonCount,EnchantCharge;
    int32_t Soul;
    uint32_t Flags,Effects,NameBytes;
};
struct Effect {uint32_t Form;float Magnitude,RawCost;int32_t Area,Duration;};
static_assert(sizeof(Header)==16 && sizeof(Item)==48 && sizeof(Effect)==20);
inline bool StaticForm(uint32_t form) noexcept {return form && form<0xff000000u;}
struct DropBinding
{
    uint64_t Token;
    uint32_t Form,Base,Cell,Count;
    uint32_t Target=0xffffffffu; // optional confirmed unapplied pickup remainder
    uint32_t Reserved{};
};
static_assert(sizeof(DropBinding)==32);
inline constexpr uint32_t NoDropTarget=0xffffffffu;
inline bool ValidDrop(const DropBinding& d) noexcept
{return d.Token&&d.Form>=0xff000000u&&StaticForm(d.Base)&&StaticForm(d.Cell)&&d.Count&&d.Count<=32767&&!d.Reserved&&
    (d.Target==NoDropTarget||d.Target<d.Count);}
template<class Resolver> bool RemapDrop(DropBinding& d,Resolver resolve) noexcept
{
    if(!ValidDrop(d))return false;
    auto copy=d;
    if(!resolve(d.Form,copy.Form)||!resolve(d.Base,copy.Base)||!resolve(d.Cell,copy.Cell)||
        !ValidDrop(copy))return false;
    d=copy;return true;
}
template<class T> bool Read(const Bytes& bytes,size_t& pos,T& value) noexcept
{
    static_assert(std::is_trivially_copyable_v<T>);
    if(pos>bytes.size()||sizeof(T)>bytes.size()-pos)return false;
    std::memcpy(&value,bytes.data()+pos,sizeof(T));pos+=sizeof(T);return true;
}
template<class T> void Append(Bytes& bytes,const T& value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    const auto* p=reinterpret_cast<const uint8_t*>(&value);
    bytes.insert(bytes.end(),p,p+sizeof(T));
}
template<class T> void Replace(Bytes& bytes,size_t pos,const T& value) noexcept
{std::memcpy(bytes.data()+pos,&value,sizeof(T));}

// Called on a record already validated and published by the bridge, under
// its lock. Check the actual base forms, not enchantments, effects or names.
// Unknown/malformed layout or any matching base remains conservative.
inline bool PendingExcludesBase(const Bytes& bytes,uint32_t base) noexcept
{
    if(!StaticForm(base))return false;
    size_t pos=0;Header h{};
    if(!Read(bytes,pos,h)||h.Count>MaxEntries||(h.Flags&Corpse))return false;
    for(uint32_t i=0;i<h.Count;++i)
    {
        Item item{};
        if(!Read(bytes,pos,item)||item.Base==base||
            item.Effects>MaxEffects||item.NameBytes>MaxName)return false;
        const size_t skip=size_t(item.Effects)*sizeof(Effect)+item.NameBytes;
        if(skip>bytes.size()-pos)return false;
        pos+=skip;
    }
    return pos==bytes.size();
}

// Validate the entire record before it can enter native application. The
// resolver is SKSE ResolveFormId on load, or identity for local validation.
// A missing plugin/invalid reference rejects the whole snapshot, never a
// truncated inventory that could be mistaken for an authoritative empty one.
template<class Resolver> bool Remap(Bytes& bytes,Resolver resolve) noexcept
{
    if(bytes.size()>MaxRecord)return false;
    size_t pos=0;Header h{};
    auto form=[&](uint32_t& f)
    {
        if(!StaticForm(f))return false;
        uint32_t out{};
        if(!resolve(f,out)||!StaticForm(out))return false;
        f=out;return true;
    };
    if(!Read(bytes,pos,h)||h.Count>MaxEntries||(h.Flags&~(Vendor|Conflict|ExactCycle|Restored|Corpse))||
       !form(h.Form)||!form(h.Cell))return false;
    Replace(bytes,0,h);
    // Optional corpse identity: selected leveled base, or zero for an
    // ordinary placed actor. Old container records retain their layout.
    if(h.Flags&Corpse)
    {
        if(h.Flags&Vendor)return false;
        const auto offset=pos;uint32_t pick{};
        if(!Read(bytes,pos,pick)||(pick&&!form(pick)))return false;
        Replace(bytes,offset,pick);
    }
    for(uint32_t i=0;i<h.Count;++i)
    {
        const auto start=pos;Item item{};
        if(!Read(bytes,pos,item)||!form(item.Base)||item.Count<=0||
           !std::isfinite(item.Charge)||item.Charge<0||!std::isfinite(item.Health)||item.Health<0||
           item.EnchantCharge>65535||item.Soul<0||item.Soul>5||
           (item.Flags&~15u)||item.Effects>MaxEffects||item.NameBytes>MaxName)return false;
        if(item.Flags&DynamicEnchant)
        {if(item.Enchant||!item.Effects)return false;}
        else if(item.Enchant&&!form(item.Enchant))return false;
        if(item.Poison&&!form(item.Poison))return false;
        Replace(bytes,start,item);
        for(uint32_t j=0;j<item.Effects;++j)
        {
            const auto offset=pos;Effect e{};
            if(!Read(bytes,pos,e)||!form(e.Form)||!std::isfinite(e.Magnitude)||!std::isfinite(e.RawCost))return false;
            Replace(bytes,offset,e);
        }
        if(item.NameBytes>bytes.size()-pos)return false;
        if(item.NameBytes&&std::memchr(bytes.data()+pos,0,item.NameBytes))return false;
        pos+=item.NameBytes;
    }
    return pos==bytes.size();
}
inline bool Valid(Bytes& bytes) noexcept
{return Remap(bytes,[](uint32_t in,uint32_t& out){out=in;return true;});}
}
