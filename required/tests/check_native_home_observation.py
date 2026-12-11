"""Exercise production decoration and lumber-observation helpers with engine stubs."""
from pathlib import Path
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / "Code/client/Games/Misc/BSScript.cpp").read_text(encoding="utf-8")
markers = source[source.index("NativeHomePurchase::State ReadDecor("):source.index("\nTESQuest* HouseQuest()")]
observe = source[source.index("bool HomeFrameIs("):source.index("// Resolve the actual installed original native recipe/list/holding")]
# In the real hook, the observation must precede the original VM call and
# no VM frame may be read after it; only the accepted result is published.
start = source.index("BSScript::CallResult TP_MAKE_THISCALL(HookRewardNativeCall,")
hook = source[start:source.index("\n    return result;\n}",start)]
call = hook.index("result=TiltedPhoques::ThisCall(s_nativeCall,")
assert hook.index("const bool lumberChanged=ObserveLumberUpdate(") < call
assert "if (lumberChanged&&result==BSScript::CallResult::kCompleted)" in hook[call:]
assert "RewardStack**" not in hook[call:]

fixture = r"""
#include <cassert>
#include <atomic>
#include <cstdint>
#include <strings.h>
#define _stricmp strcasecmp
struct TESObjectREFR {
    bool disabled{},works=true;
    unsigned calls{};
    bool IsDisabled()const{return disabled;}
    void EnableImpl(){++calls;if(works)disabled=false;}
    void DisableImpl(){++calls;if(works)disabled=true;}
};
struct TESForm {
    static inline TESForm* found{};
    static TESForm* GetById(uint32_t){return found;}
};
struct TESQuest:TESForm{};
template<class T>T* Cast(TESForm* f){return static_cast<T*>(f);}
namespace CityHouseBinding {
struct Decoration {uint32_t Parent=1,OldMarker=2;bool Hide=false;};
constexpr uint32_t StewardMaster=3;
}
namespace NativeHomePurchase {
enum class State{Unknown,Unowned,Owned};
State ownership=State::Owned;
State Read(uint32_t){return ownership;}
}
struct DecorRefs{TESObjectREFR* Marker{};TESObjectREFR* Old{};};
DecorRefs refs;
DecorRefs GetDecorRefs(const CityHouseBinding::Decoration&){return refs;}
struct World {
    static inline bool exists=true,loading=false;
    static bool Exists(){return exists;}
    static World& Get(){assert(exists);static World w;return w;}
    bool IsLoadingSave(){return loading;}
};
struct Dlc{bool loaded=true;bool IsLoaded(){return loaded;}uint32_t GetFormId(uint32_t id){return id;}};
struct ModManager {Dlc dlc;static ModManager* Get(){static ModManager m;return &m;}Dlc* GetByName(const char*){return &dlc;}};
namespace BSScript {struct IVirtualMachine{};}
struct String {const char* text{};const char* AsAscii(){return text;}};
struct NativeDescriptor {
    String script{"BYOHHouseBuildingScript"},method{"UpdateLogCount"};uint32_t argc{};
    uint32_t GetParamCount(){return argc;}
    String& GetObjectTypeName(){return script;}
    String& GetName(){return method;}
};
struct RewardFrame{void* Parent{};RewardFrame* Previous{};NativeDescriptor* Function{};TESForm* Self{};};
struct RewardStack{RewardFrame* Top{};};
std::atomic<const void*> s_stewardSetValueNative{};
constexpr uint32_t kQuestType=77;
void* HomeForm(BSScript::IVirtualMachine* vm,TESForm* form,uint32_t){return vm?form:nullptr;}
"""
main = r"""
int main(){
    using S=NativeHomePurchase::State;
    CityHouseBinding::Decoration d;
    TESObjectREFR marker{true,false},old;
    refs={&marker,&old};
    assert(!ApplyKnownDecoration(d)&&marker.calls==1&&old.calls==0);
    marker.works=true;old.works=false;
    assert(!ApplyKnownDecoration(d)&&!marker.disabled&&!old.disabled&&old.calls==1);
    assert(ReadDecor(d)==S::Unknown);
    marker.disabled=true;old.works=true;
    assert(ApplyKnownDecoration(d)&&ReadDecor(d)==S::Owned);
    d.Hide=true;d.OldMarker=0;refs.Old=nullptr;
    assert(ApplyKnownDecoration(d)&&marker.disabled);
    NativeHomePurchase::ownership=S::Unknown;d.Hide=false;
    assert(!ApplyKnownDecoration(d)&&marker.disabled);
    NativeHomePurchase::ownership=S::Owned;d.OldMarker=2;
    assert(!ApplyKnownDecoration(d)&&marker.disabled);
    TESQuest master;BSScript::IVirtualMachine vm;NativeDescriptor fn;
    RewardStack stack;RewardFrame caller{&stack,nullptr,&fn,&master},native{&stack,&caller};
    stack.Top=&native;auto* arg=&stack;
    const void* callback=&fn;s_stewardSetValueNative.store(callback);
    TESForm::found=&master;
    assert(ObserveLumberUpdate(callback,&arg,&vm));
    assert(!ObserveLumberUpdate(nullptr,&arg,&vm));
    assert(!ObserveLumberUpdate(&native,&arg,&vm));
    assert(!ObserveLumberUpdate(callback,nullptr,&vm));
    assert(!ObserveLumberUpdate(callback,&arg,nullptr));
    caller.Parent=&native;assert(!ObserveLumberUpdate(callback,&arg,&vm));caller.Parent=&stack;
    fn.argc=1;assert(!ObserveLumberUpdate(callback,&arg,&vm));fn.argc=0;
    fn.method.text="OtherMethod";assert(!ObserveLumberUpdate(callback,&arg,&vm));fn.method.text="UpdateLogCount";
    caller.Self=nullptr;TESForm::found=nullptr;assert(!ObserveLumberUpdate(callback,&arg,&vm));
    TESForm::found=&master;caller.Self=&master;
    World::loading=true;assert(!ObserveLumberUpdate(callback,&arg,&vm));World::loading=false;
    World::exists=false;assert(!ObserveLumberUpdate(callback,&arg,&vm));World::exists=true;
    const bool observed=ObserveLumberUpdate(callback,&arg,&vm);
    stack.Top=nullptr;arg=nullptr;assert(observed);
    assert(!ObserveLumberUpdate(callback,&arg,&vm));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"home.cpp");src.write_text(fixture+markers+observe+main,encoding="utf-8")
    exe=Path(tmp,"home")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS decoration native readback and pre-call lumber observation")


# QA-01 C: execute actual candidate gates with VM stubs, including all
# three positive routes and identity refusals. Native handle resolution
# must not run for unrelated inventory callers.
city = source[source.index("uint32_t CityCharge("):source.index("// CommonLibSSE-NG Object::DecRef")]
lumber = source[source.index("bool NativeHomePurchase::IsLumberForm("):source.index("std::optional<uint32_t> NativeHomePurchase::ReadLumber(")]
code = r"""
#include <cassert>
#include <cstdint>
#include <strings.h>
#define _stricmp strcasecmp
enum class FormType:uint32_t {QuestItem=77};
constexpr uint32_t kQuestType=77,kInfoType=76,kCellType=60;
struct Actor{static constexpr uint32_t Type=62;};
struct TESForm{uint32_t formID{};FormType formType{};};
struct TESQuest:TESForm{};
struct Object {uint64_t handle{};uint64_t GetHandle(){return handle;}};
struct Variable{Object* object{};Object* GetObject() const noexcept{return object;}};
struct Text{const char* value{};const char* AsAscii(){return value;}};
struct Function{
 Text script,method;uint32_t argc{};
 Text& GetObjectTypeName(){return script;}Text& GetName(){return method;}
 uint32_t GetParamCount(){return argc;}
};
struct RewardFrame{void* Parent{};RewardFrame* Previous{};Function* FunctionPtr{};Variable Self;uint32_t Size{};Variable Arg;};
#define Function FunctionPtr
struct RewardStack{RewardFrame* Top{};};
namespace BSScript {
struct StackFrame:RewardFrame {
 int GetPageForFrame(){return 0;}
 Variable* GetStackFrameVariable(int,int){return &Arg;}
};
struct IObjectHandlePolicy{
 unsigned reads{};bool valid=true;
 TESForm *player{},*plot{},*info{},*cell{};
 bool HandleIsType(uint32_t type,uint64_t h){
  return valid&&((type==Actor::Type&&h==1)||(type==kQuestType&&(h==2||h==4))||
    (type==kInfoType&&h==3)||(type==kCellType&&h==5));
 }
 bool IsHandleObjectAvailable(uint64_t){return valid;}
 TESForm* GetObjectForHandle(uint32_t,uint64_t h){++reads;return h==1?player:h==2?plot:h==3?info:h==5?cell:nullptr;}
};
struct VM{IObjectHandlePolicy policy;IObjectHandlePolicy* GetObjectHandlePolicy(){return &policy;}};
}
struct GameVM{
 static inline unsigned calls{};
 bool inactive{};BSScript::VM vm;BSScript::VM* virtualMachine=&vm;
 static GameVM* Get(){++calls;static GameVM game;return &game;}
};
struct PlayerCharacter{static inline TESForm* player{};static TESForm* Get(){return player;}};
struct World{static bool Exists(){return true;}static World& Get(){static World w;return w;}bool IsLoadingSave(){return false;}};
namespace CityHouseBinding {
 constexpr const char* Script="HousePurchaseScript",*Fragments="QF_HousePurchase";
 struct Plot{const char* Script="BYOH_QF",*Fragment="Fragment_1";};
 struct Decoration{const char* Script="TIF_House";};
 struct House{uint32_t Cell=300;const char* Fragment="Fragment_0";};
 const House* Find(uint32_t id){static House h;return id==h.Cell?&h:nullptr;}
}
const CityHouseBinding::Plot* RuntimePlot(uint32_t id){static CityHouseBinding::Plot p;return id==100?&p:nullptr;}
const CityHouseBinding::Decoration* RuntimeDecoration(uint32_t id){static CityHouseBinding::Decoration d;return id==200?&d:nullptr;}
bool ExactHandle(BSScript::IObjectHandlePolicy* p,uint32_t t,uint64_t h,const void* expected){
 return p&&expected&&h&&p->HandleIsType(t,h)&&p->IsHandleObjectAvailable(h)&&p->GetObjectForHandle(t,h)==expected;
}
bool FrameIsHouseQuest(const RewardFrame* f,BSScript::IObjectHandlePolicy* p){
 return f&&f->Function&&f->Self.object&&f->Self.object->handle==4&&p&&p->valid;
}
namespace LumberSync{constexpr uint32_t Logs=0x300E;}
namespace NativeHomePurchase {
 unsigned resolutions{};uint32_t current=0x0300300E;
 uint32_t LumberForm(){++resolutions;return current;}
 bool IsLumberForm(uint32_t) noexcept;
}
""" + city + lumber + r"""
#undef Function
int main(){
 TESForm player{1,static_cast<FormType>(Actor::Type)},info{200,static_cast<FormType>(kInfoType)},cell{300,static_cast<FormType>(kCellType)};
 TESQuest quest;quest.formID=100;quest.formType=FormType::QuestItem;
 PlayerCharacter::player=&player;auto& policy=GameVM::Get()->vm.policy;
 policy.player=&player;policy.plot=&quest;policy.info=&info;policy.cell=&cell;
 RewardStack stack;Object local{1},plot{2},decoration{3},house{4},target{5};
 Function unrelated{{"OtherScript"},{"DoSomething"},2};
 RewardFrame native;BSScript::StackFrame caller;RewardFrame previous;
 native.Parent=caller.Parent=previous.Parent=&stack;native.Previous=&caller;caller.Previous=&previous;
 native.Self.object=&local;caller.FunctionPtr=&unrelated;stack.Top=&native;auto* arg=&stack;
 auto before=GameVM::calls;
 assert(CityCharge(&arg)==0&&GameVM::calls==before);
 Function buy{{"BYOHHouseScript"},{"BuyProperty"},0},fragment{{"BYOH_QF"},{"Fragment_1"},0};
 caller.FunctionPtr=&buy;caller.Self.object=&plot;previous.FunctionPtr=&fragment;previous.Self.object=&plot;
 assert(CityCharge(&arg)==100);
 Function decor{{"TIF_House"},{"Fragment_1"},1};
 caller.FunctionPtr=&decor;caller.Self.object=&decoration;
 assert(CityCharge(&arg)==200);
 Function cityFn{{"HousePurchaseScript"},{"PurchaseHouse"},4},cityFrag{{"QF_HousePurchase"},{"Fragment_0"},0};
 caller.FunctionPtr=&cityFn;caller.Self.object=&house;caller.Size=4;caller.Arg.object=&target;
 previous.FunctionPtr=&cityFrag;previous.Self.object=&house;
 assert(CityCharge(&arg)==300);
 policy.valid=false;assert(!CityCharge(&arg));policy.valid=true;
 native.Self.object=&plot;assert(!CityCharge(&arg));native.Self.object=&local;
 caller.Size=3;before=GameVM::calls;assert(!CityCharge(&arg)&&GameVM::calls==before);
 using namespace NativeHomePurchase;
 assert(!IsLumberForm(0)&&!IsLumberForm(0x14)&&!IsLumberForm(0x0300300F)&&resolutions==0);
 assert(IsLumberForm(0x0300300E)&&resolutions==1);
 assert(!IsLumberForm(0x0400300E)&&resolutions==2);
 current=0x0400300E;assert(IsLumberForm(current)&&resolutions==3);
 current=0;assert(!IsLumberForm(0x0400300E)&&resolutions==4);
}
"""
# Structural checks ensure the early filters are on the real hook path.
assert "if (plot&&RuntimePlot(plot))" in hook
assert hook.index('!_strnicmp(script,"qf_",3)') < hook.index("auto* gameVM=GameVM::Get()")
resident=source[source.index("NativeHomePurchase::ResidentPurchase ObserveResidentCharge("):source.index("// Observe only original native dialogue -> adoption")]
assert resident.index('HomeFrameIs(caller,"BYOHHouseScript"') < resident.index("GameVM::Get()")
room=source[source.index("RoomObservation ObserveRoom("):]
assert room.index("s_roomEnable.load") < room.index("World::Exists()")
refr=(Path(sys.argv[1])/"Code/client/Games/Skyrim/TESObjectREFR.cpp").read_text()
assert refr.count("NativeHomePurchase::IsLumberForm(apItem->formID)")==2
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"home_candidates.cpp");src.write_text(code)
    exe=Path(tmp,"home_candidates")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS native purchase candidates reject unrelated VM work; existing positive routes and runtime lumber ID retained")

# QA-01 F: execute the real FinishBuildPiece on modeled native recipe
# inventories. A completed reciprocal bench must be idempotent and only
# a known single opposite token may be removed after confirmed credit.
finish=source[source.index("bool NativeHomePurchase::FinishBuildPiece("):source.index("std::vector<NativeHomePurchase::BuildFact> NativeHomePurchase::ReadSavedBuildFacts(")]
code=r"""
#include <cassert>
#include <cstdint>
#include <optional>
#include "CityHouseBinding.h"
#define TP_SKYRIM_1_6_1170
enum class ITEM_REMOVE_REASON{kRemove};
struct TESBoundObject{unsigned index;};
TESBoundObject selected{0},opposite{1};
struct TESObjectREFR{
 std::optional<int64_t> counts[2]{0,0};
 unsigned adds{},removes{};
 bool disabled=false,failAdd=false,clearOppositeOnAdd=false;
 bool IsDisabled()const{return disabled;}
 void AddObjectToContainer(TESBoundObject* token,void*,int count,void*){
  ++adds;if(!failAdd){*counts[token->index]+=count;if(clearOppositeOnAdd)counts[1]=0;}
 }
 void RemoveItem(TESBoundObject* token,int count,ITEM_REMOVE_REASON,void*,TESObjectREFR* target){
  ++removes;*counts[token->index]-=count;if(target)*target->counts[token->index]+=count;
 }
};
TESObjectREFR holder,player,marker;
struct PlayerCharacter{static TESObjectREFR* Get(){return &player;}};
struct ScopedInventoryOverride{ScopedInventoryOverride(){}};
struct BSFixedString{explicit BSFixedString(const char*){}};
struct VM{template<class...T>bool DispatchMethodCall2(T...){return true;}};
struct Memory{static void* Allocate(unsigned){return nullptr;}};
struct StewardCompletionArguments{
 StewardCompletionArguments(VM*,uint64_t,uint16_t,uint32_t){}
};
#include <new>
struct BuildPieceBinding{
 bool Layout{},Remodel{},Remodeled{},Effects{true},Structure{true},InTrigger{};
 TESObjectREFR *Marker=&marker,*Holding=&holder;
 TESBoundObject *Token=&selected,*OppositeBenchToken=&opposite;
 VM* Vm{};uint64_t MasterHandle{},HouseHandle{};uint32_t Part{};
};
BuildPieceBinding binding;
namespace NativeHomePurchase{
 struct BuildPiece{uint32_t Plot{},Token{};uint16_t Slot{},Index{};};
 bool FinishBuildPiece(const BuildPiece&,bool) noexcept;
}
bool ResolveBuildPiece(const NativeHomePurchase::BuildPiece&,BuildPieceBinding& b,bool){b=binding;return true;}
bool StructureStages(const BuildPieceBinding&){return true;}
std::optional<int64_t> BuildCount(TESObjectREFR* ref,TESBoundObject* token){return ref->counts[token->index];}
std::optional<int64_t> BuildTokenCount(const BuildPieceBinding& b,TESBoundObject* token){
 const auto chest=BuildCount(b.Holding,token);
 if(!chest||!b.InTrigger)return chest;
 const auto carried=BuildCount(&player,token);
 if(!carried)return {};
 return *chest+*carried;
}
std::optional<int64_t> BuildTokens(const BuildPieceBinding& b){return BuildTokenCount(b,b.Token);}
CityHouseBinding::BuildState BuildReadback(const BuildPieceBinding& b,int64_t tokens){
 return CityHouseBinding::ClassifyBench(b.Effects,tokens,BuildTokenCount(b,b.OppositeBenchToken).value_or(-1));
}
""" + finish + r"""
int main(){
 using namespace NativeHomePurchase;
 BuildPiece e{1,2,CityHouseBinding::BenchSlot,0};
 const auto reset=[](std::optional<int64_t> a,std::optional<int64_t> b){
  holder={};player={};binding={};holder.counts[0]=a;holder.counts[1]=b;
 };
 reset(1,0);assert(FinishBuildPiece(e,true));assert(!holder.adds&&!holder.removes);
 reset(0,1);assert(FinishBuildPiece(e,true));assert(holder.counts[0]==1&&holder.counts[1]==0&&holder.adds==1&&holder.removes==1);
 reset(1,1);assert(FinishBuildPiece(e,true));assert(!holder.adds&&holder.removes==1);
 reset(0,1);holder.clearOppositeOnAdd=true;
 assert(FinishBuildPiece(e,true));assert(holder.adds==1&&!holder.removes&&holder.counts[1]==0);
 reset(0,1);binding.InTrigger=true;player.counts[1]=0;
 assert(FinishBuildPiece(e,true));assert(player.counts[0]==1&&holder.counts[0]==0&&holder.counts[1]==0);
 reset(0,1);holder.failAdd=true;assert(!FinishBuildPiece(e,true));assert(!holder.removes&&holder.counts[1]==1);
 for(const auto a:{0,1,2}){
  reset(a,{});assert(!FinishBuildPiece(e,true));assert(!holder.adds&&!holder.removes);
  reset(a,2);assert(!FinishBuildPiece(e,true));assert(!holder.adds&&!holder.removes);
 }
 reset(0,0);assert(!FinishBuildPiece(e,true));assert(!holder.adds&&!holder.removes);
 reset(2,1);assert(!FinishBuildPiece(e,true));assert(!holder.adds&&!holder.removes);
 reset(0,1);binding.Effects=false;assert(!FinishBuildPiece(e,true));assert(!holder.adds&&!holder.removes);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"home_bench_finish.cpp");src.write_text(code)
    exe=Path(tmp,"home_bench_finish")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined","-I",str(Path(sys.argv[1])/"Code/common"),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS native bench finish: complete/partial/unknown/failed credit and exact reciprocal debit")
