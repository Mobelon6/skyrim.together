"""Exercise the actual Papyrus registry and wrapper, not a Python model."""
import pathlib
import subprocess
import sys
import tempfile

root = pathlib.Path(sys.argv[1]).resolve()
client = root / "Code/client"
hook = (client / "Games/Misc/BSScript.cpp").read_text(encoding="utf-8")
hook = hook[hook.index("void TP_MAKE_THISCALL(HookRegisterPapyrusFunction"):hook.index("void TP_MAKE_THISCALL(HookBindEverythingToScript")]
assert "HandlePapyrusFunctionEvent(event);" in hook
assert "runner.Trigger" not in hook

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
    static World& Get() { static World w; return w; }
    World& ctx() { return *this; }
    template<class T> T& at() { return service; }
};
struct TESObjectREFR {};
struct ObjectReference : TESObjectREFR {};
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
    World::Get().service.HandlePapyrusFunctionEvent(PapyrusFunctionRegisterEvent("Fixture", "ObjectReference", pointer, longSignature));
}
int main() {
    ObjectReference object;
    BSScript::IVirtualMachine ivm;
    GameVM vm{&ivm};
    GameVM::current = &vm;
    assert(!readNoArgs(&object));
    World::Get().service.HandlePapyrusFunctionEvent(PapyrusFunctionRegisterEvent(
        "NoArgs", "ObjectReference", reinterpret_cast<void*>(&noArgs), false));
    assert(readNoArgs(&object));
    assert(read(&object) == 0);
    publish(reinterpret_cast<void*>(&callOne));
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
}
''')
    subprocess.run(["g++", "-std=c++20", "-pthread", "-include", str(tmp / "TiltedOnlinePCH.h"),
                    "-I", str(tmp), "-I", str(client),
                    str(client / "Services/Generic/PapyrusService.cpp"), str(tmp / "fixture.cpp"),
                    "-o", str(tmp / "fixture")], check=True)
    subprocess.run([str(tmp / "fixture")], check=True)
print("Papyrus registry: immediate registration, missing/retry, re-registration, VM guards, and concurrency passed")
