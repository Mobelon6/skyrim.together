#pragma once
#include "HomeCityPurchase.h"
#include "HomeStewardArrival.h"
#include "HomeSnapshot.h"
#include <limits>

// One hidden native material; use the existing campaign journal, not a
// separate inventory or per-estate balance. Plot starter credits are derived
// from the actual purchase receipt. Other mutations are signed deltas.
namespace HomeLumber
{
inline constexpr uint32_t Operation=13, ExteriorOperation=14, ConstructionOperation=16;
// A native exterior build, not a bitmap. All IDs are HearthFires.esm local;
// the index is the actual argument of BYOHHouseScript.BuildHouseExteriorPart.
// The native lease links the result to the builder's existing stock debits.
struct Exterior
{
    uint64_t Character{},Lease{};
    uint32_t Plot{},Token{},Index{},Marker{};
    // Permanent structural pieces use the same receipt and lease route.
    // The existing exterior encoding remains unchanged.
    bool Structure{};
    uint32_t PartId{},Finish{},Start{};
    // Interior lists are scoped by the actual native room and variant.
    // 0 variant = unused (rooms 2..12), 1 = A, 2 = B.
    uint32_t Room{},Variant{};
    bool Remodel{};
    // Native addition plans replace one another; the same recipe can be
    // selected again. A per-plot sequence identifies the actual selection.
    uint32_t LayoutSequence{};
    // Repeatable reciprocal workbench choices, keyed by their shared native ref.
    uint32_t ToggleSequence{},OtherToken{};
    bool Disabled{};
    bool Trophy{};
    uint32_t BuildMarker{},IdleMarker{};
    bool Interior()const{return Room!=0;}
    uint32_t RoomListIndex()const{return Room==1?Variant-1:Room;}
    std::string RoomEnableProperty()const
    {
        if(!Interior())return {};
        if(Room==1)return Variant==1?"Room01AEnableList":"Room01BEnableList";
        return std::string("Room")+(Room<10?"0":"")+std::to_string(Room)+"EnableList";
    }
    bool operator==(const Exterior&) const=default;
    std::string Id()const
    {
        if(Trophy)return "home-trophy-"+std::to_string(Plot)+"-"+std::to_string(Marker);
        if(ToggleSequence)return "home-bench-"+std::to_string(Plot)+"-"+std::to_string(Marker)+"-"+std::to_string(ToggleSequence);
        if(LayoutSequence)return "home-layout-"+std::to_string(Plot)+"-"+std::to_string(LayoutSequence);
        if(Remodel)return "home-remodel-"+std::to_string(Plot);
        if(Interior())return "home-interior-"+std::to_string(Plot)+"-"+std::to_string(Room)+"-"+
            std::to_string(Variant)+"-"+std::to_string(Token);
        return std::string(Structure?"home-structure-":"home-exterior-")+std::to_string(Plot)+"-"+std::to_string(Token);
    }
    std::string Encode()const
    {return std::to_string(Character)+" "+std::to_string(Lease)+" "+std::to_string(Plot)+" "+
        std::to_string(Token)+" "+std::to_string(Index)+" "+std::to_string(Marker)+
        (Trophy?" trophy "+std::to_string(PartId)+" "+std::to_string(BuildMarker)+" "+std::to_string(IdleMarker):
        ToggleSequence?" bench "+std::to_string(PartId)+" "+std::to_string(ToggleSequence)+" "+std::to_string(OtherToken)+" "+std::to_string(Disabled):
        LayoutSequence?" layout "+std::to_string(PartId)+" "+std::to_string(LayoutSequence):
        Remodel?" remodel "+std::to_string(PartId):Structure?" structure "+std::to_string(PartId)+" "+std::to_string(Finish)+" "+std::to_string(Start):
        Interior()?" interior "+std::to_string(PartId)+" "+std::to_string(Room)+" "+std::to_string(Variant):"");}
};
inline bool Valid(const Exterior& c)
{return c.Character&&c.Lease&&HomeCityPurchase::PlotByQuest(c.Plot)&&c.Token&&c.Token<=0xFFFFFFu&&
    c.Marker&&c.Marker<=0xFFFFFFu&&c.Token!=c.Marker&&
    (!c.ToggleSequence?(!c.OtherToken&&!c.Disabled):true)&&
    (!c.Trophy?(!c.BuildMarker&&!c.IdleMarker):true)&&
    (c.Trophy?(!c.Structure&&!c.Remodel&&!c.Room&&!c.Variant&&!c.Finish&&!c.Start&&!c.ToggleSequence&&!c.LayoutSequence&&
        c.Index<1024&&c.PartId<=INT32_MAX&&c.BuildMarker&&c.BuildMarker<=0xFFFFFFu&&c.IdleMarker<=0xFFFFFFu&&
        c.BuildMarker!=c.Marker&&c.BuildMarker!=c.Token&&(!c.IdleMarker||
        (c.IdleMarker!=c.Marker&&c.IdleMarker!=c.BuildMarker&&c.IdleMarker!=c.Token))):
        c.ToggleSequence?(c.Structure&&!c.LayoutSequence&&!c.Remodel&&!c.Room&&!c.Variant&&!c.Finish&&!c.Start&&
        c.Index<1024&&c.PartId<=INT32_MAX&&c.OtherToken&&c.OtherToken<=0xFFFFFFu&&c.OtherToken!=c.Token&&c.OtherToken!=c.Marker):
        c.LayoutSequence?(c.Structure&&!c.Remodel&&!c.Room&&!c.Variant&&!c.Finish&&!c.Start&&
        c.Index<1024&&c.PartId<=INT32_MAX):c.Remodel?(!c.Structure&&!c.Room&&!c.Variant&&!c.Finish&&!c.Start&&c.Index<128&&c.PartId<=INT32_MAX):
        c.Structure?(!c.Room&&!c.Variant&&c.Index<1024&&c.PartId<=INT32_MAX&&c.Finish<=12&&c.Start<=12):
        c.Interior()?(c.Room<=12&&c.Index<128&&c.PartId<=INT32_MAX&&!c.Finish&&!c.Start&&
            (c.Room==1?(c.Variant==1||c.Variant==2):c.Variant==0)):
        (c.Index<128&&!c.PartId&&!c.Finish&&!c.Start&&!c.Variant));}
inline std::optional<Exterior> DecodeExterior(std::string_view raw)
{
    Exterior c;std::string extra;std::istringstream in{std::string(raw)};
    if(!(in>>c.Character>>c.Lease>>c.Plot>>c.Token>>c.Index>>c.Marker))return {};
    if(in>>extra)
    {
        if(extra=="structure")
        {
            if(!(in>>c.PartId>>c.Finish>>c.Start))return {};
            c.Structure=true;
        }
        else if(extra=="trophy")
        {
            if(!(in>>c.PartId>>c.BuildMarker>>c.IdleMarker))return {};
            c.Trophy=true;
        }
        else if(extra=="bench")
        {
            uint32_t disabled{};
            if(!(in>>c.PartId>>c.ToggleSequence>>c.OtherToken>>disabled)||!c.ToggleSequence||disabled>1)return {};
            c.Structure=true;c.Disabled=disabled!=0;
        }
        else if(extra=="layout")
        {
            if(!(in>>c.PartId>>c.LayoutSequence)||!c.LayoutSequence)return {};
            c.Structure=true;
        }
        else if(extra=="remodel")
        {
            if(!(in>>c.PartId))return {};
            c.Remodel=true;
        }
        else if(extra=="interior")
        {
            if(!(in>>c.PartId>>c.Room>>c.Variant))return {};
        }
        else return {};
        if(in>>extra)return {};
    }
    if(!Valid(c)||c.Encode()!=raw)return {};
    return c;
}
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
// Actual personal ingredient debits of the builder, not a recipe table.
inline constexpr uint32_t MaxPersonalCursor=16777214u;
inline bool ValidMaterials(const std::vector<HomeSnapshot::Item>& materials)
{
    if(materials.size()>4096)return false;
    std::pair<std::string,std::string> prior;
    for(const auto& item:materials)
    {
        if(!item.Base.Valid()||!item.Count||item.Count>INT32_MAX||
            (item.Base.Plugin=="hearthfires.esm"&&item.Base.Local==HomeCityPurchase::Logs)||
            !TradeProperties::Decode(item.Variant))return false;
        const auto key=std::pair{item.Base.Encode(),item.Variant};
        if(key<=prior)return false;
        prior=key;
    }
    return true;
}
inline std::string MaterialLine(const HomeSnapshot::Item& item)
{return item.Base.Encode()+" "+std::to_string(item.Count)+" "+(item.Variant.empty()?"-":item.Variant);}
inline std::optional<HomeSnapshot::Item> DecodeMaterial(std::string_view raw)
{
    std::istringstream in{std::string(raw)};
    std::string key,variant,extra;uint32_t count{};
    if(!(in>>key>>count>>variant)||in>>extra)return {};
    const auto form=TradeProperties::DecodeForm(key);
    if(!form)return {};
    HomeSnapshot::Item item{*form,count,variant=="-"?std::string{}:variant};
    return ValidMaterials({item})&&MaterialLine(item)==raw?std::optional<HomeSnapshot::Item>{item}:std::nullopt;
}
// Commit one native workbench session, not independent spends and effects.
struct Construction
{
    uint64_t Character{},Lease{};
    uint32_t Base{},Sequence{};
    int32_t Delta{};
    std::vector<Exterior> Builds;
    // Absent only in historical batches. Present empty is a recorded
    // session with no observed personal debit.
    std::optional<std::vector<HomeSnapshot::Item>> Materials{};
    std::string Id()const
    {return "home-construction-"+std::to_string(Character)+"-"+std::to_string(Base)+"-"+std::to_string(Lease);}
    std::string Encode()const
    {
        std::string s=std::to_string(Character)+" "+std::to_string(Lease)+" "+std::to_string(Base)+" "+
            std::to_string(Sequence)+" "+std::to_string(Delta)+" "+std::to_string(Builds.size());
        for(const auto& c:Builds)s+="\n"+c.Encode();
        if(Materials)
        {
            s+="\nmaterials "+std::to_string(Materials->size());
            for(const auto& item:*Materials)s+="\n"+MaterialLine(item);
        }
        return s;
    }
    bool Valid()const
    {
        if(!Character||!Lease||!Base||Builds.empty()||Builds.size()>4096||
            Delta==INT32_MIN||bool(Delta)!=bool(Sequence)||(Materials&&!ValidMaterials(*Materials)))return false;
        for(const auto& c:Builds)if(!HomeLumber::Valid(c)||c.Character!=Character||c.Lease!=Lease)return false;
        return true;
    }
};
inline std::optional<Construction> DecodeConstruction(std::string_view raw)
{
    if(raw.empty()||raw.size()>HomeSnapshot::MaxBytes)return {};
    std::istringstream input{std::string(raw)};
    std::string line,extra;Construction c;size_t count{};
    if(!std::getline(input,line))return {};
    std::istringstream head(line);
    if(!(head>>c.Character>>c.Lease>>c.Base>>c.Sequence>>c.Delta>>count)||head>>extra||!count||count>4096)return {};
    for(size_t i=0;i<count;++i)
    {
        if(!std::getline(input,line))return {};
        const auto build=DecodeExterior(line);
        if(!build)return {};
        c.Builds.push_back(*build);
    }
    if(std::getline(input,line))
    {
        std::istringstream materialHeader(line);size_t n{};
        if(!(materialHeader>>extra>>n)||extra!="materials"||n>4096||materialHeader>>extra)return {};
        c.Materials.emplace();
        for(size_t i=0;i<n;++i)
        {
            if(!std::getline(input,line))return {};
            auto item=DecodeMaterial(line);if(!item)return {};
            c.Materials->push_back(std::move(*item));
        }
    }
    if(std::getline(input,line)||!c.Valid()||c.Encode()!=raw)return {};
    return c;
}
inline std::string ConstructionPart(uint32_t first,uint32_t part)
{return "home-build-part-"+std::to_string(first)+"-"+std::to_string(part);}
inline std::string ConstructionManifest(uint32_t first,uint32_t count,uint64_t digest,size_t size)
{return std::to_string(first)+" "+std::to_string(count)+" "+std::to_string(digest)+" "+std::to_string(size);}
struct State
{
    uint32_t Revision{},Count{},Plots{},LastConstruction{};
    std::map<std::string,uint64_t> ConstructionReceipts;
    // Per-character ordered receipts, persisted by the same construction
    // manifest. The ESS cursor counts only batches with material evidence.
    struct PersonalReceipt {std::string Id;std::vector<HomeSnapshot::Item> Items;};
    std::map<uint64_t,std::vector<PersonalReceipt>> PersonalReceipts;
    uint32_t PersonalCount(uint64_t character)const
    {
        const auto it=PersonalReceipts.find(character);
        return it==PersonalReceipts.end()?0:static_cast<uint32_t>(it->second.size());
    }
    std::map<uint64_t,Change> Last;
    std::vector<Exterior> ExteriorBuilds;
    // Preserve the order relative to ordinary native construction receipts.
    std::vector<std::pair<size_t,HomeStewardArrival::Step>> StewardSteps;
    uint32_t NextSteward()const noexcept
    {return StewardSteps.size()<INT32_MAX?static_cast<uint32_t>(StewardSteps.size()+1):0;}
    bool ApplySteward(const HomeStewardArrival::Step& c,uint32_t revision)
    {
        if(!c.Valid()||!HomeCityPurchase::PlotByQuest(c.Plot)||c.Sequence!=NextSteward()||revision<=Revision)return false;
        StewardSteps.emplace_back(ExteriorBuilds.size(),c);Revision=LastConstruction=revision;return true;
    }
    const Exterior* FindExterior(const Exterior& c)const
    {
        for(const auto& old:ExteriorBuilds)
            if(old.Plot==c.Plot&&old.Trophy==c.Trophy&&old.Remodel==c.Remodel&&
                (c.Trophy?old.Marker==c.Marker:c.ToggleSequence?(old.Marker==c.Marker&&old.ToggleSequence==c.ToggleSequence):
                 !old.ToggleSequence&&(c.LayoutSequence?old.LayoutSequence==c.LayoutSequence:
                 !old.LayoutSequence&&(c.Remodel||(old.Token==c.Token&&old.Room==c.Room&&old.Variant==c.Variant)))))return &old;
        return nullptr;
    }
    bool ApplyExterior(const Exterior& c)
    {
        if(!Valid(c)||FindExterior(c))return false;
        if(c.Room==1&&c.Variant==1&&RemodelFor(c.Plot))return false;
        if(c.LayoutSequence&&c.LayoutSequence!=NextLayout(c.Plot))return false;
        if(c.ToggleSequence)
        {
            if(c.ToggleSequence!=NextToggle(c.Plot,c.Marker))return false;
            if(const auto* old=LatestToggle(c.Plot,c.Marker))
                if(!(old->Token==c.Token&&old->OtherToken==c.OtherToken&&old->Disabled==c.Disabled&&old->Index==c.Index&&old->PartId==c.PartId)&&
                    !(old->Token==c.OtherToken&&old->OtherToken==c.Token&&old->Disabled!=c.Disabled&&old->Index!=c.Index))return false;
        }
        for(const auto& old:ExteriorBuilds)
            if(old.Plot==c.Plot&&(old.Trophy||c.Trophy))
            {
                if(old.Trophy&&c.Trophy&&(old.Marker==c.Marker||old.BuildMarker==c.BuildMarker))return false;
            }
            else if(old.Plot==c.Plot&&!old.Remodel&&!c.Remodel&&!old.LayoutSequence&&!c.LayoutSequence&&!old.ToggleSequence&&!c.ToggleSequence&&((old.Structure==c.Structure&&old.Room==c.Room&&
                old.Variant==c.Variant&&old.Index==c.Index)||old.Marker==c.Marker))return false;
        ExteriorBuilds.push_back(c);return true;
    }
    const Exterior* LatestToggle(uint32_t plot,uint32_t marker)const
    {
        for(auto it=ExteriorBuilds.rbegin();it!=ExteriorBuilds.rend();++it)
            if(it->Plot==plot&&it->Marker==marker&&it->ToggleSequence)return &*it;
        return nullptr;
    }
    uint32_t NextToggle(uint32_t plot,uint32_t marker)const
    {
        const auto* c=LatestToggle(plot,marker);
        return !c?1:c->ToggleSequence==UINT32_MAX?0:c->ToggleSequence+1;
    }
    const Exterior* LatestLayout(uint32_t plot)const
    {
        for(auto it=ExteriorBuilds.rbegin();it!=ExteriorBuilds.rend();++it)
            if(it->Plot==plot&&it->LayoutSequence)return &*it;
        return nullptr;
    }
    uint32_t NextLayout(uint32_t plot)const
    {
        const auto* c=LatestLayout(plot);
        return !c?1:c->LayoutSequence==UINT32_MAX?0:c->LayoutSequence+1;
    }
    const Exterior* RemodelFor(uint32_t plot)const
    {
        for(const auto& c:ExteriorBuilds)if(c.Remodel&&c.Plot==plot)return &c;
        return nullptr;
    }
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
inline bool ApplyConstruction(State& s,const Construction& c,uint32_t revision,
                              const std::map<uint32_t,HomeCityPurchase::State>& plots)
{
    if(!c.Valid()||revision<=s.Revision||c.Base>s.Revision||c.Base<s.LastConstruction||
        s.ConstructionReceipts.count(c.Id()))return false;
    if(c.Delta&&!Apply(s,{c.Character,c.Sequence,c.Delta,c.Delta<0?c.Lease:0},revision))return false;
    for(const auto& build:c.Builds)
    {
        const auto* plot=HomeCityPurchase::PlotByQuest(build.Plot);
        const auto owned=plots.find(plot->Cell);
        if(owned==plots.end()||owned->second.Status!=HomeCityPurchase::Phase::Purchased||!s.ApplyExterior(build))return false;
    }
    s.Revision=s.LastConstruction=revision;
    s.ConstructionReceipts.emplace(c.Id(),HomeSnapshot::Digest(c.Encode()));
    if(c.Materials)
    {
        if(s.PersonalCount(c.Character)>=MaxPersonalCursor)return false;
        s.PersonalReceipts[c.Character].push_back({c.Id(),*c.Materials});
    }
    return true;
}
inline std::optional<Construction> ReadConstruction(const CampaignJournal::Journal& j,
                                                     const CampaignJournal::Operation& row,uint32_t revision)
{
    uint32_t first{},count{};uint64_t digest{};size_t size{};std::string extra;
    std::istringstream in(row.Payload);
    if(!(in>>first>>count>>digest>>size)||in>>extra||!first||!count||
        count>HomeSnapshot::MaxParts||!size||size>HomeSnapshot::MaxBytes||
        uint64_t(first)+count!=revision||count!=(size+HomeSnapshot::PartBytes-1)/HomeSnapshot::PartBytes||
        ConstructionManifest(first,count,digest,size)!=row.Payload)return {};
    HomeSnapshot::Upload upload;
    const auto& ops=j.Operations();
    if(revision>ops.size())return {};
    for(uint32_t n=0;n<count;++n)
    {
        const auto& part=ops[first-1+n];
        if(part.Kind!="home-construction-part-v1"||part.Id!=ConstructionPart(first,n)||
            !upload.Add(digest,count,n,part.Payload))return {};
    }
    if(!upload.Complete()||upload.Bytes.size()!=size)return {};
    const auto c=DecodeConstruction(upload.Bytes);
    return c&&c->Id()==row.Id?c:std::nullopt;
}
inline std::optional<State> Read(const CampaignJournal::Journal& j)
{
    if(!j.Ready())return {};
    State s;std::map<uint32_t,HomeCityPurchase::State> plots,orders;
    uint32_t revision=0;
    for(const auto& row:j.Operations())
    {
        ++revision;
        if(row.Kind=="home-city-purchase-v1")
        {
            const auto c=HomeCityPurchase::Decode(row.Payload);
            if(!c||row.Id!="home-city-"+std::to_string(revision))return {};
            const auto* op=HomeCityPurchase::Find(c->Cell);
            if(!op)return {};
            if(op->StewardRoom)
            {if(!HomeCityPurchase::Apply(orders[c->Cell],*c,revision))return {};continue;}
            if(!op->EstateQuest)continue;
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
        else if(row.Kind=="home-steward-v1")
        {
            const auto c=HomeStewardArrival::Decode(row.Payload);
            const auto* plot=c?HomeCityPurchase::PlotByQuest(c->Plot):nullptr;
            if(!plot||row.Id!=c->Id()||plots[plot->Cell].Status!=HomeCityPurchase::Phase::Purchased)return {};
            uint32_t paid=0;
            for(uint32_t r=0;r<HomeCityPurchase::StewardRoomCount;++r)
            {
                const auto* order=HomeCityPurchase::StewardOrder(c->Plot,r);
                if(!order)return {};
                const auto status=orders[order->Cell].Status;
                if(status==HomeCityPurchase::Phase::Reserved)return {};
                if(status==HomeCityPurchase::Phase::Purchased)paid|=1u<<r;
            }
            if(c->Rooms!=paid||!s.ApplySteward(*c,revision))return {};
        }
        else if(row.Kind=="home-construction-v1")
        {
            const auto c=ReadConstruction(j,row,revision);
            if(!c||!ApplyConstruction(s,*c,revision,plots))return {};
        }
        else if(row.Kind=="home-exterior-v1")
        {
            const auto c=DecodeExterior(row.Payload);
            if(!c||row.Id!=c->Id())return {};
            const auto* plot=HomeCityPurchase::PlotByQuest(c->Plot);
            const auto found=plots.find(plot->Cell);
            if(found==plots.end()||found->second.Status!=HomeCityPurchase::Phase::Purchased||
                !s.ApplyExterior(*c))return {};
            // A zero-log craft also changes what the next builder must have
            // applied. The lease revision covers both stock and build effects.
            s.Revision=s.LastConstruction=revision;
        }
    }
    return s;
}
inline bool PublishConstruction(CampaignJournal::Journal& j,const Construction& c)
{
    if(!c.Valid())return false;
    const auto bytes=c.Encode();
    if(bytes.size()>HomeSnapshot::MaxBytes)return false;
    const auto count=static_cast<uint32_t>((bytes.size()+HomeSnapshot::PartBytes-1)/HomeSnapshot::PartBytes);
    auto s=Read(j);
    if(!s)return false;
    const auto digest=HomeSnapshot::Digest(bytes);
    if(const auto old=s->ConstructionReceipts.find(c.Id());old!=s->ConstructionReceipts.end())
        return old->second==digest;
    const auto head=j.Current();
    if(!count||count>HomeSnapshot::MaxParts||uint64_t(head.Revision)+count+1>=UINT32_MAX)return false;
    std::map<uint32_t,HomeCityPurchase::State> plots;
    for(const auto& p:HomeCityPurchase::Plots)
    {
        const auto state=HomeCityPurchase::Read(j,p.Cell);
        if(!state)return false;
        plots.emplace(p.Cell,*state);
    }
    // A crash before the final manifest leaves both balance and effects intact.
    if(!ApplyConstruction(*s,c,head.Revision+count+1,plots))return false;
    const auto first=head.Revision+1;
    for(uint32_t n=0;n<count;++n)
        if(j.Append(j.Current(),{ConstructionPart(first,n),"home-construction-part-v1",
            bytes.substr(size_t(n)*HomeSnapshot::PartBytes,HomeSnapshot::PartBytes)})!=
            CampaignJournal::Result::Committed)return false;
    return j.Append(j.Current(),{c.Id(),"home-construction-v1",
        ConstructionManifest(first,count,digest,bytes.size())})==CampaignJournal::Result::Committed;
}
inline bool Recorded(const CampaignJournal::Journal& j,const Change& c)
{
    const auto* row=j.Find(c.Id());
    return row&&row->Kind=="home-lumber-v1"&&row->Payload==c.Encode();
}
inline bool RecordedExterior(const CampaignJournal::Journal& j,const Exterior& c)
{
    const auto* row=j.Find(c.Id());
    return row&&row->Kind=="home-exterior-v1"&&row->Payload==c.Encode();
}
inline bool PublishExterior(CampaignJournal::Journal& j,const Exterior& c)
{
    if(!Valid(c))return false;
    if(j.Find(c.Id()))return RecordedExterior(j,c);
    auto s=Read(j);const auto* plot=HomeCityPurchase::PlotByQuest(c.Plot);
    const auto p=HomeCityPurchase::Read(j,plot->Cell);
    if(!s||!p||p->Status!=HomeCityPurchase::Phase::Purchased||!s->ApplyExterior(c))return false;
    return j.Append(j.Current(),{c.Id(),"home-exterior-v1",c.Encode()})==CampaignJournal::Result::Committed;
}
// The mask describes paid orders, not a plan of objects to enable.
// A later order must not receive the earlier return during ESS recovery.
inline std::optional<uint32_t> PaidStewardRooms(const CampaignJournal::Journal& j,uint32_t plot)
{
    const auto* p=HomeCityPurchase::PlotByQuest(plot);
    const auto owned=p?HomeCityPurchase::Read(j,p->Cell):std::nullopt;
    if(!owned)return {};
    if(owned->Status==HomeCityPurchase::Phase::Reserved)return {};
    if(owned->Status!=HomeCityPurchase::Phase::Purchased)return 0;
    uint32_t paid=0;
    for(uint32_t r=0;r<HomeCityPurchase::StewardRoomCount;++r)
    {
        const auto* order=HomeCityPurchase::StewardOrder(plot,r);
        const auto s=order?HomeCityPurchase::Read(j,order->Cell):std::nullopt;
        if(!s||s->Status==HomeCityPurchase::Phase::Reserved)return {};
        if(s->Status==HomeCityPurchase::Phase::Purchased)paid|=1u<<r;
    }
    return paid;
}
inline bool PublishSteward(CampaignJournal::Journal& j,const HomeStewardArrival::Step& c)
{
    if(!c.Valid())return false;
    if(const auto* old=j.Find(c.Id()))return old->Kind=="home-steward-v1"&&old->Payload==c.Encode();
    auto s=Read(j);const auto paid=PaidStewardRooms(j,c.Plot);
    if(!s||!paid||*paid!=c.Rooms||j.Current().Revision==UINT32_MAX||!s->ApplySteward(c,j.Current().Revision+1))return false;
    return j.Append(j.Current(),{c.Id(),"home-steward-v1",c.Encode()})==CampaignJournal::Result::Committed;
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

