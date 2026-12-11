"""Exercise the actual Papyrus registry and wrapper, not a Python model."""
import pathlib
import subprocess
import sys
import tempfile

root = pathlib.Path(sys.argv[1]).resolve()
client = root / "Code/client"
hook = (client / "Games/Misc/BSScript.cpp").read_text(encoding="utf-8")
home = hook
hook = hook[hook.index("bool TP_MAKE_THISCALL(HookRegisterPapyrusFunction"):hook.index("void TP_MAKE_THISCALL(HookBindEverythingToScript")]
# Run the actual housing callback adapters, not separate test implementations.
home_binding = home[home.index("PapyrusBinding HomeNativeBinding("):home.index("\nbool SetStewardFlag(")]
trophy_link = home[home.index("TESObjectREFR* TrophyLink("):home.index("\nstruct TrophyBinding")]
steward_flag = home[home.index("bool SetStewardFlag("):home.index("\nstruct StewardPieceBinding")]
assert "s_trophyLinkedLong" not in home and "s_stewardSetValueLong" not in home
assert "PapyrusService::PublishBinding(event);" in hook
registration = hook[:hook.index("\nnamespace\n{")]
assert "World::Get()" not in registration and "runner.Trigger" not in registration
actor = (client / "Games/Skyrim/Actor.cpp").read_text(encoding="utf-8")
combat = actor[actor.index("bool Actor::IsInCombat("):actor.index("\nActor* Actor::GetCombatTarget()")]
trade = (client / "Services/Generic/NativeTrade.cpp").read_text(encoding="utf-8")
ready = trade[trade.index("bool Ready() noexcept"):trade.index("GameId PointId(")]
assigned = trade[trade.index("std::optional<bool> Assigned("):trade.index("bool SetAssigned(")]
assert "apFunction->functionAddress);" in registration
assert "LongSignature" not in home
descriptor=(client/"Games/Skyrim/Misc/NativeFunction.h").read_text()
assert "sizeof(NativeFunction)==0x58" in descriptor and "usesLongSignature" not in descriptor


