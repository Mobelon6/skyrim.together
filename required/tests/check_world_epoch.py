"""Compile the production generation gate; verify queued callbacks cannot cross a world boundary."""
import subprocess, tempfile, sys
from pathlib import Path
subprocess.run([sys.executable, str(Path(__file__).with_name("check_papyrus_registry.py")), sys.argv[1]], check=True)

common=Path(sys.argv[1],"Code/common").resolve()
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"test.cpp")
    src.write_text(r"""
#include "WorldTaskEpoch.h"
#include <cassert>
#include <thread>
int main(){
 WorldTaskEpoch gate;
 auto old=gate.Ticket();
 assert(gate.Allows(old));
 assert(gate.Suspend());
 auto suspended=gate.Ticket();
 assert(!gate.Allows(old)&&!gate.Allows(suspended));
 assert(!gate.Suspend());
 gate.Invalidate();
 assert(!gate.Allows(gate.Ticket()));
 assert(gate.Resume());
 assert(!gate.Resume());
 auto fresh=gate.Ticket();
 assert(gate.Allows(fresh)&&!gate.Allows(old)&&!gate.Allows(suspended));
 std::thread worker([&]{gate.Invalidate();});worker.join();
 assert(!gate.Allows(fresh)&&gate.Allows(gate.Ticket()));
 for(int i=0;i<100;++i){
  auto previous=gate.Ticket();
  assert(gate.Suspend());assert(gate.Resume());
  assert(!gate.Allows(previous));
 }
}
""")
    exe=Path(tmp,"test")
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-I",str(common),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS world task generation, suspension, resume, disconnect invalidation")


# Regression reported in paired acceptance: GetOpenState attempted to
# execute address zero from the AI door activation path. Compile the actual
# production registry methods and door wrapper with small native API stubs.
client=Path(sys.argv[1],"Code/client")
binding=(client/"Games/Misc/BSScript.cpp").read_text(encoding="utf-8")
start=binding.index("void TP_MAKE_THISCALL(HookRegisterPapyrusFunction,")
end=binding.index("\nnamespace\n{",start)
hook=binding[start:end]
assert "PapyrusService::PublishBinding(event)" in hook
assert "World::Get()" not in hook and "runner.Trigger(" not in hook and "GetRunner()" not in hook
registry=(client/"Services/Generic/PapyrusService.cpp").read_text(encoding="utf-8")
start=registry.index("PapyrusService::Registry& PapyrusService::Bindings()")
methods=registry[start:]
refr=(client/"Games/Skyrim/TESObjectREFR.cpp").read_text(encoding="utf-8")
start=refr.index("TESObjectREFR::OpenState TESObjectREFR::GetOpenState()")
end=refr.index("\nExtraContainerChanges::Data*",start)
door=refr[start:end]
start=refr.index("bool TP_MAKE_THISCALL(HookActivate,")
end=refr.index("\nnamespace\n{",start)
activation=refr[start:end]
assert activation.index("GetTransport().IsOnline()")<activation.index("apThis->GetOpenState()")
assert "return TiltedPhoques::ThisCall(RealActivate" in activation
# The absence of both player and actor is never a local-player activation.
assert "const bool localPlayer=pActivator&&pActivator==PlayerCharacter::Get();" in activation
assert activation.count("pActivator==PlayerCharacter::Get()")==1
assert "const bool protectedOriginal=localPlayer" in activation

