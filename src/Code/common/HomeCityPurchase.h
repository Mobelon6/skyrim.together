#pragma once
#include "CampaignJournal.h"
#include "HomeRegistry.h"
#include "TradeProperties.h"
#include <array>
#include <sstream>

// Five native HousePurchase QF branches, identified by original CELL.
// These are the Skyrim.esm/USSEP VMAD and INFO bindings, not runtime slots.
// Never forward HousePurchase:10 or infer the house from peer location.
namespace HomeCityPurchase
{
inline constexpr uint32_t Quest=0xA7B33, Gold=15, PlayerFaction=3505, Operation=12;
struct House
{
    uint32_t Cell,Key,Price,Info;
    const char* Fragment;
    const char* Variable;
    // For ordinary paid decoration, Cell is a stable operation ID; Parent is
    // the original house CELL, Variable is the exact native TIF class.
    uint32_t Parent{},Marker{},OldMarker{};
    bool Hide{},Hearthfire{};
    uint32_t EstateQuest{},SiteMarker{}; // plot purchase, not a CELL or city decoration
    uint32_t StewardRoom{}; // 1-based original RoomDoneFlags index; zero for other purchases
    uint32_t Property()const noexcept{return Parent?Parent:Cell;}
};
inline constexpr std::array<House,5> Houses{{
    {91560,604936,1012363,0xA7B1E,"Fragment_0","WhiterunHouseVar"},
    {92678,686903,1012364,0xA851F,"Fragment_3","SolitudeHouseVar"},
    {93149,686902,1012365,0xA7B28,"Fragment_5","RiftenHouseVar"},
    {93690,607121,1012366,0xA7B23,"Fragment_6","MarkarthHouseVar"},
    {92024,136825,1012362,0xA7B2A,"Fragment_7","WindhelmHouseVar"}
}};
// Exact, non-replaceable decoration effects of the winning Skyrim/USSEP
// INFO VMAD bindings and corresponding PSC. No inferred enable graph.
// Room replacement and adoption helper operations are deliberately separate.
inline constexpr uint32_t DecorId(uint32_t info,bool hearthfire) noexcept
{return 0x40000000u|(hearthfire?0x01000000u:0u)|info;}
inline constexpr std::array<House,26> Furniture{{
    {DecorId(0xC6E12,false),0,1012343,0xC6E12,"Fragment_1","TIF__000C6E12",91560,814652,937699,false,false},
    {DecorId(0xC6E15,false),0,1012340,0xC6E15,"Fragment_1","TIF__000C6E15",91560,814651,0,false,false},
    {DecorId(0xC6E1F,false),0,1012344,0xC6E1F,"Fragment_1","TIF__000C6E1F",91560,937673,937713,false,false},
    {DecorId(0xC6E23,false),0,1012345,0xC6E23,"Fragment_1","TIF__000C6E23",91560,814649,937723,false,false},
    {DecorId(0x3DA7,true),0,1012341,0x3DA7,"Fragment_1","BYOH_TIF__01003DA7",91560,814650,937675,false,true},
    {DecorId(0xC896A,false),0,1012351,0xC896A,"Fragment_1","TIF__000C896A",93149,818969,0,false,false},
    {DecorId(0xC9D9E,false),0,1012349,0xC9D9E,"Fragment_1","TIF__000C9D9E",93149,818971,0,false,false},
    {DecorId(0xCAD07,false),0,1012350,0xCAD07,"Fragment_1","TIF__000CAD07",93149,818974,0,false,false},
    {DecorId(0xCAD05,false),0,1012347,0xCAD05,"Fragment_1","TIF__000CAD05",93149,818973,0,false,false},
    {DecorId(0x3D8B,true),0,1012348,0x3D8B,"Fragment_1","BYOH_TIF__01003D8B",93149,818968,0,false,true},
    {DecorId(0xE24EF,false),0,1012355,0xE24EF,"Fragment_1","TIF__000E24EF",92678,927185,0,false,false},
    {DecorId(0xE24D7,false),0,1012352,0xE24D7,"Fragment_1","TIF__000E24D7",92678,927183,0,false,false},
    {DecorId(0xE24DB,false),0,1012353,0xE24DB,"Fragment_1","TIF__000E24DB",92678,927186,0,false,false},
    {DecorId(0xE24DF,false),0,1012354,0xE24DF,"Fragment_1","TIF__000E24DF",92678,927187,0,false,false},
    {DecorId(0x3DDE,true),0,1012357,0x3DDE,"Fragment_1","BYOH_TIF__01003DDE",92678,927189,0,false,true},
    {DecorId(0xE4935,false),0,1012361,0xE4935,"Fragment_1","TIF__000E4935",93690,929111,0,false,false},
    {DecorId(0xE4939,false),0,1012358,0xE4939,"Fragment_1","TIF__000E4939",93690,929110,0,false,false},
    {DecorId(0xE4933,false),0,997670,0xE4933,"Fragment_1","TIF__000E4933",93690,929107,0,false,false},
    {DecorId(0xE4937,false),0,1012360,0xE4937,"Fragment_1","TIF__000E4937",93690,929106,0,false,false},
    {DecorId(0xE67CA,false),0,1012337,0xE67CA,"Fragment_1","TIF__000E67CA",92024,914575,0,false,false},
    {DecorId(0xE67BE,false),0,1012335,0xE67BE,"Fragment_1","TIF__000E67BE",92024,914576,0,false,false},
    {DecorId(0xE67CC,false),0,1012334,0xE67CC,"Fragment_1","TIF__000E67CC",92024,914577,0,false,false},
    {DecorId(0xE67C6,false),0,1012338,0xE67C6,"Fragment_1","TIF__000E67C6",92024,914574,0,false,false},
    {DecorId(0xE67C2,false),0,1012339,0xE67C2,"Fragment_1","TIF__000E67C2",92024,914573,0,false,false},
    {DecorId(0xF726C,false),0,1012333,0xF726C,"Fragment_1","TIF__000F726C",92024,914578,0,true,false},
    {DecorId(0x3D97,true),0,1012336,0x3D97,"Fragment_1","BYOH_TIF__01003D97",92024,914579,0,false,true}
}};
// The three original land quests and site markers, plugin-local IDs.
// The paid stage is 100; the corresponding QF invokes BuyProperty.
// Keep operation IDs distinct from physical cells and decoration INFOs.
inline constexpr uint16_t PlotPurchaseStage=100;
inline constexpr uint32_t Logs=0x300E, InitialPlotLogs=20;
inline constexpr uint32_t PlotId(uint32_t quest) noexcept{return 0x20000000u|quest;}
inline constexpr std::array<House,3> Plots{{
    {PlotId(0x305E),0,0,0,"Fragment_1","BYOH_QF_BYOHHouseFalkreath_0100305E",0,0,0,false,true,0x305E,0x307B},
    {PlotId(0xBE09),0,0,0,"Fragment_1","BYOH_QF_BYOHHouseHjaalmarch_0100BE09",0,0,0,false,true,0xBE09,0xA50E},
    {PlotId(0x10BEE),0,0,0,"Fragment_1","BYOH_QF_BYOHHousePale_01010BEE",0,0,0,false,true,0x10BEE,0xC3C6}
}};
// Original interior CELL identities verified in HEARTHFIRE-RESEARCH-RU.md.
// These identify the three already-supported estates, not trophy objects.
inline uint32_t PlotByInteriorCell(uint32_t local) noexcept
{
    switch(local)
    {
        case 0x2FEC:case 0x4849:return Plots[0].EstateQuest;
        case 0x11CB3:case 0x15154:return Plots[1].EstateQuest;
        case 0x16A56:case 0x16A55:return Plots[2].EstateQuest;
        default:return 0;
    }
}
inline const House* PlotByQuest(uint32_t local) noexcept
{for(const auto& p:Plots)if(p.EstateQuest==local)return &p;return nullptr;}
// Known native TIFs whose only operation is GetOwningQuest().SetStage(100).
// Admission additionally requires one of the three exact original quests.
inline bool PlotPurchaseInfo(uint32_t local) noexcept
{
    constexpr std::array<uint32_t,9> infos{0x300A,0x8A4,0x3DBA,0xC2E,0x3000,0xBE03,0x1770B,0x8A5,0xC55};
    for(auto id:infos)if(id==local)return true;
    return false;
}
// A paid steward order belongs to the original plot and room flag, not
// to the speaker, current CELL, or a particular dialogue option. Internal
// operation IDs are not engine FormIDs.
inline constexpr uint32_t StewardMaster=0x305D;
inline constexpr uint32_t StewardRoomCount=12;
inline constexpr uint32_t StewardId(uint32_t plot,uint32_t room) noexcept
{return 0x30000000u|(plot<<4)|room;}
inline constexpr auto StewardRooms=[]
{
    std::array<House,Plots.size()*StewardRoomCount> rooms{};
    size_t i=0;
    for(const auto& plot:Plots)
        for(uint32_t room=0;room<StewardRoomCount;++room)
            rooms[i++]={StewardId(plot.EstateQuest,room),0,0,0,"","",plot.Cell,0,0,
                false,true,0,0,room+1};
    return rooms;
}();
inline const House* StewardOrder(uint32_t plot,uint32_t room) noexcept
{
    if(!PlotByQuest(plot)||room>=StewardRoomCount)return nullptr;
    for(const auto& order:StewardRooms)if(order.Cell==StewardId(plot,room))return &order;
    return nullptr;
}
// Original TIFs call BuyRoomFurniture(speaker, room). All 36 calls
// were checked against the pinned vanilla PSC. No recipe/object catalog.
inline std::optional<uint32_t> StewardRoomForInfo(uint32_t local) noexcept
{
    constexpr std::array<std::array<uint32_t,3>,StewardRoomCount> infos{{
        {{0xB4CB,0x15D49,0x15D4C}},{{0xB4CA,0x15D48,0x15D4B}},
        {{0xB0A3,0x971,0x96F}},{{0xB0B9,0x15D1A,0x15D1C}},
        {{0xB0B7,0x15D30,0x15D32}},{{0xB0A5,0x15D12,0x15D14}},
        {{0xB0AA,0x15D0A,0x15D0C}},{{0xB0A8,0x15D40,0x15D42}},
        {{0xB0B3,0x15D16,0x15D18}},{{0xB0AC,0x15D2C,0x15D2E}},
        {{0xB0B5,0x15D3C,0x15D3E}},{{0xB0AE,0x15D34,0x15D36}}
    }};
    for(uint32_t room=0;room<infos.size();++room)
        for(auto id:infos[room])if(local==id)return room;
    return {};
}
inline constexpr auto All=[]
{
    std::array<const House*,Houses.size()+Furniture.size()+Plots.size()+StewardRooms.size()> all{};
    size_t i=0;
    for(const auto& h:Houses)all[i++]=&h;
    for(const auto& h:Furniture)all[i++]=&h;
    for(const auto& p:Plots)all[i++]=&p;
    for(const auto& r:StewardRooms)all[i++]=&r;
    return all;
}();
inline const House* Find(uint32_t id) noexcept
{for(const auto* h:All) if(h->Cell==id)return h;return nullptr;}
inline const House* FromInfo(uint32_t info,bool hearthfire=false) noexcept
{
    if(!hearthfire)
    {
        for(const auto& h:Houses) if(h.Info==info)return &h;
        if(info==0xC6E28)return &Houses[1];
    }
    for(const auto& h:Furniture)if(h.Info==info&&h.Hearthfire==hearthfire)return &h;
    return nullptr;
}
inline std::string Key(uint32_t id)
{
    const auto* h=Find(id);
    if(!h)return {};
    if(h->StewardRoom)
    {
        const auto* plot=Find(h->Parent);
        if(!plot||!plot->EstateQuest)return {};
        return TradeProperties::FormKey{"hearthfires.esm",plot->EstateQuest}.Encode()+".room"+std::to_string(h->StewardRoom-1);
    }
    return TradeProperties::FormKey{h->Hearthfire?"hearthfires.esm":"skyrim.esm",h->EstateQuest?h->EstateQuest:h->Parent?h->Info:h->Cell}.Encode();
}
inline const House* FromKey(std::string_view key)
{
    if(key.find(".room")!=std::string_view::npos)
    {
        for(const auto& order:StewardRooms)if(Key(order.Cell)==key)return &order;
        return nullptr;
    }
    const auto f=TradeProperties::DecodeForm(key);
    if(!f||f->Encode()!=key)return nullptr;
    for(const auto* h:All)
        if(!h->StewardRoom&&f->Plugin==(h->Hearthfire?"hearthfires.esm":"skyrim.esm")&&
            f->Local==(h->EstateQuest?h->EstateQuest:h->Parent?h->Info:h->Cell))return h;
    return nullptr;
}
enum class Phase:uint8_t { Free, Reserved, Purchased };
struct State
{
    uint32_t Revision{},Cost{};
    uint64_t Buyer{};
    Phase Status{Phase::Free};
};
enum class Action:uint32_t { Cancel, Reserve, Confirm };
struct Change
{
    uint32_t Cell{},Expected{},Cost{};
    uint64_t Buyer{};
    Action Op{};
    std::string Encode()const
    {
        return Key(Cell)+" "+std::to_string(Expected)+" "+std::to_string(Cost)+" "+
            std::to_string(Buyer)+" "+std::to_string(static_cast<uint32_t>(Op));
    }
};
inline std::optional<Change> Decode(std::string_view value)
{
    Change c;std::string key,extra;uint32_t action{};
    std::istringstream in{std::string(value)};
    if(!(in>>key>>c.Expected>>c.Cost>>c.Buyer>>action)||in>>extra||
        !c.Buyer||!c.Cost||c.Cost>INT32_MAX||action>2)return {};
    const auto* h=FromKey(key);if(!h)return {};
    c.Cell=h->Cell;c.Op=static_cast<Action>(action);
    return c.Encode()==value?std::optional<Change>{c}:std::nullopt;
}
inline bool Apply(State& s,const Change& c,uint32_t revision)
{
    if(!Find(c.Cell)||!c.Buyer||!c.Cost||c.Cost>INT32_MAX||
        c.Expected!=s.Revision||revision<=s.Revision||s.Status==Phase::Purchased)return false;
    if(c.Op==Action::Reserve)
    {
        if(s.Status!=Phase::Free)return false;
        s={revision,c.Cost,c.Buyer,Phase::Reserved};return true;
    }
    if(s.Status!=Phase::Reserved||c.Buyer!=s.Buyer||c.Cost!=s.Cost)return false;
    if(c.Op==Action::Confirm){s.Revision=revision;s.Status=Phase::Purchased;return true;}
    if(c.Op==Action::Cancel){s={revision,0,0,Phase::Free};return true;}
    return false;
}
inline std::optional<State> Read(const CampaignJournal::Journal& journal,uint32_t cell)
{
    if(!journal.Ready()||!Find(cell))return {};
    State result;uint32_t revision=0;
    for(const auto& op:journal.Operations())
    {
        ++revision;
        if(op.Kind!="home-city-purchase-v1")continue;
        const auto c=Decode(op.Payload);
        if(!c||op.Id!="home-city-"+std::to_string(revision))return {};
        if(c->Cell==cell&&!Apply(result,*c,revision))return {};
    }
    return result;
}
inline bool Publish(CampaignJournal::Journal& journal,const Change& c)
{
    auto s=Read(journal,c.Cell);const auto head=journal.Current();
    const auto* op=Find(c.Cell);
    if(!op||!s||head.Revision==UINT32_MAX||!Apply(*s,c,head.Revision+1))return false;
    if(c.Op==Action::Reserve)
    {
        if(op->Parent)
        {
            auto property=Read(journal,op->Parent);
            if(!property||property->Status!=Phase::Purchased)return false;
        }
        // Serialize paid operations of one physical house; other houses stay independent.
        for(const auto* other:All)if(other->Cell!=op->Cell&&other->Property()==op->Property())
        {
            auto prior=Read(journal,other->Cell);
            if(!prior||prior->Status==Phase::Reserved)return false;
        }
    }
    return journal.Append(head,{"home-city-"+std::to_string(head.Revision+1),
        "home-city-purchase-v1",c.Encode()})==CampaignJournal::Result::Committed;
}

// The purchase record itself authorizes exactly one starter grant per plot.
// This is the initial credit, not the current stock after buying/building.
inline std::optional<uint32_t> InitialLogs(const CampaignJournal::Journal& journal)
{
    uint32_t count=0;
    for(const auto& p:Plots)
    {
        const auto state=Read(journal,p.Cell);
        if(!state)return {};
        if(state->Status==Phase::Purchased)count+=InitialPlotLogs;
    }
    return count;
}
// Only the new, acquired physical property can enter the ordinary STR
// inventory route. Never merge historical per-owner ledger balances into it.
// This does not enable the STR server option or make snapshots durable.
inline bool NativeContainerRoute(const CampaignJournal::Journal& journal,uint32_t cell)
{
    const auto* house=Find(cell);
    if(!house||house->Parent||house->EstateQuest)return false;
    const auto state=Read(journal,cell);
    if(!state||state->Status!=Phase::Purchased)return false;
    const auto legacy=HomeRegistry::Read(journal);
    if(!legacy)return false;
    const TradeProperties::FormKey root{"skyrim.esm",cell};
    for(const auto& old:*legacy)
        if(old.Root.Encode()==root.Encode())return false;
    return true;
}
}
