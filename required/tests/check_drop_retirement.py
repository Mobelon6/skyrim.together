"""Execute the production retirement path with minimal native API stubs.
The fixture checks result/metadata semantics, not the Skyrim native ABI.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / "Code/client/Services/Generic/LiveDropClient.cpp").read_text(encoding="utf-8")
identity = source[source.index("bool MatchesIdentity("):source.index("uint32_t Count(")]
binding = source[source.index("bool MatchesBinding("):source.index("bool BindSaved(")]
retire = source[source.index("enum class Applied"):source.index("std::optional<Stack> FindStack(")]
fixture = r"""
#include <cassert>
#include <cstdint>
#include <climits>
#include <map>
#include <mutex>
#include <optional>
struct Base {uint32_t formID=7;};
struct Cell {uint32_t formID=9;bool IsAttached() const{return true;}};
enum class ExtraDataType{Count};
struct ExtraCount{int16_t count=3;};
struct Extra {int lock{};ExtraCount entry;void* GetByType(ExtraDataType){return &entry;}};
struct BSWriteLockGuard {explicit BSWriteLockGuard(int&){}};
struct ScopedExtraDataOverride {~ScopedExtraDataOverride(){}};
struct ScopedInventoryOverride {~ScopedInventoryOverride(){}};
namespace glm{struct vec3{float x,y,z;};}
using NiPoint3=glm::vec3;
struct GridCellCoords{int X,Y;static GridCellCoords CalculateGridCellCoords(float,float){return {};}};
struct ModManager{static ModManager* Get(){static ModManager m;return &m;}
 Cell* GetCellFromCoordinates(int,int,int*,bool){return nullptr;}};
extern void (*onMove)();
struct TESObjectREFR {
    uint32_t formID=0xff000001; Base* baseForm{}; Cell* cell{};
    bool deleted{},disabled{},disableWorks=true,deleteWorks=true,loading{},protectedItem{},loseWrite{};
    unsigned disableCalls{},deleteCalls{},changes{};
    Extra extra;
    static inline TESObjectREFR* byHandle{};
    static TESObjectREFR* GetByHandle(uint32_t h){return h==1?byHandle:nullptr;}
    unsigned rotations{};
    NiPoint3 position{},rotation{};unsigned updates{};
    void Update3DPosition(bool warp){assert(warp);++updates;worldPosition=position;if(onMove)onMove();}
    NiPoint3 worldPosition{};unsigned moves{};int* space{};
    TESObjectREFR* GetNiNode(){return this;}
    int* GetWorldSpace(){return space;}
    void MoveTo(Cell* c,NiPoint3 point){assert(c==cell);worldPosition=point;++moves;}
    void SetRotation(float,float,float){++rotations;}
    bool IsTemporary()const{return formID>=0xff000000;}
    bool IsDeleted()const{return deleted;}
    bool IsDisabled()const{return disabled;}
    bool IsStillLoading()const{return loading;}
    Cell* GetParentCellEx(){return cell;}
    Extra* GetExtraDataList(){return &extra;}
    void DisableImpl(){++disableCalls;if(disableWorks)disabled=true;}
    bool MarkChanged(uint32_t){++changes;if(loseWrite)extra.entry.count=3;return true;}
};
struct TESForm {static TESObjectREFR* Get(){return byId;} static inline TESObjectREFR* byId{}; static TESObjectREFR* GetById(uint32_t id){return byId&&byId->formID==id?byId:nullptr;} };
template<class T>T* Cast(TESObjectREFR* r){return r;}
struct LiveDropWire{
    enum{None,Held,Released,PlacedReleased};uint32_t Remaining=3,Cell=9,World=0,Motion=Held;
    uint64_t Token=1;struct {float x{},y{},z{};} Position;float X{},Y{},Z{};
};
struct Stack{LiveDropWire Wire;uint32_t Handle=1,Form=0xff000001,Base=7,Count=3;};
struct DropBinding{uint32_t Form=0xff000001,Base=7,Cell=9,Count=3,Target=UINT32_MAX;};
namespace STMCoSave{constexpr uint32_t NoDropTarget=UINT32_MAX;}
bool putWorks=true;
unsigned bindingPutCalls{};
DropBinding persisted{};
bool PutBinding(const DropBinding* d){++bindingPutCalls;if(!putWorks)return false;persisted=*d;return true;}
template<class T>T API(const char*){return &PutBinding;}
struct PapyrusService { bool available{};bool Get(const char*,const char*){return available;} };
using PlayerCharacter=TESForm;
uint32_t grabbed{};
uint32_t GrabbedHandle(TESObjectREFR&){return grabbed;}
struct World {
    unsigned epoch=1;
    World& GetRunner(){return *this;}
    unsigned WorldTicket(){return epoch;}
    bool AllowsWorldTicket(unsigned ticket){return ticket==epoch;}
    World& GetTransport(){return *this;}
    bool IsOnline(){return true;}
    bool IsLoadingSave(){return false;}
    World& GetModSystem(){return *this;}
    unsigned GetGameId(unsigned id){return id;}
    PapyrusService service;static World& Get(){static World w;return w;}World& ctx(){return *this;}template<class T>T& at(){return service;} };
