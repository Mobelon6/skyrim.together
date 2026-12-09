#pragma once
#include <array>
#include <cstdint>

namespace CityHouseBinding
{
// Original Skyrim.esm HousePurchase QUST, CELL, KEYM and VMAD bindings.
// The five QF branches share stage 10; the receiver's current location
// cannot identify the purchased house. These are native script identities,
// not a catalog of home objects or a server ownership registry.
inline constexpr uint32_t Quest=0xA7B33, Gold=15, PlayerFaction=3505;
inline constexpr uint16_t PurchaseStage=10;
inline constexpr const char* Script="HousePurchaseScript";
inline constexpr const char* Fragments="QF_HousePurchase_000A7B33";
struct House { uint32_t Cell,Key; const char* Fragment; const char* Variable; };
inline constexpr std::array<House,5> Houses{{
    {91560,604936,"Fragment_0","WhiterunHouseVar"},
    {92678,686903,"Fragment_3","SolitudeHouseVar"},
    {93149,686902,"Fragment_5","RiftenHouseVar"},
    {93690,607121,"Fragment_6","MarkarthHouseVar"},
    {92024,136825,"Fragment_7","WindhelmHouseVar"}
}};
constexpr const House* Find(uint32_t cell) noexcept
{
    for (const auto& house:Houses) if (house.Cell==cell) return &house;
    return nullptr;
}
constexpr uint64_t Bit(uint32_t cell) noexcept
{
    for (uint32_t i=0;i<Houses.size();++i) if (Houses[i].Cell==cell) return uint64_t{1}<<i;
    return 0;
}

// Native non-replaceable furniture TIFs and their exact ordinary marker
// effects, retained from the verified Skyrim/USSEP donor bindings.
// This is NOT a catalog of interior references, recipes or construction.
struct Decoration
{
    uint32_t Info,Parent,Marker,OldMarker;
    const char* Script;
    bool Hide,Hearthfire;
};
inline constexpr std::array<Decoration,26> Furniture{{
    {0xC6E12,91560,814652,937699,"TIF__000C6E12",false,false},
    {0xC6E15,91560,814651,0,"TIF__000C6E15",false,false},
    {0xC6E1F,91560,937673,937713,"TIF__000C6E1F",false,false},
    {0xC6E23,91560,814649,937723,"TIF__000C6E23",false,false},
    {0x3DA7,91560,814650,937675,"BYOH_TIF__01003DA7",false,true},
    {0xC896A,93149,818969,0,"TIF__000C896A",false,false},
    {0xC9D9E,93149,818971,0,"TIF__000C9D9E",false,false},
    {0xCAD07,93149,818974,0,"TIF__000CAD07",false,false},
    {0xCAD05,93149,818973,0,"TIF__000CAD05",false,false},
    {0x3D8B,93149,818968,0,"BYOH_TIF__01003D8B",false,true},
    {0xE24EF,92678,927185,0,"TIF__000E24EF",false,false},
    {0xE24D7,92678,927183,0,"TIF__000E24D7",false,false},
    {0xE24DB,92678,927186,0,"TIF__000E24DB",false,false},
    {0xE24DF,92678,927187,0,"TIF__000E24DF",false,false},
    {0x3DDE,92678,927189,0,"BYOH_TIF__01003DDE",false,true},
    {0xE4935,93690,929111,0,"TIF__000E4935",false,false},
    {0xE4939,93690,929110,0,"TIF__000E4939",false,false},
    {0xE4933,93690,929107,0,"TIF__000E4933",false,false},
    {0xE4937,93690,929106,0,"TIF__000E4937",false,false},
    {0xE67CA,92024,914575,0,"TIF__000E67CA",false,false},
    {0xE67BE,92024,914576,0,"TIF__000E67BE",false,false},
    {0xE67CC,92024,914577,0,"TIF__000E67CC",false,false},
    {0xE67C6,92024,914574,0,"TIF__000E67C6",false,false},
    {0xE67C2,92024,914573,0,"TIF__000E67C2",false,false},
    {0xF726C,92024,914578,0,"TIF__000F726C",true,false},
    {0x3D97,92024,914579,0,"BYOH_TIF__01003D97",false,true}
}};
constexpr const Decoration* FindDecoration(uint32_t info,bool hearthfire) noexcept
{
    for (const auto& d:Furniture) if (d.Info==info&&d.Hearthfire==hearthfire) return &d;
    return nullptr;
}
constexpr uint64_t DecorationBit(const Decoration* d) noexcept
{
    for (uint32_t i=0;i<Furniture.size();++i)
        if (&Furniture[i]==d) return uint64_t{1}<<(Houses.size()+i);
    return 0;
}
// Original HearthFires.esm land purchase QUST/QF identities. Each plot's
// one paid native stage invokes BYOHHouseScript.BuyProperty, not a city QF.
inline constexpr uint16_t PlotPurchaseStage=100;
struct Plot { uint32_t Quest; const char* Script; const char* Fragment; };
inline constexpr std::array<Plot,3> Plots{{
    {0x305E,"BYOH_QF_BYOHHouseFalkreath_0100305E","Fragment_1"},
    {0xBE09,"BYOH_QF_BYOHHouseHjaalmarch_0100BE09","Fragment_1"},
    {0x10BEE,"BYOH_QF_BYOHHousePale_01010BEE","Fragment_1"}
}};
constexpr const Plot* FindPlot(uint32_t localQuest) noexcept
{
    for (const auto& plot:Plots) if (plot.Quest==localQuest) return &plot;
    return nullptr;
}
// Replaceable rooms: installed adoption helper properties resolve the actual
// native markers; no static marker list and no repeated paid TIF.
struct Room
{
    uint32_t Cell;
    const char* ChildProperty;
    const char* AlternativeProperty;
    const char* ChildMethod;
    const char* AlternativeMethod;
};
inline constexpr char RoomScript[]="BYOHRelationshipAdoptionHousePurchase";
inline constexpr std::array<Room,3> Rooms{{
    {91560,"WhiterunPlayerHouseChildBedroom","WhiterunPlayerHouseAlchemyLaboratory",
        "Whiterun_EnableChildBedroom","Whiterun_EnableChildBedroomAlternative"},
    {93149,"RiftenPlayerHouseDecorateChildRoom","RiftenPlayerHouseDecorateEnchanting",
        "Riften_EnableChildBedroom","Riften_EnableChildBedroomAlternative"},
    {93690,"MarkarthPlayerHouseDecorateChildRoom","MarkarthPlayerHouseDecorateAlchemy",
        "Markarth_EnableChildBedroom","Markarth_EnableChildBedroomAlternative"}
}};
constexpr const Room* FindRoom(uint32_t cell) noexcept
{
    for (const auto& room:Rooms) if (room.Cell==cell) return &room;
    return nullptr;
}
inline constexpr uint16_t ChildRoom=1,AlternativeRoom=2;
constexpr bool ValidRoom(uint32_t cell,uint16_t choice) noexcept
{return FindRoom(cell)&&(choice==ChildRoom||choice==AlternativeRoom);}
// RoomDoneFlags indexes in the actual native BYOHHouseScript, not a list
// of furniture objects or a replacement for the game's gradual furnishing.
inline constexpr uint32_t StewardMaster=0x305D;
// Native arrays have indices 0 (room 1A), 1 (room 1B), 2..12.
inline constexpr uint16_t StewardRoomCount=13;
constexpr bool ValidStewardOrder(uint32_t localPlot,uint16_t room) noexcept
{return FindPlot(localPlot)&&room>=1&&room<=StewardRoomCount;}
// Index is the actual room enable/master array index, not a crafted item ID.
inline constexpr uint16_t StewardPartLimit=128;
constexpr bool ValidStewardPart(uint32_t plot,uint16_t room,uint16_t index) noexcept
{return ValidStewardOrder(plot,room)&&index<StewardPartLimit;}
enum class PieceState:uint8_t {Unknown,Ready,Complete};
// Slot zero is the independent exterior list. The remaining slots are
// the original 13 room lists (one-based on the wire).
inline constexpr uint16_t StructureSlot=StewardRoomCount+1,RemodelSlot=StructureSlot+1,LayoutSlot=RemodelSlot+1,BenchSlot=LayoutSlot+1;
constexpr bool UsesBuildMaster(uint16_t slot) noexcept {return slot==StructureSlot||slot==LayoutSlot||slot==BenchSlot;}
constexpr bool ReversibleBuild(uint16_t slot) noexcept {return slot==LayoutSlot||slot==BenchSlot;}
constexpr bool ValidBuildPiece(uint32_t plot,uint16_t slot,uint16_t index) noexcept
{return FindPlot(plot)&&((slot<=StewardRoomCount&&index<StewardPartLimit)||
    ((UsesBuildMaster(slot)||slot==RemodelSlot)&&index<1024));}
// Only currently present positive facts; reversible bench switches and
// remodel are not ordinary saved construction additions.
constexpr bool ValidSavedBuildPiece(uint32_t plot,uint16_t slot,uint16_t index) noexcept
{
    return ValidBuildPiece(plot,slot,index)&&
        (slot<=StewardRoomCount||slot==StructureSlot||slot==LayoutSlot);
}
constexpr bool StructureStage(uint16_t stage) noexcept
{return stage==120||stage==130||(stage>=1010&&stage<=1120&&stage%10==0);}
constexpr bool NativeEstateStage(uint16_t stage) noexcept
{return stage==PlotPurchaseStage||StructureStage(stage);}
constexpr uint16_t FinishStage(uint32_t room) noexcept
{return static_cast<uint16_t>(1000+10*room);}
// BYOHHouseScript.BuildHousePart uses index 0 for the original small
// house (room ID 1), and the actual room ID for rooms 2..12.
constexpr uint32_t StructureRoomFlagIndex(uint32_t room) noexcept
{return room==1?0:room;}
constexpr bool RoomStarted(float flag) noexcept {return flag==1.f;}
constexpr bool RoomFinished(float flag) noexcept {return flag==1.f||flag==2.f||flag==3.f;}
enum class BuildState:uint8_t {Unknown,Ready,NeedsToken,Complete,Conflict};
// A saved positive furniture fact requires its actual enabled marker
// and exactly one corresponding original native token. Neither alone
// nor an ambiguous surplus is evidence for a new remote operation.
constexpr bool ConfirmedSavedFurniture(bool disabled,int64_t tokens) noexcept
{return !disabled&&tokens==1;}
constexpr BuildState ClassifyBuildPiece(bool disabled,int64_t tokens) noexcept
{
    if (tokens<0) return BuildState::Unknown;
    if (tokens>1||(disabled&&tokens)) return BuildState::Conflict;
    if (disabled) return BuildState::Ready;
    return tokens?BuildState::Complete:BuildState::NeedsToken;
}
constexpr BuildState ClassifyStructure(bool effects,bool stages,bool canBuild,bool transitionRecorded,
    int64_t tokens,bool roomTransition=false) noexcept
{
    if (tokens<0) return BuildState::Unknown;
    if (tokens>1) return BuildState::Conflict;
    // The original lower script enables geometry before setting the
    // room-specific globals and stage. Use the existing pending readback,
    // never finalize a token or dispatch the same partial transition.
    if (roomTransition&&!stages&&(effects||tokens==1||transitionRecorded)) return BuildState::Unknown;
    // Later construction can legitimately disable an earlier piece.
    if (tokens==1) return stages?BuildState::Complete:BuildState::Conflict;
    if (effects) return stages?BuildState::NeedsToken:BuildState::Conflict;
    // Do not re-run a recorded start/finish after later native changes.
    if (transitionRecorded) return BuildState::Conflict;
    return canBuild?BuildState::Ready:BuildState::Unknown;
}
// A saved structural fact is not proof that the receiver can craft it.
// A missing token for confirmed geometry is safe; a missing structure
// requires independently established native prerequisites.
constexpr BuildState ClassifySavedStructure(BuildState native,bool additiveCabin) noexcept
{
    return native==BuildState::Ready&&!additiveCabin?BuildState::Conflict:native;
}
// A layout selection from another ESS may fill only a known empty choice.
// Existing conflicting/partial choices are never replaced during recovery.
constexpr BuildState ClassifySavedLayout(BuildState native,bool knownEmpty) noexcept
{
    return native==BuildState::Ready&&!knownEmpty?BuildState::Conflict:native;
}
// Layout selection is reversible. Its native token is separate from the crafted recipe.
constexpr BuildState ClassifyLayout(bool effects,int64_t tokens) noexcept
{
    if (tokens<0) return BuildState::Unknown;
    if (tokens>1) return BuildState::Conflict;
    return effects&&tokens==1?BuildState::Complete:BuildState::Ready;
}
// Only a known reciprocal native recipe can authorize a bench switch.
constexpr BuildState ClassifyBench(bool effects,int64_t selected,int64_t opposite) noexcept
{
    if (selected<0||opposite<0) return BuildState::Unknown;
    if (selected>1||opposite>1) return BuildState::Conflict;
    if (effects) return selected==1&&opposite==0?BuildState::Complete:
        opposite==1?BuildState::NeedsToken:BuildState::Unknown;
    return selected==0&&opposite==1?BuildState::Ready:BuildState::Conflict;
}
constexpr BuildState ClassifyRemodel(bool remodeled,bool effects,bool ready,int64_t tokens) noexcept
{
    if (tokens<0) return BuildState::Unknown;
    if (tokens>1||(!remodeled&&tokens)) return BuildState::Conflict;
    if (remodeled) return effects?(tokens?BuildState::Complete:BuildState::NeedsToken):BuildState::Unknown;
    return ready?BuildState::Ready:BuildState::Unknown;
}
constexpr PieceState ClassifyStewardPiece(bool ordered,bool disabled,int64_t tokens) noexcept
{
    // Do not infer completion from an enabled marker alone. Preserve
    // existing tokens; never manufacture a second one or delete a surplus.
    if (!disabled&&tokens>0) return PieceState::Complete;
    if (ordered&&disabled&&(tokens==0||tokens==1)) return PieceState::Ready;
    return PieceState::Unknown;
}
// Original estate house/basement CELL identities. The actual trophy
// bases, linked markers and recipe lists are resolved by native scripts.
constexpr uint32_t PlotByInteriorCell(uint32_t local) noexcept
{
    switch(local)
    {
        case 0x2FEC:case 0x4849:return Plots[0].Quest;
        case 0x11CB3:case 0x15154:return Plots[1].Quest;
        case 0x16A56:case 0x16A55:return Plots[2].Quest;
        default:return 0;
    }
}
enum class TrophyState:uint8_t {Unknown,Deferred,Ready,Complete,Conflict};
constexpr TrophyState ClassifyTrophy(bool attached,bool destroyed,bool idleReady,bool initial,uint32_t matching,uint32_t other) noexcept
{
    if (!attached) return TrophyState::Deferred;
    if (matching==1&&!other&&destroyed&&idleReady) return TrophyState::Complete;
    if (!matching&&!other&&!destroyed&&initial) return TrophyState::Ready;
    if (other||matching>1) return TrophyState::Conflict;
    return TrophyState::Unknown;
}
// Exact native BYOHHouseScript paid resident effects. These automatic
// conditional properties are the game's existing resident/animal state.
struct ResidentBinding {const char* Method;const char* Property;bool Count;bool Permanent;};
inline constexpr std::array<ResidentBinding,6> Residents{{
    {"HireCarriageDriver","bBoughtCarriage",false,true},
    {"HireBard","bBoughtBard",false,false},
    {"BuyHorse","bBoughtHorse",false,false},
    {"BuyCow","numCows",true,false},
    {"BuyChicken","numChickens",true,false},
    {"BuyGarden","bBoughtGarden",false,true}
}};
constexpr const ResidentBinding* FindResident(uint16_t kind) noexcept
{return kind&&kind<=Residents.size()?&Residents[kind-1]:nullptr;}
constexpr bool ValidResident(uint32_t plot,uint16_t kind,uint16_t value) noexcept
{
    const auto* binding=FindResident(kind);
    return FindPlot(plot)&&binding&&value&&(binding->Count||value==1);
}
// A live bard dismissal is the one confirmed zero-valued resident
// result. It carries the actual bound actor; saved facts never use it.
inline constexpr uint16_t BardResident=2;
constexpr bool ValidLiveResident(uint32_t plot,uint16_t kind,uint16_t value,bool actor) noexcept
{
    return actor?FindPlot(plot)&&kind==BardResident&&value==0:ValidResident(plot,kind,value);
}
// The original garden/carriage purchases are positive permanent facts.
// A saved hire/count is not evidence that a later dismissal/death failed.
constexpr bool ValidSavedResident(uint32_t plot,uint16_t kind,uint16_t value) noexcept
{
    const auto* binding=FindResident(kind);
    return ValidResident(plot,kind,value)&&binding&&binding->Permanent;
}
enum class ResidentState:uint8_t {Unknown,Ready,Complete,Conflict};
constexpr ResidentState ClassifyResident(uint16_t current,uint16_t confirmed) noexcept
{
    if (!confirmed) return ResidentState::Unknown;
    if (current==confirmed) return ResidentState::Complete;
    if (uint32_t(current)+1==confirmed) return ResidentState::Ready;
    return ResidentState::Conflict;
}
constexpr ResidentState ClassifyLiveResident(uint16_t kind,uint16_t current,uint16_t confirmed,bool actor) noexcept
{
    if(actor&&kind==BardResident&&!confirmed)
        return current==0?ResidentState::Complete:current==1?ResidentState::Ready:ResidentState::Unknown;
    return actor?ResidentState::Unknown:ClassifyResident(current,confirmed);
}
inline constexpr uint16_t StewardHire=1,StewardDismiss=2;
constexpr bool ValidStewardChange(uint32_t plot,uint16_t action) noexcept
{return FindPlot(plot)&&(action==StewardHire||action==StewardDismiss);}
constexpr ResidentState ClassifySteward(uint32_t current,bool have,uint32_t actor,uint16_t action) noexcept
{
    if (!actor||bool(current)!=have) return ResidentState::Unknown;
    if (action==StewardHire)
        return current==actor?ResidentState::Complete:current?ResidentState::Conflict:ResidentState::Ready;
    if (action==StewardDismiss)
        return !current?ResidentState::Complete:current==actor?ResidentState::Ready:ResidentState::Conflict;
    return ResidentState::Unknown;
}
// Reconciliation exchanges present native ownership facts only. It never
// represents a revocation, a payment or a reversible selection.
enum HomeFact:uint16_t {OwnedCity=1,OwnedDecoration=2,OwnedPlot=3};
constexpr bool ValidHomeFact(uint32_t local,uint16_t fact) noexcept
{
    switch(fact)
    {
        case OwnedCity:return Find(local)!=nullptr;
        case OwnedDecoration:return FindDecoration(local,false)||FindDecoration(local,true);
        case OwnedPlot:return FindPlot(local)!=nullptr;
        default:return false;
    }
}
constexpr uint64_t PlotBit(const Plot* plot) noexcept
{
    static_assert(Houses.size()+Furniture.size()+Plots.size()<=64);
    for (uint32_t i=0;i<Plots.size();++i)
        if (&Plots[i]==plot) return uint64_t{1}<<(Houses.size()+Furniture.size()+i);
    return 0;
}
}
