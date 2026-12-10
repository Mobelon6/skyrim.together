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