struct GameVM {void* virtualMachine{};static inline GameVM* current{};static GameVM* Get(){return current;}};
void (*onMove)()=nullptr;
template<class R,class T,class... Args>struct PapyrusFunction {
void operator()(T*,float,float,float){if(onMove)onMove();}
explicit PapyrusFunction(bool b){assert(b);}void operator()(T* r){++r->deleteCalls;if(r->deleteWorks)r->deleted=true;}};
uint32_t Count(TESObjectREFR* r){return static_cast<uint32_t>(r->extra.entry.count);}
bool Protected(TESObjectREFR* r){return r->protectedItem;}
std::mutex guard;
std::map<uint64_t,Stack> stacks;
std::map<uint64_t,bool> restoredReports;
unsigned bindingUpdates{};
uint32_t savedCount=3;
void UpdateBindingCount(uint32_t,uint64_t,uint32_t count){++bindingUpdates;savedCount=count;}
namespace spdlog {template<class...Args>void debug(Args...){}}
"""
main = r"""
int main(){
    Base base; Cell cell;TESObjectREFR r; r.baseForm=&base;r.cell=&cell;
    TESObjectREFR::byHandle=&r;TESForm::byId=&r;
    Stack s;DropBinding d;GameVM vm;vm.virtualMachine=&vm;GameVM::current=&vm;
    stacks.emplace(1,s);restoredReports.emplace(1,false);
    auto& world=World::Get();world.service.available=true;
    LiveDropWire pose;
    onMove=[](){++World::Get().epoch;};
    assert(PositionStack(world,pose)==Applied::Conflict&&!r.rotations);
    onMove=[](){grabbed=1;};
    assert(PositionStack(world,pose)==Applied::Conflict&&!r.rotations);
    grabbed=0;
    onMove=[](){stacks.clear();};
    assert(PositionStack(world,pose)==Applied::Conflict&&!r.rotations);
    stacks.emplace(1,s);onMove=nullptr;
    assert(PositionStack(world,pose)==Applied::Done&&!r.rotations&&r.updates==4);
    assert(!r.moves);pose.Position.x=100;
    assert(PositionStack(world,pose)==Applied::Done&&!r.moves&&r.worldPosition.x==100);
    pose.Motion=LiveDropWire::PlacedReleased;pose.Position.x=104;
    int space=1;r.space=&space;assert(!CorrectLoosePose(&r,pose));r.space=nullptr;
    assert(CorrectLoosePose(&r,pose)&&r.moves==1&&r.worldPosition.x==104);
    world.service.available=false;
    auto pending=[&]{assert(stacks.at(1).Count==3&&savedCount==3&&bindingUpdates==0&&restoredReports.contains(1));};
    assert(Retire(1,0)==Applied::Unavailable&&r.disableCalls==0&&r.deleteCalls==0);pending();
    World::Get().service.available=true;vm.virtualMachine=nullptr;
    assert(Retire(1,0)==Applied::Unavailable&&r.disableCalls==0&&r.deleteCalls==0);pending();
    vm.virtualMachine=&vm;r.disableWorks=false;
    assert(Retire(1,0)==Applied::Unavailable&&r.disableCalls==1&&r.deleteCalls==0&&!r.disabled);pending();
    r.disableWorks=true;r.deleteWorks=false;
    assert(Retire(1,0)==Applied::Unavailable&&r.disabled&&!r.deleted&&r.disableCalls==2&&r.deleteCalls==1);pending();
    assert(!MatchesBinding(&r,d));d.Target=0;assert(MatchesBinding(&r,d));
    r.deleteWorks=true;assert(Retire(1,0)==Applied::Done&&r.deleted&&r.disableCalls==2&&r.deleteCalls==2);
    assert(stacks.at(1).Count==0&&savedCount==0&&bindingUpdates==1&&!restoredReports.contains(1));
    assert(!Resolve(s)&&ResolveRetirement(s)==&r);
    assert(Retire(1,0)==Applied::Done&&r.deleteCalls==2&&bindingUpdates==1);
    // Exact deleted identity can confirm a previous attempt after handle loss.
    TESObjectREFR::byHandle=nullptr;assert(ResolveRetirement(s)==&r);
    stacks.at(1)=s;assert(Retire(1,0)==Applied::Done&&r.deleteCalls==2);
    r.deleted=false;assert(!ResolveRetirement(s));
    stacks.at(1)=s;savedCount=3;
    assert(Retire(1,0)==Applied::Unavailable&&savedCount==3);
    TESObjectREFR::byHandle=&r; r.formID=0xff000002;assert(!ResolveRetirement(s));
    assert(Retire(1,0)==Applied::Unavailable&&savedCount==3);
    r.formID=s.Form;r.disabled=false;
    r.protectedItem=true;assert(Retire(1,0)==Applied::Conflict&&savedCount==3);
    r.protectedItem=false;
    r.loseWrite=true;
    const auto beforeUpdates=bindingUpdates;
    assert(Retire(1,2)==Applied::Unavailable&&r.extra.entry.count==3&&savedCount==3&&bindingUpdates==beforeUpdates);
    r.loseWrite=false;
    assert(Retire(1,2)==Applied::Done&&r.extra.entry.count==2&&r.changes==2&&savedCount==2);
    // A positive pending target already materialized in the exact ESS
    // must not be debited again or discarded as an unrelated count.
    d.Target=2;
    putWorks=false;
    assert(ReconcileSavedBinding(&r,d)==SavedBindingState::Unavailable&&d.Count==3&&d.Target==2);
    putWorks=true;
    assert(ReconcileSavedBinding(&r,d)==SavedBindingState::Matched&&d.Count==2&&d.Target==UINT32_MAX);
    assert(persisted.Count==2&&persisted.Target==UINT32_MAX&&r.extra.entry.count==2&&bindingPutCalls==2);
    d.Count=3;d.Target=1;
    assert(ReconcileSavedBinding(&r,d)==SavedBindingState::Conflict&&bindingPutCalls==2);
    d.Target=2;r.formID=0xff000002;
    assert(ReconcileSavedBinding(&r,d)==SavedBindingState::Conflict&&bindingPutCalls==2);
    r.formID=s.Form;r.protectedItem=true;
    assert(ReconcileSavedBinding(&r,d)==SavedBindingState::Conflict&&bindingPutCalls==2);
    r.protectedItem=false;d.Target=0;
    assert(ReconcileSavedBinding(&r,d)==SavedBindingState::Conflict&&bindingPutCalls==2);
    d.Target=UINT32_MAX;
    assert(ReconcileSavedBinding(&r,d)==SavedBindingState::Conflict&&bindingPutCalls==2);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp, "retire.cpp")
    motion=source[source.index("std::optional<Stack> FindStack("):source.index("bool CapturePose(")]
    motion+=source[source.index("bool CorrectLoosePose("):source.index("\n}\n}",source.index("Applied PositionStack("))+2]
    src.write_text(fixture + identity + binding + retire + motion + main, encoding="utf-8")
    exe = Path(tmp, "retire")
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS native drop retirement keeps pending identity on missing/unconfirmed result; confirmed and partial paths")