with tempfile.TemporaryDirectory() as directory:
    tmp = pathlib.Path(directory)
    (tmp / "Misc").mkdir()
    (tmp / "TiltedOnlinePCH.h").write_text(r'''
#pragma once
#include <cstdint>
#include <string>
#include <map>
#include <utility>
#define TP_NOCOPYMOVE(T)
#define __fastcall
namespace TiltedPhoques { using String = std::string; }
using TiltedPhoques::String;
template<class K,class V> using Map = std::map<K,V>;
namespace entt {
struct scoped_connection {};
struct dispatcher {
    template<class Event> struct Sink {
        template<auto Method,class Service> scoped_connection connect(Service*) { return {}; }
    };
    template<class Event> Sink<Event> sink() { return {}; }
};
}
namespace spdlog { template<class... T> void error(T&&...) {} }
''')
    (tmp / "Misc/GameVM.h").write_text(r'''
#pragma once
#include <TiltedOnlinePCH.h>
namespace BSScript { struct IVirtualMachine {}; }
struct GameVM {
    BSScript::IVirtualMachine* virtualMachine{};
    bool inactive{};
    static inline GameVM* current{};
    static GameVM* Get() { return current; }
};
''')
    (tmp / "Misc/BSFixedString.h").write_text("""
struct BSFixedString{const char* value{};const char* AsAscii()const{return value;}};
""")
    observers=home[home.index("std::atomic<const void*> s_addItemNative"):home.index("// Accepted QF dispatches")]
    (tmp / "fixture.cpp").write_text(r'''
#include <TiltedOnlinePCH.h>
#include <Events/PapyrusFunctionRegisterEvent.h>
#include <Services/PapyrusService.h>
#include <cassert>
#include <thread>
#include <optional>
#include <sys/mman.h>
#include <unistd.h>
#include <strings.h>
#include <atomic>
#include <array>
#include <new>
#include <Games/Skyrim/Misc/NativeFunction.h>
NativeFunction::~NativeFunction()=default;
struct Descriptor final:NativeFunction{};
static_assert(sizeof(Descriptor)==0x58);
#define TP_SKYRIM_1_6_1170
#define TP_MAKE_THISCALL(n,t,a) n(t* apThis,a)
#define _stricmp strcasecmp
using HMODULE=int;
using LPCWSTR=const wchar_t*;
constexpr int GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS=1,GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT=2;
bool engine=true,accepted=false; int calls=0;
bool GetModuleHandleExW(int,LPCWSTR,HMODULE* result){*result=engine?1:2;return true;}
int GetModuleHandleW(void*){return 1;}
constexpr int RealRegisterPapyrusFunction=0;
namespace TiltedPhoques {
bool ThisCall(int,BSScript::IVirtualMachine*,NativeFunction*){++calls;return accepted;}
}
namespace StoryTravel {
enum class Move{None,Count};
Move NativeMove(const char*,const char*){return Move::None;}
}
''' + observers + registration + r'''
void CheckRegister(BSScript::IVirtualMachine* vm){
    const auto page=sysconf(_SC_PAGESIZE);
    auto* mem=static_cast<char*>(mmap(nullptr,page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0));
    assert(mem!=MAP_FAILED && !mprotect(mem+page,page,PROT_NONE));
    // Last valid byte at page end. A read at +0x58 must fault.
    auto* d=new(mem+page-sizeof(Descriptor)) Descriptor{};
    d->typeName.value="Actor";d->functionName.value="EvaluatePackage";d->functionAddress=&calls;
    assert(!HookRegisterPapyrusFunction(vm,d));
    assert(!s_bardEvaluateNative.load()&&!PapyrusService::Get("Actor","EvaluatePackage"));
    accepted=true;engine=false;
    assert(HookRegisterPapyrusFunction(vm,d)&&!s_bardEvaluateNative.load());
    engine=true;
    assert(HookRegisterPapyrusFunction(vm,d)&&s_bardEvaluateNative.load()==d);
    assert(PapyrusService::Get("Actor","EvaluatePackage").Address==&calls&&calls==3);
    s_bardEvaluateNative=nullptr;
    d->~Descriptor();munmap(mem,page*2);
}

struct World {
    entt::dispatcher dispatcher;
    PapyrusService service{dispatcher};
    static inline bool exists=true;
    bool gameThread=true,loading=false;
    struct Transport {bool title=false,online=false;
        bool AtTitle() const {return title;}
        bool IsOnline() const {return online;}
    } transport;
    bool IsGameThread() const {return gameThread;}
    bool IsLoadingSave() const {return loading;}
    Transport& GetTransport(){return transport;}
    static bool Exists() { return exists; }
    static World& Get() { assert(exists);static World w; return w; }
    World& ctx() { return *this; }
    template<class T> T& at() { return service; }
};
enum class FormType { Container, Other };
struct TESForm {FormType formType=FormType::Container;};
struct TESObjectREFR : TESForm {
    TESForm* baseForm{};
    bool temporary=false,deleted=false,service=false;
    bool IsTemporary() const {return temporary;}
    bool IsDeleted() const {return deleted;}
};
struct BGSListForm : TESForm {};
namespace NativeTrade {
    bool SupportedRuntime(){return true;}
    bool IsServiceContainer(TESObjectREFR* point){return point->service;}
}
BGSListForm personalList;
BGSListForm* listBinding=&personalList;
BGSListForm* Bindings(){return listBinding;}
struct TESGlobal {float f{};};
struct ObjectReference : TESObjectREFR {};
struct Actor {bool IsInCombat(bool ifUnavailable=false) const noexcept;};
''' + combat + "\n" + ready + "\n" + assigned + "\n" + home_binding + "\n" + trophy_link + "\n" + steward_flag + r'''
TESObjectREFR longRef;
TESObjectREFR* homeLong(BSScript::IVirtualMachine* vm,uint32_t stack,TESObjectREFR* self,TESForm*) {
    assert(vm==GameVM::current->virtualMachine && stack==0 && self); return &longRef;
}
void flagLong(BSScript::IVirtualMachine* vm,uint32_t stack,TESGlobal* self,float n) {
    assert(vm==GameVM::current->virtualMachine && stack==0 && self);self->f=n;
}
void publishHome(const char* type,const char* method,void* fn) {
    PapyrusService::PublishBinding(PapyrusFunctionRegisterEvent(method,type,fn));
}
const TESForm* expectedPoint{};
bool isAssigned=false;
unsigned hasFormCalls{};
bool hasForm(BSScript::IVirtualMachine* vm,uint32_t stack,const BGSListForm* list,TESForm* point){
    assert(vm==GameVM::current->virtualMachine && stack==0 && list==&personalList && point==expectedPoint);
    ++hasFormCalls;
    return isAssigned;
}
void CheckSoloContainer(){
    auto& world=World::Get();
    assert(!world.GetTransport().IsOnline());
    TESForm base;
    TESObjectREFR point;point.baseForm=&base;expectedPoint=&point;
    assert(!Assigned(&point).has_value());
    for(int repeat=0;repeat<3;++repeat){
        PapyrusService::PublishBinding(PapyrusFunctionRegisterEvent(
            "HasForm","FormList",reinterpret_cast<void*>(&hasForm)));
        isAssigned=false;assert(Assigned(&point)==std::optional<bool>{false});
        isAssigned=true;assert(Assigned(&point)==std::optional<bool>{true});
    }
    assert(hasFormCalls==6);
    listBinding=nullptr;assert(!Assigned(&point));listBinding=&personalList;
    point.temporary=true;assert(!Assigned(&point));point.temporary=false;
    point.deleted=true;assert(!Assigned(&point));point.deleted=false;
    point.service=true;assert(!Assigned(&point));point.service=false;
    base.formType=FormType::Other;assert(!Assigned(&point));base.formType=FormType::Container;
    world.loading=true;assert(!Assigned(&point));world.loading=false;
    world.transport.title=true;assert(!Assigned(&point));world.transport.title=false;
    world.gameThread=false;assert(!Assigned(&point));world.gameThread=true;
    GameVM::current->inactive=true;assert(!Assigned(&point));GameVM::current->inactive=false;
    auto* vm=GameVM::current;GameVM::current=nullptr;assert(!Assigned(&point));GameVM::current=vm;
    assert(hasFormCalls==6);
    assert(Assigned(&point)==std::optional<bool>{true}&&hasFormCalls==7);
}
const ObjectReference* expectedRef{};
const Actor* expectedActor{};
bool nativeCombat{};
unsigned combatCalls{};
bool combatCallback(BSScript::IVirtualMachine* vm,uint32_t stack,const Actor* self) {
    // The real crash passed the player in RCX and left R8 null. A
    // registered zero descriptor byte MUST NOT select the short call.
    assert(GameVM::current && vm==GameVM::current->virtualMachine && stack==0 && self==expectedActor);
    ++combatCalls;
    return nativeCombat;
}
int callOne(BSScript::IVirtualMachine* vm,uint32_t stack,const ObjectReference* self,int n) {
    assert(vm==GameVM::current->virtualMachine && stack==0 && self==expectedRef);
    return n+1;
}
int callTwo(BSScript::IVirtualMachine* vm,uint32_t stack,const ObjectReference* self,int n) {
    assert(vm==GameVM::current->virtualMachine && stack==0 && self==expectedRef);
    return n+2;
}
int read(ObjectReference* ref) {
    PAPYRUS_FUNCTION(ObjectReference, Fixture, int, int);
    return s_pFixture(ref, 40);
}
bool noArgs(BSScript::IVirtualMachine* vm,uint32_t stack,const ObjectReference* self) {
    assert(vm==GameVM::current->virtualMachine && stack==0 && self==expectedRef);
    return true;
}
bool readNoArgs(ObjectReference* ref) {
    PAPYRUS_FUNCTION(ObjectReference, NoArgs, bool);
    return s_pNoArgs(ref);
}
void publish(void* pointer) {
    PapyrusService::PublishBinding(PapyrusFunctionRegisterEvent("Fixture", "ObjectReference", pointer));
}
int main() {
    ObjectReference object;expectedRef=&object;
    Actor actor;expectedActor=&actor;
    BSScript::IVirtualMachine ivm;
    GameVM vm{&ivm};
    GameVM::current = &vm;
    // Engine hooks can register before BeginMain has constructed World.
    World::exists=false;
    CheckRegister(&ivm);
    assert(!readNoArgs(&object));
    assert(!actor.IsInCombat(false)&&actor.IsInCombat(true)&&combatCalls==0);
    std::thread early([] {
        PapyrusService::PublishBinding(PapyrusFunctionRegisterEvent(
            "IsInCombat","Actor",reinterpret_cast<void*>(&combatCallback)));
        PapyrusService::PublishBinding(PapyrusFunctionRegisterEvent(
            "NoArgs", "ObjectReference", reinterpret_cast<void*>(&noArgs)));
        publish(reinterpret_cast<void*>(&callOne));
    });
    early.join();
    nativeCombat=true;
    assert(actor.IsInCombat(false)&&combatCalls==1);
    nativeCombat=false;
    assert(!actor.IsInCombat(true)&&combatCalls==2);
    PapyrusService::PublishBinding(PapyrusFunctionRegisterEvent(
        "IsInCombat","Actor",reinterpret_cast<void*>(&combatCallback)));
    nativeCombat=true;
    assert(actor.IsInCombat(false)&&combatCalls==3);
    assert(readNoArgs(&object));
    assert(read(&object) == 41);
    // Construction and destruction of a world service cannot replace the map.
    { entt::dispatcher dispatcher; PapyrusService transient(dispatcher);
      assert(transient.Get("ObjectReference","Fixture")); }
    World::exists=true;
    assert(World::Get().service.Get("ObjectReference","NoArgs"));
    CheckSoloContainer();
    assert(read(&object) == 41);
    World::Get().service.HandlePapyrusFunctionEvent(PapyrusFunctionRegisterEvent(
        "Fixture", "ObjectReference", reinterpret_cast<void*>(&callOne)));
    assert(read(&object) == 41);
    publish(reinterpret_cast<void*>(&callTwo));
    assert(read(&object) == 42);
    GameVM::current = nullptr;
    assert(read(&object) == 0);
    assert(!actor.IsInCombat(false)&&actor.IsInCombat(true)&&combatCalls==3);
    GameVM::current = &vm;
    vm.virtualMachine = nullptr;
    assert(read(&object) == 0);
    assert(!actor.IsInCombat(false)&&actor.IsInCombat(true)&&combatCalls==3);
    vm.virtualMachine = &ivm;
    PapyrusFunction<void, ObjectReference> missing({});
    missing(&object);
    std::thread writer([] {
        for(int i=0;i<2000;++i) {
            publish(reinterpret_cast<void*>(&callOne));
            publish(reinterpret_cast<void*>(&callTwo));
        }
    });
    for(int i=0;i<2000;++i) {
        const auto result=read(&object);
        assert(result==41 || result==42);
    }
    writer.join();
    publish(nullptr);
    assert(read(&object) == 42);
    publish(reinterpret_cast<void*>(&callOne));
    assert(read(&object) == 41);
    TESGlobal flag{1.f};
    assert(!TrophyLink(&ivm,&object,nullptr));
    assert(!SetStewardFlag(&flag,1.f,2.f) && flag.f==1.f);
    publishHome("ObjectReference","GetLinkedRef",reinterpret_cast<void*>(&homeLong));
    publishHome("GlobalVariable","SetValue",reinterpret_cast<void*>(&flagLong));
    assert(TrophyLink(&ivm,&object,nullptr)==&longRef);
    assert(!TrophyLink(nullptr,&object,nullptr));
    assert(SetStewardFlag(&flag,1.f,2.f));
    vm.inactive=true;
    assert(!SetStewardFlag(&flag,2.f,3.f) && flag.f==2.f);
    vm.inactive=false;
    assert(SetStewardFlag(&flag,2.f,3.f));
    World::exists=false;
    assert(!TrophyLink(&ivm,&object,nullptr));
    assert(!SetStewardFlag(&flag,3.f,4.f)&&flag.f==3.f);
    World::exists=true;
    std::thread homeWriter([] {
        for(int i=0;i<2000;++i) {
            publishHome("ObjectReference","GetLinkedRef",reinterpret_cast<void*>(&homeLong));
            publishHome("GlobalVariable","SetValue",reinterpret_cast<void*>(&flagLong));
        }
    });
    for(int i=0;i<2000;++i) {
        auto* linked=TrophyLink(&ivm,&object,nullptr);
        assert(linked==&longRef);
        assert(SetStewardFlag(&flag,flag.f,static_cast<float>(i)));
    }
    homeWriter.join();
}
''')
    subprocess.run(["g++", "-std=c++20", "-pthread", "-include", str(tmp / "TiltedOnlinePCH.h"),
                    "-I", str(tmp), "-I", str(client),
                    str(client / "Services/Generic/PapyrusService.cpp"), str(tmp / "fixture.cpp"),
                    "-o", str(tmp / "fixture")], check=True)
    subprocess.run([str(tmp / "fixture")], check=True)
print("Papyrus registry: production Actor::IsInCombat and offline PersonalStorage::Assigned, AE member ABI without trailing byte, pre-World registration, retry, VM guards, and concurrency passed")
