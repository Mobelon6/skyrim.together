#pragma once
#include "HomeCityPurchase.h"

namespace HomeRoomChoice
{
// Only these vanilla houses exchange the child bedroom for another room.
// INFOs, prices and marker IDs are resolved by Skyrim's installed scripts.
struct Room { uint32_t Cell; const char* City; const char* Child; const char* Alternative; };
inline constexpr Room Rooms[]={
    {91560,"Whiterun","WhiterunPlayerHouseChildBedroom","WhiterunPlayerHouseAlchemyLaboratory"},
    {93149,"Riften","RiftenPlayerHouseDecorateChildRoom","RiftenPlayerHouseDecorateEnchanting"},
    {93690,"Markarth","MarkarthPlayerHouseDecorateChildRoom","MarkarthPlayerHouseDecorateAlchemy"}
};
inline constexpr uint32_t Operation=17;
inline constexpr char Script[]="BYOHRelationshipAdoptionHousePurchase";
inline std::string Method(const Room& room,bool child)
{return std::string(room.City)+(child?"_EnableChildBedroom":"_EnableChildBedroomAlternative");}
inline const Room* Find(uint32_t cell)
{
    for(const auto& room:Rooms)if(room.Cell==cell)return &room;
    return nullptr;
}
struct State {uint32_t Revision{};bool Child{};};
inline State Read(const CampaignJournal::Journal& journal,const Room& room)
{
    const auto& ops=journal.Operations();
    const auto key=std::to_string(room.Cell);
    for(size_t i=ops.size();i>0;--i)
    {
        const auto& op=ops[i-1];
        if(op.Kind=="home-room-choice-v1"&&(op.Payload==key+" 0"||op.Payload==key+" 1"))
            return {static_cast<uint32_t>(i),op.Payload.back()=='1'};
    }
    return {};
}
inline bool Publish(CampaignJournal::Journal& journal,const Room& room,uint32_t expected,bool child)
{
    const auto house=HomeCityPurchase::Read(journal,room.Cell);
    if(!house||house->Status!=HomeCityPurchase::Phase::Purchased)return false;
    const auto state=Read(journal,room);
    if(state.Revision&&state.Child==child)return true;
    if(state.Revision!=expected)return false;
    const auto head=journal.Current();
    if(head.Revision==UINT32_MAX)return false;
    return journal.Append(head,{"home-room-"+std::to_string(head.Revision+1),"home-room-choice-v1",
        std::to_string(room.Cell)+(child?" 1":" 0")})==CampaignJournal::Result::Committed;
}
}