with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"papyrus.cpp")
    src.write_text(r"""
#include <cassert>
#include <mutex>
#include <map>
#include <string>
#include <thread>
#include "WorldTaskEpoch.h"
using String=std::string;
struct PapyrusFunctionRegisterEvent{String Name,Namespace;void* Function; bool LongSignature{};};
struct PapyrusBinding{const void* Address{};bool LongSignature{};explicit operator bool()const{return Address!=nullptr;}};
struct PapyrusService{
    static PapyrusBinding Get(const String&,const String&)noexcept;
    static PapyrusBinding Get(const String&)noexcept;
    static void PublishBinding(const PapyrusFunctionRegisterEvent&)noexcept;
    void HandlePapyrusFunctionEvent(const PapyrusFunctionRegisterEvent&)noexcept;
    struct Registry {std::mutex Mutex;std::map<String,PapyrusBinding> Functions;};
    static Registry& Bindings()noexcept;
};
struct GameVM{
    void* virtualMachine{};
    static inline GameVM* current{};
    static GameVM* Get(){return current;}
};
struct World{
    static bool Exists(){return exists;}
    static World& Get(){static World w;return w;}
    World& ctx(){return *this;}
    template<class T>T& at(){return registry;}
    static inline bool exists=true;
    PapyrusService registry;
};
struct TESObjectREFR{enum OpenState:uint8_t{kNone,kOpen,kOpening,kClosed,kClosing};OpenState GetOpenState()noexcept;};
template<class Return,class Type>struct PapyrusFunction{
    explicit PapyrusFunction(PapyrusBinding b):address(b.Address){}
    Return operator()(Type*)const{return *static_cast<const Return*>(address);}
    const void* address;
};
"""+methods+"\n"+door+r"""
int main(){
 TESObjectREFR ref;
 WorldTaskEpoch world;
 auto& papyrus=World::Get().registry;
 GameVM vm;GameVM::current=&vm;vm.virtualMachine=&vm;
 assert(ref.GetOpenState()==TESObjectREFR::kNone);
 assert(world.Suspend());
 int32_t open=TESObjectREFR::kOpen,closed=TESObjectREFR::kClosed,invalid=257;
 World::exists=false;
 std::thread registerAtTitle([&]{PapyrusService::PublishBinding({"GetOpenState","ObjectReference",&open});});
 registerAtTitle.join();
 assert(PapyrusService::Get("ObjectReference","GetOpenState").Address==&open);
 World::exists=true;
 // Binding is available even though ordinary world tasks are still suspended.
 assert(!world.Allows(world.Ticket()));
 assert(ref.GetOpenState()==TESObjectREFR::kOpen);
 world.Invalidate();assert(world.Resume());
 assert(ref.GetOpenState()==TESObjectREFR::kOpen);
 papyrus.HandlePapyrusFunctionEvent({"GetOpenState","ObjectReference",nullptr});
 assert(ref.GetOpenState()==TESObjectREFR::kOpen);
 papyrus.HandlePapyrusFunctionEvent({"GetOpenState","ObjectReference",&closed});
 assert(ref.GetOpenState()==TESObjectREFR::kClosed);
 papyrus.HandlePapyrusFunctionEvent({"GetOpenState","ObjectReference",&invalid});
 assert(ref.GetOpenState()==TESObjectREFR::kNone); // do not narrow 257 to kOpen
 vm.virtualMachine=nullptr;assert(ref.GetOpenState()==TESObjectREFR::kNone);
 GameVM::current=nullptr;assert(ref.GetOpenState()==TESObjectREFR::kNone);
 World::exists=false;assert(ref.GetOpenState()==TESObjectREFR::kNone);
}
""",encoding="utf-8")
    exe=Path(tmp,"papyrus")
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-I",str(common),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS Papyrus bindings survive world suspension, missing door callback remains unknown, registration replaces failed lookup")

# No idle Steam poll on an invalid handle; keep pending DNS processing.
connect=(Path(sys.argv[1])/"Libraries/TiltedConnect/Code/connect/src/Client.cpp").read_text(encoding="utf-8")
start=connect.index("void Client::Update() noexcept")
end=connect.index("void Client::Send(",start)
update=connect[start:end]
assert update.index("m_connection == k_HSteamNetConnection_Invalid && !m_pHandle")<update.index("m_pInterface->RunCallbacks()")
assert "while (m_connection != k_HSteamNetConnection_Invalid)" in update

# Acceptance checks: no forced software CEF or hidden pre-world drawing;
# mouse position is checked when clicking, not a prerequisite for HUD visibility.
overlay=(client/"Services/Generic/OverlayService.cpp").read_text(encoding="utf-8")
assert 'new OverlayApp(m_pProvider.get(),m_gameOverlayClient)' in overlay
assert 'AppendSwitch("disable-gpu")' not in overlay
assert 'if (inGame) m_pOverlay->GetClient()->Render();' in overlay
renderer=(client/"Systems/RenderSystemD3D11.cpp").read_text(encoding="utf-8")
assert 'startupFinished&&!active' in renderer
assert 'startup.Publish("startup_render_work")' in renderer
assert 'window.Publish("overlay_render_work")' in renderer
personal=(client/"Services/Generic/NativeTrade.cpp").read_text(encoding="utf-8")
update=personal[personal.index("void UpdateHud() noexcept"):personal.index("uint32_t HudMode() noexcept")]
assert '!Cursor()' not in update and 'GuardHud()' in update
assert 'ReportPersonalHud(point,Cursor()?"visible":"visible_cursor_unavailable")' in update
assert 'Cursor().value_or(Point{-1,-1})' in personal

# Report 61bcef6: all four ordinary estate chests failed before the HUD
# because an ownership callback was missing. The native ownership route
# must not depend on the Papyrus registry, including rental revalidation.
obj=(client/"Services/Generic/ObjectService.cpp").read_text(encoding="utf-8")
residence=obj[obj.index("T* ResidenceExtraPointer"):obj.index("void ObjectService::ResetWorldTracking")]
assert 'ResidenceExtraPointer<TESForm>(*list,0x21)' in residence
assert 'ResidenceExtraPointer<TESForm>(cell->extraData,0x21)' in residence
assert 'ResidenceExtraPointer<BGSEncounterZone>(cell->extraData,0x70)' in residence
assert 'db.FindAddressById(19827)' in residence and 'db.FindAddressById(37676)' in residence
assert 'access.Rank(player,static_cast<TESFaction*>(faction),true)' in residence
assert 'PapyrusFunction<' not in residence and 'GetActorOwner"' not in residence and 'GetFactionOwner"' not in residence
assert 'refuse("foreign_chest_owner")' in residence and 'refuse("off_limits")' in residence
assert 'refuse("protected_or_service_container")' in residence and 'refuse("merchant_container")' in residence
assert 'refuse("residence_bed_not_confirmed")' in residence
assert 'access.Crime&&ResidencePlayer(ExplicitResidenceOwner(bed),player)' in residence
print("PASS personal storage native ownership route and retained restrictions (structural checks)")
