"""Exercise the actual Papyrus registry and wrapper, not a Python model."""
import pathlib
import subprocess
import sys
import tempfile

root = pathlib.Path(sys.argv[1]).resolve()
client = root / "Code/client"
hook = (client / "Games/Misc/BSScript.cpp").read_text(encoding="utf-8")
home = hook
hook = hook[hook.index("void TP_MAKE_THISCALL(HookRegisterPapyrusFunction"):hook.index("void TP_MAKE_THISCALL(HookBindEverythingToScript")]
# Run the actual housing callback adapters, not separate test implementations.
home_binding = home[home.index("PapyrusBinding HomeNativeBinding("):home.index("\nbool SetStewardFlag(")]
trophy_link = home[home.index("TESObjectREFR* TrophyLink("):home.index("\nstruct TrophyBinding")]
steward_flag = home[home.index("bool SetStewardFlag("):home.index("\nstruct StewardPieceBinding")]
assert "s_trophyLinkedLong" not in home and "s_stewardSetValueLong" not in home
assert "PapyrusService::PublishBinding(event);" in hook
registration = hook[:hook.index("\nnamespace\n{")]
assert "World::Get()" not in registration and "runner.Trigger" not in registration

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
    (tmp / "fixture.cpp").write_text(r'''
#include <TiltedOnlinePCH.h>
#include <Events/PapyrusFunctionRegisterEvent.h>
#include <Services/PapyrusService.h>
#include <cassert>
#include <thread>

struct World {
    entt::dispatcher dispatcher;
    PapyrusService service{dispatcher};
    static inline bool exists=true;
    static bool Exists() { return exists; }
    static World& Get() { assert(exists);static World w; return w; }
    World& ctx() { return *this; }
    template<class T> T& at() { return service; }
};
struct TESForm {};
struct TESObjectREFR {};
struct TESGlobal {float f{};};
struct ObjectReference : TESObjectREFR {};
''' + home_binding + "\n" + trophy_link + "\n" + steward_flag + r'''
TESObjectREFR longRef, shortRef;
TESObjectREFR* homeLong(BSScript::IVirtualMachine* vm,uint32_t stack,TESObjectREFR* self,TESForm*) {
    assert(vm && stack==0 && self); return &longRef;
}
TESObjectREFR* homeShort(TESObjectREFR* self,TESForm*) {assert(self);return &shortRef;}
void flagLong(BSScript::IVirtualMachine* vm,uint32_t stack,TESGlobal* self,float n) {
    assert(vm && stack==0 && self);self->f=n;
}
void flagShort(TESGlobal* self,float n) {assert(self);self->f=n;}
void publishHome(const char* type,const char* method,void* fn,bool isLong) {
    PapyrusService::PublishBinding(PapyrusFunctionRegisterEvent(method,type,fn,isLong));
}
int callOne(BSScript::IVirtualMachine*, uint32_t, const ObjectReference*, int n) { return n+1; }
int callTwo(const ObjectReference* self, int n) { assert(self); return n+2; }
int read(ObjectReference* ref) {
    PAPYRUS_FUNCTION(ObjectReference, Fixture, int, int);
    return s_pFixture(ref, 40);
}
bool noArgs(const ObjectReference* self) { return self != nullptr; }
bool readNoArgs(ObjectReference* ref) {
    PAPYRUS_FUNCTION(ObjectReference, NoArgs, bool);
    return s_pNoArgs(ref);
}
void publish(void* pointer, bool longSignature=true) {
    PapyrusService::PublishBinding(PapyrusFunctionRegisterEvent("Fixture", "ObjectReference", pointer, longSignature));
}
int main() {
    ObjectReference object;
    BSScript::IVirtualMachine ivm;
    GameVM vm{&ivm};
    GameVM::current = &vm;
    // Engine hooks can register before BeginMain has constructed World.
    World::exists=false;
    assert(!readNoArgs(&object));
    std::thread early([] {
        PapyrusService::PublishBinding(PapyrusFunctionRegisterEvent(
            "NoArgs", "ObjectReference", reinterpret_cast<void*>(&noArgs), false));
        publish(reinterpret_cast<void*>(&callOne));
    });
    early.join();
    assert(readNoArgs(&object));
    assert(read(&object) == 41);
    // Construction and destruction of a world service cannot replace the map.
    { entt::dispatcher dispatcher; PapyrusService transient(dispatcher);
      assert(transient.Get("ObjectReference","Fixture")); }
    World::exists=true;
    assert(World::Get().service.Get("ObjectReference","NoArgs"));
    assert(read(&object) == 41);
    World::Get().service.HandlePapyrusFunctionEvent(PapyrusFunctionRegisterEvent(
        "Fixture", "ObjectReference", reinterpret_cast<void*>(&callOne), true));
    assert(read(&object) == 41);
    publish(reinterpret_cast<void*>(&callTwo), false);
    assert(read(&object) == 42);
    GameVM::current = nullptr;
    assert(read(&object) == 0);
    GameVM::current = &vm;
    vm.virtualMachine = nullptr;
    assert(read(&object) == 0);
    vm.virtualMachine = &ivm;
    PapyrusFunction<void, ObjectReference> missing({});
    missing(&object);
    std::thread writer([] {
        for(int i=0;i<2000;++i) {
            publish(reinterpret_cast<void*>(&callOne));
            publish(reinterpret_cast<void*>(&callTwo), false);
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
    publishHome("ObjectReference","GetLinkedRef",reinterpret_cast<void*>(&homeLong),true);
    publishHome("GlobalVariable","SetValue",reinterpret_cast<void*>(&flagLong),true);
    assert(TrophyLink(&ivm,&object,nullptr)==&longRef);
    assert(!TrophyLink(nullptr,&object,nullptr));
    assert(SetStewardFlag(&flag,1.f,2.f));
    vm.inactive=true;
    assert(!SetStewardFlag(&flag,2.f,3.f) && flag.f==2.f);
    vm.inactive=false;
    publishHome("ObjectReference","GetLinkedRef",reinterpret_cast<void*>(&homeShort),false);
    publishHome("GlobalVariable","SetValue",reinterpret_cast<void*>(&flagShort),false);
    assert(TrophyLink(&ivm,&object,nullptr)==&shortRef);
    World::exists=false;
    assert(!TrophyLink(&ivm,&object,nullptr));
    assert(!SetStewardFlag(&flag,2.f,3.f) && flag.f==2.f);
    World::exists=true;
    assert(SetStewardFlag(&flag,2.f,3.f));
    std::thread homeWriter([] {
        for(int i=0;i<2000;++i) {
            publishHome("ObjectReference","GetLinkedRef",reinterpret_cast<void*>(&homeLong),true);
            publishHome("ObjectReference","GetLinkedRef",reinterpret_cast<void*>(&homeShort),false);
            publishHome("GlobalVariable","SetValue",reinterpret_cast<void*>(&flagLong),true);
            publishHome("GlobalVariable","SetValue",reinterpret_cast<void*>(&flagShort),false);
        }
    });
    for(int i=0;i<2000;++i) {
        auto* linked=TrophyLink(&ivm,&object,nullptr);
        assert(linked==&longRef || linked==&shortRef);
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
print("Papyrus registry: pre-World registration, service lifetime, missing/retry, re-registration, VM guards, and concurrency passed")
