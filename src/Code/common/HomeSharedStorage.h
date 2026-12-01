#pragma once
#include "HomeCityPurchase.h"
#include "HomeSnapshot.h"
#include "HomeEstateCatalog.h"

// Reuse the campaign trade receipts; a shared account is keyed by the
// original property and original reference, never by a character/instance.
namespace HomeSharedStorage
{
struct Address
{
    uint32_t Cell{};
    TradeProperties::FormKey Ref;
    std::string Encode()const{return "home/shared/"+std::to_string(Cell)+"/"+Ref.Encode();}
};
inline std::optional<Address> Decode(std::string_view value)
{
    constexpr std::string_view prefix="home/shared/";
    if(!value.starts_with(prefix))return {};
    const auto rest=value.substr(prefix.size());const auto sep=rest.find('/');
    Address a;
    if(sep==std::string_view::npos||!TradeProperties::Number(rest.substr(0,sep),a.Cell))return {};
    const auto* house=HomeCityPurchase::Find(a.Cell);
    auto key=TradeProperties::DecodeForm(rest.substr(sep+1));
    if(!house||house->Parent||!key||!key->Valid())return {};
    a.Ref=*key;
    return a.Encode()==value?std::optional<Address>{a}:std::nullopt;
}
// City account IDs remain unchanged; an estate uses its purchase ID
// for the entire house/basement, never a runtime plugin slot.
inline const HomeEstateCatalog::Estate* Estate(const Address& a,const HomeEstateCatalog::Catalog& catalog)
{
    const auto* plot=HomeCityPurchase::Find(a.Cell);
    if(!plot||!plot->EstateQuest)return nullptr;
    const auto it=catalog.Estates.find(HomeCityPurchase::Key(a.Cell));
    return it==catalog.Estates.end()?nullptr:&it->second;
}
inline const HomeEstateCatalog::StorageBinding* Binding(const Address& a,const HomeEstateCatalog::Catalog& catalog)
{
    const auto* estate=Estate(a,catalog);
    if(!estate)return nullptr;
    const auto it=estate->Storage.find(a.Ref.Encode());
    return it==estate->Storage.end()?nullptr:&it->second;
}
// Only the original estate interiors are eligible for catalog-free
// admission. The actual container must be verified by the game client.
inline const HomeCityPurchase::House* NativeEstate(const TradeProperties::FormKey& room)
{
    return room.Plugin=="hearthfires.esm"?HomeCityPurchase::PlotByQuest(HomeCityPurchase::PlotByInteriorCell(room.Local)):nullptr;
}
inline std::optional<Address> FromRoom(const TradeProperties::FormKey& room,const TradeProperties::FormKey& ref,
                                      const HomeEstateCatalog::Catalog* catalog,const TradeProperties::FormKey* base=nullptr)
{
    if(!room.Valid()||!ref.Valid()||ref.Plugin=="skyrimcoophomeinstances.esp")return {};
    if(room.Plugin=="skyrim.esm")
        if(const auto* house=HomeCityPurchase::Find(room.Local);house&&!house->Parent&&!house->EstateQuest)
            return Address{house->Cell,ref};
    // Honor existing S bindings when present. An unlisted ref in a known
    // original interior can be discovered on activation, without an S file.
    if(catalog)
        for(const auto& entry:catalog->Estates)
        {
            const auto& estate=entry.second;
            const auto it=estate.Storage.find(ref.Encode());
            if(it==estate.Storage.end())continue;
            const auto* plot=HomeCityPurchase::FromKey(estate.Quest);
            if(!plot||!plot->EstateQuest||it->second.Room!=room.Encode()||
                (base&&it->second.Base!=base->Encode()))return {};
            if(const auto* original=NativeEstate(room);original&&original!=plot)return {};
            return Address{plot->Cell,ref};
        }
    if(const auto* plot=NativeEstate(room))return Address{plot->Cell,ref};
    return {};
}
// Common original estate routing shares the ownership and legacy exclusion
// of its storage accounts, without requiring a container reference.
inline bool NativeEstateRoute(const CampaignJournal::Journal& j,uint32_t cell)
{
    const auto* house=HomeCityPurchase::Find(cell);
    if(!house||house->Parent||!house->EstateQuest)return false;
    const auto state=HomeCityPurchase::Read(j,cell);
    if(!state||state->Status!=HomeCityPurchase::Phase::Purchased)return false;
    const auto legacy=HomeRegistry::Read(j);
    if(!legacy)return false;
    const auto& catalog=HomeEstateCatalog::Host();
    const auto* estate=catalog?Estate(Address{cell,{}},*catalog):nullptr;
    for(const auto& old:*legacy)
        if(NativeEstate(old.Root)==house||(estate&&estate->Rooms.count(old.Root.Encode())))return false;
    return true;
}
inline bool Owned(const CampaignJournal::Journal& j,const Address& a)
{
    const auto* house=HomeCityPurchase::Find(a.Cell);
    if(!house||house->Parent||!a.Ref.Valid())return false;
    return house->EstateQuest?NativeEstateRoute(j,a.Cell):HomeCityPurchase::NativeContainerRoute(j,a.Cell);
}
inline std::optional<HomeSnapshot::Ref> Validate(const Address& a,std::string_view bytes)
{
    auto s=HomeSnapshot::Decode(bytes);
    if(!s||s->Omitted||!s->Legacy.empty()||!s->ResidentKeys.empty()||s->Refs.size()!=1)return {};
    const auto& r=s->Refs.front();
    if(r.Key.Encode()!=a.Ref.Encode()||r.Type!=28||r.Inventory!=1||r.Flags||r.LockState||r.LockLevel)return {};
    return r;
}
// An immutable baseline is visible only after its complete marker.
// Keep reading old v1 single-record baselines byte-for-byte.
inline bool MarkerKind(std::string_view kind)
{return kind=="home-shared-stock-v1"||kind=="home-shared-stock-v2"||kind=="home-shared-stock-v3";}
inline std::string PartId(uint32_t first,uint32_t index)
{return "home-stock-part-"+std::to_string(first)+"-"+std::to_string(index);}
inline std::string Manifest(uint32_t first,uint64_t digest,uint32_t count,size_t size)
{return std::to_string(first)+" "+std::to_string(digest)+" "+std::to_string(count)+" "+std::to_string(size);}
inline std::optional<HomeSnapshot::Ref> Read(const CampaignJournal::Journal& j,const Address& a,size_t before=SIZE_MAX,TradeProperties::FormKey* nativeRoom=nullptr)
{
    if(nativeRoom)*nativeRoom={};
    if(!j.Ready())return {};
    std::optional<HomeSnapshot::Ref> result;
    TradeProperties::FormKey boundRoom;
    size_t pos=0;
    const auto account=a.Encode();
    const auto& ops=j.Operations();
    for(const auto& op:ops)
    {
        if(++pos>=before)break;
        if(!MarkerKind(op.Kind))continue;
        const auto sep=op.Payload.find('\n');
        if(sep==std::string::npos||op.Payload.substr(0,sep)!=account)continue;
        if(result||op.Id!="home-shared-stock-"+std::to_string(pos))return {};
        auto payload=std::string_view(op.Payload).substr(sep+1);
        if(op.Kind=="home-shared-stock-v3")
        {
            const auto split=payload.find('\n');
            const auto room=split==std::string_view::npos?std::nullopt:TradeProperties::DecodeForm(payload.substr(0,split));
            const auto* plot=room?NativeEstate(*room):nullptr;
            if(!plot||plot->Cell!=a.Cell||room->Encode()!=payload.substr(0,split))return {};
            boundRoom=*room;payload.remove_prefix(split+1);
        }
        if(op.Kind=="home-shared-stock-v1")result=Validate(a,payload);
        else
        {
            uint32_t first{},count{};uint64_t digest{};size_t size{};
            std::istringstream in{std::string(payload)};std::string extra;
            if(!(in>>first>>digest>>count>>size)||in>>extra||!first||!count||
                count>HomeSnapshot::MaxParts||!size||size>HomeSnapshot::MaxBytes||
                uint64_t(first)+count!=pos||count!=(size+HomeSnapshot::PartBytes-1)/HomeSnapshot::PartBytes||
                Manifest(first,digest,count,size)!=payload)return {};
            HomeSnapshot::Upload upload;
            for(uint32_t n=0;n<count;++n)
            {
                const auto& part=ops[first-1+n];
                if(part.Kind!="home-shared-stock-part-v2"||part.Id!=PartId(first,n)||
                    !upload.Add(digest,count,n,part.Payload))return {};
            }
            if(!upload.Complete()||upload.Bytes.size()!=size)return {};
            result=Validate(a,upload.Bytes);
        }
        if(!result)return {};
    }
    if(result&&nativeRoom)*nativeRoom=boundRoom;
    return result;
}
inline bool InRoom(const CampaignJournal::Journal& j,const Address& a,const TradeProperties::FormKey& room)
{
    TradeProperties::FormKey bound;
    if(!Read(j,a,SIZE_MAX,&bound))return false;
    if(bound.Valid())return bound.Encode()==room.Encode();
    const auto& catalog=HomeEstateCatalog::Host();
    const auto* house=HomeCityPurchase::Find(a.Cell);
    if(!house)return false;
    if(!house->EstateQuest)return room.Plugin=="skyrim.esm"&&room.Local==a.Cell;
    const auto* binding=catalog?Binding(a,*catalog):nullptr;
    return binding&&binding->Room==room.Encode();
}
inline bool Route(const CampaignJournal::Journal& j,const Address& a)
{
    if(!Owned(j,a))return false;
    const auto* house=HomeCityPurchase::Find(a.Cell);
    if(!house->EstateQuest)return true;
    TradeProperties::FormKey bound;
    if(Read(j,a,SIZE_MAX,&bound)&&bound.Valid())return true;
    const auto& catalog=HomeEstateCatalog::Host();
    return catalog&&Binding(a,*catalog);
}
inline bool MatchesBase(const CampaignJournal::Journal& j,const Address& a,const TradeProperties::FormKey& base)
{
    const auto* house=HomeCityPurchase::Find(a.Cell);
    if(!house||house->Parent||!base.Valid())return false;
    if(!house->EstateQuest)return true;
    TradeProperties::FormKey bound;
    const auto row=Read(j,a,SIZE_MAX,&bound);
    if(row&&bound.Valid())return row->Base.Encode()==base.Encode();
    const auto& catalog=HomeEstateCatalog::Host();
    const auto* binding=catalog?Binding(a,*catalog):nullptr;
    return binding&&binding->Base==base.Encode();
}
// Inventory hooks must not repeatedly decode a large seed. Even a damaged
// committed marker protects the corresponding local shadow from native writes.
inline bool Recorded(const CampaignJournal::Journal& j,const Address& a)
{
    const auto prefix=a.Encode()+"\n";
    for(const auto& op:j.Operations())if(MarkerKind(op.Kind)&&op.Payload.starts_with(prefix))return true;
    return false;
}
inline bool CanOpen(const CampaignJournal::Journal& j,const Address& a,const TradeProperties::FormKey& room,
                    const TradeProperties::FormKey* base=nullptr)
{
    if(!Owned(j,a))return false;
    // The existing immutable baseline binds the physical ref to its room.
    // No second account for that reference, even if a mod relocates it.
    for(const auto& op:j.Operations())if(MarkerKind(op.Kind))
    {
        const auto split=op.Payload.find('\n');
        if(split==std::string::npos)continue;
        const auto prior=Decode(std::string_view(op.Payload).substr(0,split));
        if(prior&&prior->Ref.Encode()==a.Ref.Encode()&&prior->Cell!=a.Cell)return false;
        if(prior&&prior->Encode()==a.Encode())
            return InRoom(j,a,room)&&(!base||MatchesBase(j,a,*base));
    }
    const auto& catalog=HomeEstateCatalog::Host();
    const auto selected=FromRoom(room,a.Ref,catalog?&*catalog:nullptr,base);
    return selected&&selected->Cell==a.Cell;
}
inline bool Seed(CampaignJournal::Journal& j,const Address& a,std::string_view bytes,
                 const TradeProperties::FormKey* room=nullptr)
{
    if(!Decode(a.Encode()))return false;
    const auto row=Validate(a,bytes);
    if(!row||!(room?CanOpen(j,a,*room,&row->Base):Route(j,a)&&MatchesBase(j,a,row->Base)))return false;
    if(Read(j,a))return true;
    const bool native=room&&NativeEstate(*room)&&NativeEstate(*room)->Cell==a.Cell;
    const auto account=a.Encode();
    // Never repair a bad committed marker by replacing its balance.
    for(const auto& op:j.Operations())
        if(MarkerKind(op.Kind)&&op.Payload.starts_with(account+"\n"))return false;
    const auto head=j.Current();
    if(head.Revision==UINT32_MAX)return false;
    const auto payload=account+"\n"+std::string(bytes);
    if(!native&&payload.size()<=1800)
        return j.Append(head,{"home-shared-stock-"+std::to_string(head.Revision+1),
            "home-shared-stock-v1",payload})==CampaignJournal::Result::Committed;
    const auto count=static_cast<uint32_t>((bytes.size()+HomeSnapshot::PartBytes-1)/HomeSnapshot::PartBytes);
    if(!count||count>HomeSnapshot::MaxParts||uint64_t(head.Revision)+count+1>=UINT32_MAX)return false;
    const auto first=head.Revision+1;
    const auto digest=HomeSnapshot::Digest(bytes);
    for(uint32_t n=0;n<count;++n)
        if(j.Append(j.Current(),{PartId(first,n),"home-shared-stock-part-v2",
            std::string(bytes.substr(size_t(n)*HomeSnapshot::PartBytes,HomeSnapshot::PartBytes))})!=
            CampaignJournal::Result::Committed)return false;
    // Incomplete records remain invisible. A retry uses a new first revision.
    const auto end=j.Current();
    return j.Append(end,{"home-shared-stock-"+std::to_string(end.Revision+1),
        native?"home-shared-stock-v3":"home-shared-stock-v2",account+"\n"+
            (native?room->Encode()+"\n":std::string{})+Manifest(first,digest,count,bytes.size())})==
        CampaignJournal::Result::Committed;
}
}