# Actual recovery-report adapter and Update: steady idle must not enumerate
# ECS actors; native recovery uses the existing 250 ms retry cadence.
report = source[source.index("void ReportRestoredDrops("):source.index("\n}\n}\n\nvoid Update(World& world)",source.index("void ReportRestoredDrops("))+2]
update = source[source.index("void Update(World& world)"):source.index("void ForgetNative(")]
code = r"""
#include <cassert>
#include <cstdint>
#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <vector>
#include <utility>
struct Clock {
 using time_point=std::chrono::steady_clock::time_point;
 static inline time_point current= time_point{}+std::chrono::seconds(1);
 static time_point now(){return current;}
};
struct Cell{uint32_t formID=9;bool attached=true;bool IsAttached(){return attached;}};
struct TESObjectREFR{
 Cell* cell{};bool disabled{},protectedItem{};uint32_t count=3;
 Cell* GetParentCellEx(){return cell;}bool IsDisabled(){return disabled;}
 static TESObjectREFR* GetByHandle(uint32_t){return nullptr;}
};
struct PlayerCharacter:TESObjectREFR {
 uint32_t formID=0x14;
 static inline PlayerCharacter* current{};
 static PlayerCharacter* Get(){return current;}
};
struct LiveDropWire {
 enum{Restore=1,Held,Settling,Released};
 uint64_t Token{};unsigned Motion{};
};
struct Stack{LiveDropWire Wire{};uint32_t Handle{},Form{},Base{},Count{};};
std::mutex guard;
std::map<uint64_t,Stack> stacks;
std::map<uint64_t,bool> restoredReports;
std::map<uint64_t,uint32_t> pendingCounts;
std::map<uint64_t,LiveDropWire> pendingPoses;
std::vector<std::pair<uint32_t,uint64_t>> restoreCandidates;
size_t restoreCursor{};
uint32_t restoredCell{};
bool wasOnline{};
uint64_t moving{};
Clock::time_point nextMotion{},settleUntil{},nextPending{};
std::map<uint32_t,TESObjectREFR*> refs;
unsigned resolutions{};
TESObjectREFR* Resolve(const Stack& s){++resolutions;auto it=refs.find(s.Form);return it==refs.end()?nullptr:it->second;}
bool Protected(TESObjectREFR* ref){return ref->protectedItem;}
uint32_t Count(TESObjectREFR* ref){return ref->count;}
struct RequestInventoryChanges {
 uint32_t ServerId{},OwnershipEpoch{};
 LiveDropWire Ground{};
 struct{uint32_t BaseId{};} Item;
};
struct FormIdComponent{uint32_t Id{};};struct LocalComponent{};
struct Transport{
 bool online=true,session=false,sendOK=true;
 std::vector<RequestInventoryChanges> sent;
 bool IsOnline(){return online;}bool HasWorldSession(){return session;}
 bool Send(const RequestInventoryChanges& r){if(!sendOK)return false;sent.push_back(r);return true;}
};
struct Mods{bool GetServerModId(uint32_t base,uint32_t& result){result=base;return base!=0;}};
struct World{
 unsigned scans{};bool assigned=true,loading=false;
 Transport t;Mods mods;FormIdComponent local{0x14};
 bool IsLoadingSave(){return loading;}
 Transport& GetTransport(){return t;}Mods& GetModSystem(){return mods;}
 template<class... T>std::vector<int> view(){++scans;return {1};}
 template<class T>T& get(int){return local;}
};
namespace OwnershipSystem{
 struct Owner{uint32_t ServerId=2,OwnershipEpoch=8;};
 std::optional<Owner> GetOutgoingOwnership(World& w,int,bool){if(w.assigned)return Owner{};return {};}
}
void Clear(){stacks.clear();restoredReports.clear();pendingCounts.clear();pendingPoses.clear();restoredCell=0;wasOnline=false;nextPending={};}
void RestoreSavedCell(World&,PlayerCharacter& player,bool,bool){
 restoredCell=player.cell?player.cell->formID:0;
}
unsigned countRetries{};
void ApplyRemaining(uint64_t,uint32_t){++countRetries;}
void AdvanceHand(World&,Clock::time_point){}
void ReceiveMotion(const LiveDropWire&){}
void TrackPlaced(World&,PlayerCharacter&,TESObjectREFR*,uint32_t,Clock::time_point){}
uint32_t GrabbedHandle(PlayerCharacter&){return 0;}
LiveDropWire DescribePickup(TESObjectREFR*){return {};}
bool SendPose(World&,PlayerCharacter&,uint64_t,unsigned){return true;}
""" + report + update + r"""
int main(){
 World w;Cell cell,other{10};PlayerCharacter player;player.cell=&cell;
 PlayerCharacter::current=&player;
 // Idle online frames, including a scheduled retry, don't scan actors.
 Update(w);Clock::current+=std::chrono::milliseconds(250);Update(w);
 assert(w.scans==0&&resolutions==0&&w.t.sent.empty());
 TESObjectREFR item;item.cell=&cell;refs[101]=&item;
 stacks[1]={{1,0},1,101,7,3};restoredReports[1]=false;
 Update(w);assert(w.scans==0); // no extra retry between pending ticks
 Clock::current+=std::chrono::milliseconds(250);w.assigned=false;Update(w);
 assert(w.scans==1&&resolutions==0&&restoredReports.contains(1));
 Clock::current+=std::chrono::milliseconds(250);w.assigned=true;w.t.sendOK=false;Update(w);
 assert(w.scans==2&&resolutions==1&&restoredReports.contains(1));
 Update(w);assert(w.scans==2);
 Clock::current+=std::chrono::milliseconds(250);w.t.sendOK=true;Update(w);
 assert(w.scans==3&&w.t.sent.size()==1&&w.t.sent[0].Ground.Token==1&&
     w.t.sent[0].Ground.Motion==LiveDropWire::Restore&&restoredReports.empty());
 Clock::current+=std::chrono::milliseconds(250);Update(w);assert(w.scans==3);
 // A changed cell is handled in the same frame rather than waiting.
 stacks[2]={{2,0},2,101,7,3};restoredReports[2]=false;item.cell=&other;player.cell=&other;
 Update(w);assert(w.scans==4&&w.t.sent.size()==2&&w.t.sent.back().Ground.Token==2);
 // A known remaining-count update takes priority over a restored report.
 stacks[3]={{3,0},3,101,7,3};restoredReports[3]=false;pendingCounts[3]=2;
 Clock::current+=std::chrono::milliseconds(250);Update(w);
 assert(w.scans==5&&w.t.sent.size()==2&&countRetries==1&&restoredReports.contains(3));
 pendingCounts.clear();item.count=2;
 Clock::current+=std::chrono::milliseconds(250);Update(w);
 assert(w.t.sent.size()==2&&restoredReports.contains(3));
 item.count=3;item.protectedItem=true;
 Clock::current+=std::chrono::milliseconds(250);Update(w);
 assert(w.t.sent.size()==2&&restoredReports.contains(3));
 item.protectedItem=false;
 Clock::current+=std::chrono::milliseconds(250);Update(w);
 assert(w.t.sent.size()==3&&restoredReports.empty());
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"restore_idle.cpp");src.write_text(code)
    exe=Path(tmp,"restore_idle")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS restored drop reports skip idle actor scan, retry on existing cadence and preserve native/ownership checks")


# QA-01 F: execute the real physical item postcondition with native
# metadata observation modeled. This deliberately does not assert ABI.
physical=source[source.index("bool SamePhysicalItem("):source.index("bool MatchesBinding(")]
physical_test=r"""
#include <cassert>
#include <cstdint>
#include <string>
struct GameId{
 uint32_t BaseId{},ModId{};
 explicit operator bool()const{return BaseId||ModId;}
 bool operator==(const GameId&)const=default;
};
struct Inventory{
 struct Entry{
  GameId BaseId{};
  bool IsQuestItem{},ExtraWorn{},ExtraWornLeft{},known=true;
  int32_t Count{};float ExtraHealth{},ExtraCharge{};bool chargePresent{};
  int enchant{},poison{},soul{};
  std::string name;
  bool CanBeMerged(const Entry& rhs)const{
   return known&&rhs.known&&BaseId==rhs.BaseId&&IsQuestItem==rhs.IsQuestItem&&
       ExtraWorn==rhs.ExtraWorn&&ExtraWornLeft==rhs.ExtraWornLeft&&
       ExtraHealth==rhs.ExtraHealth&&ExtraCharge==rhs.ExtraCharge&&chargePresent==rhs.chargePresent&&
       enchant==rhs.enchant&&poison==rhs.poison&&soul==rhs.soul&&name==rhs.name;
  }
 };
};
bool ComparableSharedItem(const Inventory::Entry& e,bool corpse){return e.BaseId&&e.known&&(corpse||(!e.ExtraWorn&&!e.ExtraWornLeft));}
struct Mods{
 bool GetServerModId(uint32_t form,GameId& id){id={form&0xffffffu,0};return form!=0;}
 uint32_t GetGameId(const GameId& id){return id.BaseId;}
};
struct World{Mods mods;static World& Get(){static World w;return w;}Mods& GetModSystem(){return mods;}};
struct Base{uint32_t formID=7;};
struct TESObjectREFR{
 Base* baseForm{};Inventory::Entry* extra{};
 Inventory::Entry* GetExtraDataList(){return extra;}
 static void GetItemFromExtraData(Inventory::Entry& e,Inventory::Entry* raw){
  assert(e.BaseId); // production reader must be given the native base
  const auto id=e.BaseId;e=*raw;e.BaseId=e.known?id:GameId{};
 }
};
"""+physical+r"""
int main(){
 Base base;TESObjectREFR ref{&base};
 Inventory::Entry expected{};expected.BaseId={7,0};expected.Count=-3;
 assert(SamePhysicalItem(&ref,expected));
 expected.ExtraHealth=1.5f;assert(!SamePhysicalItem(&ref,expected));
 auto actual=expected;actual.Count=3;ref.extra=&actual;
 assert(SamePhysicalItem(&ref,expected));
 expected.ExtraWorn=true;assert(SamePhysicalItem(&ref,expected)); // only actor worn state ignored
 actual.ExtraHealth=1.f;assert(!SamePhysicalItem(&ref,expected));actual.ExtraHealth=expected.ExtraHealth;
 actual.poison=1;assert(!SamePhysicalItem(&ref,expected));actual.poison=0;
 actual.enchant=1;assert(!SamePhysicalItem(&ref,expected));actual.enchant=0;
 actual.soul=1;assert(!SamePhysicalItem(&ref,expected));actual.soul=0;
 actual.chargePresent=true;assert(!SamePhysicalItem(&ref,expected));actual.chargePresent=false;
 actual.name="other";assert(!SamePhysicalItem(&ref,expected));actual.name.clear();
 actual.known=false;assert(!SamePhysicalItem(&ref,expected));actual.known=true;
 actual.IsQuestItem=true;assert(!SamePhysicalItem(&ref,expected));actual.IsQuestItem=false;
 base.formID=0x02000007;assert(!SamePhysicalItem(&ref,expected));
 base.formID=7;expected.BaseId={8,0};assert(!SamePhysicalItem(&ref,expected));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    cpp=Path(tmp,"physical.cpp");cpp.write_text(physical_test)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
assert source.count("!SamePhysicalItem(ref,item)")==2
print("PASS drop identity postcondition: mapped native base and represented extras, no count/worn conflation")


# The exact already-materialized positive target is reconciled both on
# current-cell recovery and on an actual pickup before the first update.
pickup=source[source.index("LiveDropWire DescribePickup("):source.index("void ObservedPickup(")]
restore=source[source.index("bool RestoreCandidate("):source.index("void RestoreSavedCell(")]
assert "ReconcileSavedBinding(ref,d)!=SavedBindingState::Matched" in pickup
assert "Count(ref)==s.Count?s.Wire:LiveDropWire{}" in pickup
assert restore.index("ReconcileSavedBinding(ref,d)")<restore.index("BindSaved(world,ref,d)")
assert "if(!online&&d.Target==STMCoSave::NoDropTarget)return true; // target already present" in restore
print("PASS drop recovery routing: already applied exact target finalized before restored reporting or pickup")

# Compile the production waiting component with deterministic inventory and wire types.
waiting=(Path(sys.argv[1])/"Code/client/Components/WaitingFor3D.h").read_text()
queue_fixture=r"""
#include <cassert>
#include <vector>
#include <cstdint>
template<class T>using Vector=std::vector<T>;
struct Entry{int Count=-3;int base=1;bool CanBeMerged(const Entry& e)const{return base==e.base;}};
struct Inventory{
    Vector<Entry> Entries{{6}};
    void AddOrRemoveEntry(Entry item){Entries.front().Count+=item.Count;}
};
struct CharacterSpawnRequest{bool IsPlayer=true;Inventory InventoryContent;};
struct NotifyEquipmentChanges{};
struct LiveDropWire{
    uint64_t Token=1;
    unsigned Remaining=3,PreviousRemaining=0,Cell=1,World=0;
    enum{None,Held,Settling,Released};int Motion=None,x=0;
    bool ValidPlacement()const{return Token && Cell;}
};
struct NotifyInventoryChanges{bool Drop=true;LiveDropWire Ground;Entry Item;};
""" + waiting[waiting.index("struct WaitingFor3D"):] + r"""
int main(){
    WaitingFor3D state(CharacterSpawnRequest{});
    auto& count=state.SpawnRequest.InventoryContent.Entries.front().Count;
    auto& queue=state.PendingDrops;
    NotifyInventoryChanges drop;
    state.ApplyInventoryChange(drop);
    state.ApplyInventoryChange(drop);
    assert(queue.size()==1 && count==6);
    auto pose=drop.Ground;pose.Motion=LiveDropWire::Released;pose.x=42;
    assert(state.UpdatePendingDrop(pose) && queue.front().Ground.x==42);
    auto pickup=drop.Ground;pickup.PreviousRemaining=3;pickup.Remaining=2;
    assert(state.UpdatePendingDrop(pickup) && count==5 && queue.front().Item.Count==-2);
    assert(state.UpdatePendingDrop(pickup) && count==5);
    assert(count+queue.front().Item.Count==3);
    pickup.PreviousRemaining=2;pickup.Remaining=0;
    assert(state.UpdatePendingDrop(pickup) && count==3 && queue.empty());
    assert(!state.UpdatePendingDrop(pose));
    state.ApplyInventoryChange(drop);
    NotifyInventoryChanges debit;debit.Drop=false;debit.Item.Count=-1;
    count=6;state.ApplyInventoryChange(debit);
    assert(queue.empty() && count==2);
    count=6;state.SpawnRequest.IsPlayer=false;state.ApplyInventoryChange(drop);
    assert(queue.empty() && count==3);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    cpp=Path(tmp,"waiting.cpp");exe=Path(tmp,"waiting")
    cpp.write_text(queue_fixture)
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS loading player drop reservation, duplicate, release, partial/full pickup and conflicting debit")

# Actual settling and phase/identity code, with engine and network types stubbed.
tree=Path(sys.argv[1])/"Code"
wire=(tree/"encoding/Structs/LiveDropWire.h").read_text()
motion=(tree/"client/Components/CorpseMotion.h").read_text()
loose=source[source.index('bool Loose('):source.index('void TrackPlaced(')]
probe=motion.replace('#pragma once','')+r"""
#include <cassert>
struct GameId{uint32_t ModId,BaseId;};
struct Wire{
 uint64_t Token{};
"""+wire[wire.index('    enum Phase'):wire.index('    bool operator==')]+r"""
};
struct Base{unsigned formType=46;};
struct TESObjectREFR{
 Base* baseForm;bool temp{},quest{};
 bool IsTemporary(){return temp;}bool IsDeleted(){return false;}
 bool IsDisabled(){return false;}bool IsStillLoading(){return false;}
 bool GetNiNode(){return true;}
};
bool Protected(TESObjectREFR* r){return r->quest;}
"""+loose+r"""
int main(){
 CorpseMotion m;
 assert(!m.Observe(100,0,0,120));
 assert(!m.Observe(600,0,0,40));
 assert(!m.Observe(800,0,0,41));
 assert(m.Observe(1000,0,0,40));
 assert(!m.RepairDue(1100,1,true));
 assert(!m.RepairDue(1800,1,false));
 assert(!m.RepairDue(1900,1,true));
 assert(!m.Observe(3000,0,0,40));
 assert(!m.RepairDue(3000,1,true));
 assert(m.RepairDue(3400,1,true));
 assert(!m.RepairDue(3450,1,true));
 assert(!m.Observe(3500,20,0,40));
 assert(m.Observe(3900,20,0,40));
 assert(!m.RepairDue(4000,1,true));
 assert(!m.RepairDue(4100,2,true));
 assert(m.RepairDue(5600,2,true));
 assert(!m.Observe(5700,NAN,0,0));
 assert(!m.RepairDue(8000,3,true));
 Wire w;w.Token=(uint64_t(312)<<32)|0x1234;
 assert(w.PlacedId().ModId==312&&w.PlacedId().BaseId==0x1234);
 for(unsigned i=0;i<256;++i){w.Motion=i;assert(w.IsPlaced()==(i>=5&&i<=7));}
 Base b;TESObjectREFR r{&b};assert(Loose(&r));r.temp=true;assert(!Loose(&r));
 r.temp=false;r.quest=true;assert(!Loose(&r));r.quest=false;
 b.formType=43;assert(!Loose(&r));b.formType=28;assert(!Loose(&r));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/"motion"
    subprocess.run(["g++","-x","c++","-std=c++20","-Wall","-Werror","-","-o",str(exe)],input=probe,text=True,check=True)
    subprocess.run([str(exe)],check=True)
print("PASS corpse settling, placed ID, phase isolation, native placed item scope")

# Use the actual interpolation code with the same phase values as on the wire.
blend=r"""
#include <cassert>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
using Clock=std::chrono::steady_clock;
struct GameId{uint32_t a{},b{};bool operator==(const GameId&)const=default;};
struct LiveDropWire {
    uint64_t Token{};unsigned Cell{},World{},Remaining{};
    struct {float x{},y{},z{};}Position;
    float X{},Y{},Z{};
"""+wire[wire.index('    enum Phase'):wire.index('    bool operator==')]+r"""
};
"""
blend+=source[source.index('struct HandMotion'):source.index('HandMotion hand;')]+r"""
int main(){
 using namespace std::chrono_literals;
 Clock::time_point now{};HandMotion h;
 LiveDropWire a{};a.Motion=LiveDropWire::PlacedHeld;a.Token=77;a.Z=3.1f;
 h.Push(a,{},1,now);auto b=a;b.Position.x=100;b.Z=-3.1f;
 h.Push(b,{},1,now+50ms);
 auto c=h.Sample(now+75ms);
 assert(std::abs(c.Position.x-50)<.01f&&std::abs(c.Z)>3);
 assert(h.Sample(now+101ms).Position.x==100);
 LiveDropWire drop=b;drop.Motion=LiveDropWire::Released;h.Release(drop);assert(h.Pending);
 h.Release(b);assert(!h.Pending);
 h.Push(a,{},1,now);h.Push(b,{},2,now+10ms);
 assert(h.Sample(now+11ms).Position.x==100);
 h.Push(a,{},2,now+300ms);assert(h.Sample(now+301ms).Position.x==0);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"hand.cpp";src.write_text(blend)
    exe=Path(d)/"hand"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS remote hand interpolation, shortest rotation, stale world, release and no extrapolation")
