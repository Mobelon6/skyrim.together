"""Compile the production generation gate; verify queued callbacks cannot cross a world boundary."""
import subprocess, tempfile, sys
from pathlib import Path
subprocess.run([sys.executable, str(Path(__file__).with_name("check_papyrus_registry.py")), sys.argv[1]], check=True)
subprocess.run([sys.executable, str(Path(__file__).with_name("check_runtime_regressions.py")), sys.argv[1]], check=True)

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
start=binding.index("bool TP_MAKE_THISCALL(HookRegisterPapyrusFunction,")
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
struct PapyrusFunctionRegisterEvent{String Name,Namespace;void* Function; };
struct PapyrusBinding{const void* Address{};explicit operator bool()const{return Address!=nullptr;}};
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
end=connect.index("bool Client::Send(",start)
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


# Pinned TiltedUI uses multi_threaded_message_loop=true. Exercise real CEF
# action methods using the production world epoch/Queue, no CEF/native calls.
ui=(client/"Services/Generic/OverlayClient.cpp").read_text()
runnerSource=(client/"Services/Generic/RunnerService.cpp").read_text()
def extract(source,signature):
    i=source.index(signature)
    j=source.index("{",i);end=j+1;depth=1
    while depth:
        depth+=(source[end]=="{")-(source[end]=="}");end+=1
    return source[i:end]+"\n"
dispatch=extract(ui,"bool OverlayClient::OnProcessMessageReceived(")
for action in ("CreateParty","LeaveParty","CreateInvite","AcceptInvite","KickPartyMember","ChangePartyLeader"):
    line=next(line for line in dispatch.splitlines() if "GetPartyService()."+action+"(" in line)
    assert "GetRunner().Queue(" in line
assert "if (!eventArgs) return false;" in dispatch
code=r"""
#include <cassert>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>
#include <memory>
#include <WorldTaskEpoch.h>
struct TaskQueue {
    std::vector<std::function<void()>> tasks;
    void Add(std::function<void()> f){tasks.push_back(std::move(f));}
    void Drain(){auto batch=std::move(tasks);tasks.clear();for(auto& f:batch)f();}
};
struct RunnerService {
    WorldTaskEpoch m_epoch;TaskQueue m_runner;
    void Queue(std::function<void()> aFunctor) noexcept;
};
struct Args{int v[2]{};int GetInt(int i){return v[i];}};
template<class T>using CefRefPtr=std::shared_ptr<T>;
using CefListValue=Args;
struct SetTimeCommandEvent{uint8_t hours,minutes;uint32_t sender;};
struct Dispatcher{
    std::vector<SetTimeCommandEvent> times;
    void trigger(SetTimeCommandEvent e){times.push_back(e);}
};
struct TeleportRequest{uint32_t PlayerId{};};
struct Transport{
    uint32_t id=1;std::vector<uint32_t> teleports;
    uint32_t GetLocalPlayerId()const{return id;}
    void Send(const TeleportRequest& e){teleports.push_back(e.PlayerId);}
};
struct Overlay{bool active=true;void SetActive(bool a){active=a;}};
struct Magic{int reveals{};void StartRevealingOtherPlayers(){++reveals;}};
struct Debug{bool m_showDebugStuff{};};
struct World{
    RunnerService runner;Transport transport;Dispatcher dispatcher;
    Overlay overlay;Magic magic;Debug debug;
    static World& Get(){static World w;return w;}
    RunnerService& GetRunner(){return runner;}
    Transport& GetTransport(){return transport;}
    Dispatcher& GetDispatcher(){return dispatcher;}
    Overlay& GetOverlayService(){return overlay;}
    Magic& GetMagicService(){return magic;}
    Debug& GetDebugService(){return debug;}
};
struct OverlayClient{
    void ProcessRevealPlayersMessage();
    void ProcessSetTimeCommand(CefRefPtr<CefListValue>);
    void ProcessTeleportMessage(CefRefPtr<CefListValue>);
    void ProcessToggleDebugUI();
};
"""
code+=extract(runnerSource,"void RunnerService::Queue(")
for name in ("ProcessRevealPlayersMessage","ProcessSetTimeCommand","ProcessTeleportMessage","ProcessToggleDebugUI"):
    code+=extract(ui,"void OverlayClient::"+name+"(")
code+=r"""
int main(){
    auto& w=World::Get();OverlayClient client;
    auto args=std::make_shared<Args>();args->v[0]=10;args->v[1]=30;
    client.ProcessSetTimeCommand(args);client.ProcessRevealPlayersMessage();
    client.ProcessTeleportMessage(args);client.ProcessToggleDebugUI();
    assert(w.dispatcher.times.empty()&&w.transport.teleports.empty()&&w.overlay.active&&!w.magic.reveals&&!w.debug.m_showDebugStuff);
    args->v[0]=99;args->v[1]=0;args.reset();
    w.transport.id=5;w.runner.m_runner.Drain();
    assert(w.dispatcher.times.size()==1&&w.dispatcher.times[0].hours==10&&w.dispatcher.times[0].minutes==30&&w.dispatcher.times[0].sender==5);
    assert(w.transport.teleports.size()==1&&w.transport.teleports[0]==10&&!w.overlay.active&&w.magic.reveals==1&&w.debug.m_showDebugStuff);
    client.ProcessToggleDebugUI();client.ProcessRevealPlayersMessage();
    w.runner.m_epoch.Suspend();w.runner.m_epoch.Resume();
    w.runner.m_runner.Drain();
    assert(w.magic.reveals==1&&w.debug.m_showDebugStuff);
    w.runner.m_epoch.Suspend();client.ProcessToggleDebugUI();
    w.runner.m_epoch.Resume();w.runner.m_runner.Drain();
    assert(w.debug.m_showDebugStuff);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"cef_actions.cpp");src.write_text(code)
    exe=Path(tmp,"cef_actions")
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-I",str(common),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS CEF action dispatch: copied arguments, game-thread drain, stale world and suspended callbacks")


# Production reset and native activation callbacks. Use the actual epoch
# helper; co-save and native objects are deterministic stubs.
discovery=(client/"Services/Generic/DiscoveryService.cpp").read_text()
obj=(client/"Services/Generic/ObjectService.cpp").read_text()
code=r"""
#include <cassert>
#include <cstdint>
#include <mutex>
#include <vector>
#include <utility>
#include <functional>
#include <WorldTaskEpoch.h>
enum class BSTEventResult{kOk};
template<class T>struct EventDispatcher{};
enum class FormType{Character,Container,Other};
struct Base{FormType formType;};
struct Ref{uint32_t formID;FormType formType;Base* baseForm;bool temporary{};
 bool IsTemporary()const{return temporary;}};
struct TESResetEvent{Ref* Object;};
struct TESActivateEvent{Ref* object;};
struct NativeContainerObservedEvent{uint32_t FormId;};
namespace SavedInventoryEvidence{std::vector<uint32_t> erased;void Forget(uint32_t f){erased.push_back(f);}}
namespace PendingInventorySave{
 std::vector<uint32_t> erased;bool pending{};
 std::function<void()> duringHas;
 void Erase(uint32_t f){erased.push_back(f);}
 bool Has(uint32_t){if(duringHas){auto fn=std::move(duringHas);duringHas={};fn();}return pending;}
}
namespace LiveDropClient{std::vector<uint32_t> erased;void ForgetNative(uint32_t f){erased.push_back(f);}}
struct Runner{
 WorldTaskEpoch epoch;std::vector<uint32_t> events;
 uint64_t WorldTicket()const{return epoch.Ticket();}
 bool AllowsWorldTicket(uint64_t t)const{return epoch.Allows(t);}
 void TriggerAt(uint64_t ticket,NativeContainerObservedEvent e){if(epoch.Allows(ticket))events.push_back(e.FormId);}
};
struct World{Runner runner;bool pending{};unsigned checks{};
 std::function<void()> onCheck;
 Runner& GetRunner(){return runner;}
 bool IsWorldResetPending(){++checks;if(onCheck)onCheck();return pending;}
};
struct Transport{bool online{};bool IsOnline(){return online;}};
struct DiscoveryService{
 World& m_world;std::mutex m_resetMutex;std::vector<std::pair<uint32_t,uint64_t>> m_nativeResets;
 BSTEventResult OnEvent(const TESResetEvent*,const EventDispatcher<TESResetEvent>*);
};
struct ObjectService{
 World& m_world;Transport m_transport;
 BSTEventResult OnEvent(const TESActivateEvent*,const EventDispatcher<TESActivateEvent>*);
};
"""
code+=extract(discovery,"BSTEventResult DiscoveryService::OnEvent(const TESResetEvent*")
code+=extract(obj,"BSTEventResult ObjectService::OnEvent(const TESActivateEvent*")
code+=r"""
int main(){
 World w;DiscoveryService d{w,{},{} };ObjectService o{w,{}};
 Base container{FormType::Container};Ref ref{100,FormType::Other,&container};
 TESResetEvent reset{&ref};TESActivateEvent act{&ref};
 PendingInventorySave::pending=true;
 d.OnEvent(nullptr,nullptr);o.OnEvent(nullptr,nullptr);
 assert(PendingInventorySave::erased.empty()&&w.runner.events.empty());
 // Solo active world: preserve ordinary native reset and pending restore observation.
 o.OnEvent(&act,nullptr);assert(w.runner.events==std::vector<uint32_t>{100});
 d.OnEvent(&reset,nullptr);
 assert(PendingInventorySave::erased==std::vector<uint32_t>{100}&&d.m_nativeResets.size()==1);
 assert(SavedInventoryEvidence::erased==PendingInventorySave::erased&&LiveDropClient::erased==PendingInventorySave::erased);
 w.runner.epoch.Suspend();
 d.OnEvent(&reset,nullptr);o.OnEvent(&act,nullptr);
 assert(PendingInventorySave::erased.size()==1&&w.runner.events.size()==1);
 w.runner.epoch.Resume();w.pending=true;
 d.OnEvent(&reset,nullptr);o.OnEvent(&act,nullptr);
 assert(PendingInventorySave::erased.size()==1&&w.runner.events.size()==1);
 w.pending=false;
 // A boundary during the observation cannot erase or emit against the new world.
 const auto checks=w.checks;
 w.onCheck=[&]{if(w.checks==checks+2)w.runner.epoch.Invalidate();};
 d.OnEvent(&reset,nullptr);w.onCheck={};
 assert(PendingInventorySave::erased.size()==1&&d.m_nativeResets.size()==1);
 PendingInventorySave::duringHas=[&]{w.runner.epoch.Invalidate();};
 o.OnEvent(&act,nullptr);assert(w.runner.events.size()==1);
 ref.formID=0xff000001;d.OnEvent(&reset,nullptr);
 assert(LiveDropClient::erased.back()==ref.formID&&d.m_nativeResets.size()==1);
 ref.formID=0;d.OnEvent(&reset,nullptr);o.OnEvent(&act,nullptr);
 assert(PendingInventorySave::erased.size()==2&&w.runner.events.size()==1);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"native_reset.cpp");src.write_text(code)
    exe=Path(tmp,"native_reset")
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-I",str(common),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS native reset and activation callbacks: solo, suspended, late reset, epoch change and dynamic reset")


# QA-01 C: execute the production single-target and batch stash filters
# and the per-frame common-indicator/toggle eligibility observation.
# All original protection decisions must agree; no cross-frame cache.
obj=(client/"Services/Generic/ObjectService.cpp").read_text()
personal=(client/"Services/Generic/NativeTrade.cpp").read_text()
filters=obj[obj.index("Set<const TESObjectREFR*> GetPlayerStashContainers()"):obj.index("namespace\n{\n// AE 1.6.1170: ExtraOwnership")]
eligibility=personal[personal.index("struct MenuEligibility"):personal.index("void ObserveMenuIndicator(")]
indicator=personal[personal.index("void ObserveMenuIndicator("):personal.index("void Toggle(")]
update=personal[personal.index("void UpdateHud() noexcept"):personal.index("uint32_t HudMode() noexcept")]
toggle=personal[personal.index("void Toggle("):personal.index("void AdvanceSwitch()")]
assert "MenuEligibility eligibility;" in update
assert "ObserveMenuIndicator(eligibility)" in update and "eligibility.Check(point,&reason)" in update
assert "eligibility.Check(point)" in indicator
assert "CanAssignPersonalStorage(point)" in toggle
assert "ShouldSyncObject(ref,GetPlayerStashContainers())" not in obj
assert "ShouldSyncObject(vendor,GetPlayerStashContainers())" not in obj
fixture=r"""
#include <cassert>
#include <cstdint>
#include <set>
#include <vector>
#include <cstring>
template<class T>using Set=std::set<T>;
struct TESObjectREFR {uint32_t formID;bool service{},holding{},allowed{true};};
struct TESFaction {
 struct {const TESObjectREFR* playerInventoryContainer{};const TESObjectREFR* stolenGoodsContainer{};} crimeData;
};
struct ModManager {
 static inline ModManager* current{};
 std::vector<TESFaction*> factions;
 static ModManager* Get(){return current;}
};
namespace NativeTrade{bool IsServiceContainer(const TESObjectREFR* ref){return ref&&ref->service;}}
namespace NativeHomePurchase{bool IsConstructionHoldingContainer(const TESObjectREFR* ref){return ref&&ref->holding;}}
struct ObjectService{
 unsigned checks{};
 bool CanAssignPersonalStorage(TESObjectREFR* point,const char** reason){
  ++checks;*reason=point->allowed?"eligible":"off_limits";return point->allowed;
 }
};
struct World{
 ObjectService objects;
 static World& Get(){static World w;return w;}
 World& ctx(){return *this;}
 template<class T>T& at(){return objects;}
};
""" + filters + eligibility + r"""
int main(){
 TESObjectREFR common{1},jail{2},stolen{3},quest1{0x39CF1},quest2{0x3EF03},service{4,true},holding{5,false,true};
 TESFaction first{{&jail,&stolen}},second{{nullptr,&jail}};
 ModManager manager;manager.factions={nullptr,&first,&second};
 ModManager::current=&manager;
 auto batch=GetPlayerStashContainers();
 const TESObjectREFR* all[]={nullptr,&common,&jail,&stolen,&quest1,&quest2,&service,&holding};
 for(auto* point:all)assert(ShouldSyncObject(point)==ShouldSyncObject(point,batch));
 assert(ShouldSyncObject(&common));
 for(auto* point:all)if(point!=&common)assert(!ShouldSyncObject(point));
 // Actual native changes, not a process or cross-frame snapshot.
 first.crimeData.playerInventoryContainer=&common;
 assert(!ShouldSyncObject(&common));
 ModManager::current=nullptr;
 assert(ShouldSyncObject(&common)&&!ShouldSyncObject(&service)&&!ShouldSyncObject(&quest1));

 auto& objects=World::Get().objects;
 const char* reason=nullptr;
 MenuEligibility frame;
 assert(frame.Check(&common));assert(frame.Check(&common,&reason));
 assert(objects.checks==1&&std::strcmp(reason,"eligible")==0);
 stolen.allowed=false;
 assert(!frame.Check(&stolen));assert(!frame.Check(&stolen,&reason));
 assert(objects.checks==2&&std::strcmp(reason,"off_limits")==0);
 // A new frame reads fresh native eligibility even at the same point.
 stolen.allowed=true;
 MenuEligibility next;
 assert(next.Check(&stolen,&reason)&&objects.checks==3);
 assert(std::strcmp(reason,"eligible")==0);
 assert(!next.Check(nullptr)&&objects.checks==3);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"menu_work.cpp");src.write_text(fixture)
    exe=Path(tmp,"menu_work")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS single-target stash filters match batch rules; HUD eligibility evaluated once per point/frame, next frame fresh")


# QA-01 D: run actual native input buffer/conversion/cursor helpers and
# capture requests against a deterministic Win32/CEF fixture.
input_source=(client/"Services/Generic/InputService.cpp").read_text()
overlay_source=(client/"Services/Generic/OverlayService.cpp").read_text()
overlay_client=(client/"Services/Generic/OverlayClient.cpp").read_text()
def input_body(src,signature):
    start=src.index(signature)
    i=src.index("{",start);end=i+1;depth=1
    while depth:
        depth+=(src[end]=="{")-(src[end]=="}");end+=1
    return src[start:end]+"\n"
parts=[
 input_body(input_source,"bool ReadRawInput("),
 input_body(input_source,"bool ReadCursor("),
 input_body(input_source,"bool DecodeAnsiChar("),
 input_body(overlay_source,"void OverlayService::SetActive("),
 input_body(input_source,"void SetUIActive("),
 input_body(input_source,"void RepairMapCapture("),
 input_body(overlay_client,"void OverlayClient::SetUIVisible("),
]
code=r"""
#include <cassert>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
using UINT=unsigned;using LPARAM=intptr_t;using HRAWINPUT=void*;using HWND=void*;
constexpr UINT RID_INPUT=1,RIM_TYPEKEYBOARD=1,RIM_TYPEMOUSE=0,RIM_TYPEHID=2,MB_PRECOMPOSED=1;
struct RAWINPUTHEADER{UINT dwType{},dwSize{};void* device{};uintptr_t param{};};
struct RAWKEYBOARD{uint16_t keys[8]{};};
struct RAWMOUSE{uint16_t buttons[12]{};};
struct RAWINPUT{RAWINPUTHEADER header{};union Data{RAWKEYBOARD keyboard;RAWMOUSE mouse;Data():mouse{} {}} data;};
RAWINPUT native;
UINT nativeBytes{};
UINT GetRawInputData(HRAWINPUT,UINT,void* p,UINT* size,UINT header){
 assert(header==sizeof(RAWINPUTHEADER)&&*size==sizeof(RAWINPUT));
 if(nativeBytes!=static_cast<UINT>(-1)&&nativeBytes<=*size)std::memcpy(p,&native,nativeBytes);
 return nativeBytes;
}
struct POINT{long x{},y{};};
POINT cursor;bool cursorOK=true,clientOK=true;HWND expectedWindow{};
bool GetCursorPos(POINT* p){if(!cursorOK)return false;*p=cursor;return true;}
bool ScreenToClient(HWND h,POINT*){assert(h==expectedWindow);return clientOK;}
int conversionResult=1,convertedBytes{},convertedCapacity{};
int MultiByteToWideChar(UINT cp,UINT flags,const char* src,int n,wchar_t* out,int cap){
 assert(cp==1251&&flags==MB_PRECOMPOSED&&src);
 convertedBytes=n;convertedCapacity=cap;
 if(conversionResult==1)*out=L'\u0410';
 return conversionResult;
}
constexpr auto BUILD_COMMIT="test";
int ShowCursor(int){return -1;}
constexpr int FALSE=0,VK_RCONTROL=1,VK_F2=2;
bool held{};int GetAsyncKeyState(int){return held?0x8000:0;}
using BSFixedString=const char*;
struct UI{
 static inline bool map{};
 static UI* Get(){static UI u;return &u;}
 bool GetMenuOpen(const char* name){assert(std::string(name)=="MapMenu");return map;}
};
namespace TiltedPhoques{
 struct DInputHook{
  bool enabled{};
  static DInputHook& Get(){static DInputHook h;return h;}
  bool IsEnabled(){return enabled;}void SetEnabled(bool b){enabled=b;}
 };
}
struct Renderer {bool visible{};void SetCursorVisible(bool b){visible=b;}};
struct Client {Renderer* renderer{};Renderer* GetOverlayRenderHandler(){return renderer;}};
struct App {Client client;unsigned enter{},activate{},deactivate{};
 Client* GetClient(){return &client;}
 void ExecuteAsync(const char* n){if(std::string(n)=="enterGame")++enter;
 else if(std::string(n)=="activate")++activate;else if(std::string(n)=="deactivate")++deactivate;}
};
struct OverlayService{
 bool m_active{},m_inGame{};App* m_pOverlay{};
 unsigned versions{};
 void SetActive(bool) noexcept;
 bool GetActive(){return m_active;}bool GetInGame(){return m_inGame;}
 App* GetOverlayApp(){return m_pOverlay;}void SetVersion(const char*){++versions;}
};
struct World{
 static inline bool exists=true;OverlayService overlay;
 static bool Exists(){return exists;}static World& Get(){static World w;return w;}
 OverlayService& GetOverlayService(){return overlay;}
};
struct OverlayClient{Renderer* renderer{};Renderer* GetOverlayRenderHandler(){return renderer;}void SetUIVisible(bool)noexcept;};
"""+"\n".join(parts)+r"""
int main(){
 RAWINPUT received{};
 nativeBytes=static_cast<UINT>(-1);assert(!ReadRawInput(1,received));
 nativeBytes=sizeof(RAWINPUTHEADER)-1;assert(!ReadRawInput(1,received));
 nativeBytes=sizeof(RAWINPUT)+1;assert(!ReadRawInput(1,received));
 native.header.dwType=RIM_TYPEKEYBOARD;nativeBytes=sizeof(RAWINPUTHEADER);native.header.dwSize=nativeBytes;
 assert(!ReadRawInput(1,received));
 nativeBytes=offsetof(RAWINPUT,data)+sizeof(RAWKEYBOARD);native.header.dwSize=nativeBytes;
 assert(ReadRawInput(1,received));
 native.header.dwSize=0;assert(!ReadRawInput(1,received));
 native.header.dwType=RIM_TYPEMOUSE;nativeBytes=offsetof(RAWINPUT,data)+sizeof(RAWMOUSE);native.header.dwSize=nativeBytes;
 assert(ReadRawInput(1,received));
 native.header.dwType=RIM_TYPEHID;assert(!ReadRawInput(1,received));
 POINT p{};expectedWindow=reinterpret_cast<HWND>(1);
 cursorOK=false;assert(!ReadCursor(expectedWindow,p));cursorOK=true;
 clientOK=false;assert(!ReadCursor(expectedWindow,p));clientOK=true;
 cursor={-2,70000};assert(ReadCursor(expectedWindow,p)&&p.x==0&&p.y==65535);
 cursor={100,200};assert(ReadCursor(expectedWindow,p)&&p.x==100&&p.y==200);
 uint16_t key=0xc0;assert(DecodeAnsiChar(1251,key)&&key==0x410&&convertedBytes==1&&convertedCapacity==1);
 key=0x81ff;assert(DecodeAnsiChar(1251,key)&&convertedBytes==2&&convertedCapacity==1);
 conversionResult=0;key=0xc0;assert(!DecodeAnsiChar(1251,key)&&key==0xc0);
 conversionResult=2;assert(!DecodeAnsiChar(1251,key)&&key==0xc0);
 auto& o=World::Get().overlay;auto& hook=TiltedPhoques::DInputHook::Get();
 App app;Renderer r;o.m_pOverlay=&app;app.client.renderer=&r;OverlayClient c{&r};
 hook.enabled=r.visible=true;
 SetUIActive(o,&r,true);
 assert(!o.GetActive()&&!hook.enabled&&!r.visible&&!app.enter);
 c.SetUIVisible(true);assert(!o.GetActive()&&!hook.enabled&&!r.visible);
 o.m_inGame=true;SetUIActive(o,&r,true);
 assert(o.GetActive()&&hook.enabled&&r.visible&&app.activate==1&&app.enter==1);
 c.SetUIVisible(false);assert(!o.GetActive()&&!hook.enabled&&!r.visible&&app.deactivate==1);
 hook.enabled=r.visible=true;UI::map=true;held=true;RepairMapCapture(o);
 assert(hook.enabled&&r.visible);
 held=false;RepairMapCapture(o);assert(!hook.enabled&&!r.visible);
 hook.enabled=r.visible=true;UI::map=false;RepairMapCapture(o);assert(hook.enabled&&r.visible);
 c.SetUIVisible(true);assert(o.GetActive()&&hook.enabled&&r.visible);
 o.m_inGame=false;c.SetUIVisible(true);assert(!o.GetActive()&&!hook.enabled&&!r.visible);
 o.m_inGame=true;c.SetUIVisible(true);c.renderer=nullptr;c.SetUIVisible(false);
 assert(!o.GetActive()&&!hook.enabled&&!r.visible);
}
"""
wnd=input_body(input_source,"LRESULT CALLBACK InputService::WndProc(")
assert wnd.index("!s_pOverlay||!World::Exists()")<wnd.index("s_pOverlay->GetOverlayApp()")
assert wnd.index("if (!ReadRawInput(lParam,input)) return 0;")<wnd.index("imgui.RawInputHandler(input)")
assert wnd.index("RepairMapCapture(*s_pOverlay)")<wnd.index("if (!cursorValid) return 0;")
assert "active&&ReadCursor(hwnd,position)" in wnd and "GetActiveWindow()" not in wnd
assert "!DecodeAnsiChar(s_currentACP,virtualKey)" in wnd
assert "SetEnabled(resumed)" in wnd and "SetCursorVisible(resumed)" in wnd
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"input.cpp";src.write_text(code,encoding="utf-8")
    exe=Path(d)/"input"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS Win32 input: failed/truncated raw data, ANSI output capacity, cursor conversion, rejected activation and orphaned map capture")


# D: actual personal-storage press and click snapshot gate. Reusing the
# same visual mode on another native target is not the same click.
click=input_body(personal,"uint64_t ClickFrame(")
code=r"""
#include <cassert>
#include <atomic>
#include <limits>
#include "PersonalStorageHud.h"
using namespace PersonalStorageHud;
struct TESObjectREFR{uint32_t formID{};};
std::atomic<uint64_t> hudFrame{};
uint32_t hudPoint{};
bool ready=true;TESObjectREFR* current{};
bool Ready(){return ready;}
TESObjectREFR* CurrentPoint(){return current;}
""" + click + r"""
int main(){
 constexpr uint64_t a=(uint64_t(1)<<32)|Common,b=(uint64_t(2)<<32)|Common;
 Point inside{(Left+Right)*.5f,(Top+Bottom)*.5f},outside{.1f,.1f};
 TESObjectREFR first{11},second{22};
 current=&first;hudPoint=11;hudFrame=a;
 assert(ClickFrame(a)==a);
 assert(!ClickFrame(b));
 ready=false;assert(!ClickFrame(a));ready=true;
 current=nullptr;assert(!ClickFrame(a));
 current=&second;assert(!ClickFrame(a));current=&first;
 Press p;bool toggle=true;
 assert(!p.Down(a,outside));
 assert(p.Down(ClickFrame(a),inside));
 assert(p.Up(ClickFrame(a),inside,toggle)&&toggle);
 assert(p.Down(a,inside));hudFrame=b;hudPoint=22;current=&second;
 assert(p.Up(ClickFrame(b),inside,toggle)&&!toggle);
 assert(p.Down(b,inside));current=nullptr;
 assert(!p.Down(ClickFrame(b),outside)&&!p.Captured);
 assert(!p.Up(0,inside,toggle)&&!toggle);
 current=&second;assert(p.Down(b,inside));hudFrame=a;
 assert(!p.Down(ClickFrame(a),outside)&&!p.Captured);
 assert(p.Down(a,inside));assert(p.Up(0,inside,toggle)&&!toggle);
 assert(!p.Down(a,{std::numeric_limits<float>::quiet_NaN(),inside.Y}));
 assert(!p.Down(a,{Right,inside.Y}));
 // Claim acknowledged, but later released before the native menu closes.
 constexpr uint32_t self=1,peer=2,oldTarget=11,newTarget=22;
 const auto close=[&](bool wasAssigned,bool online,uint32_t owner,uint32_t player){
  return DecideSwitch(SwitchPhase::Closing,SwitchAccess(wasAssigned,online,owner,player),
                      false,0,oldTarget,newTarget,true,false);
 };
 assert(close(false,true,self,self)==SwitchAction::Open);
 assert(close(false,true,0,self)==SwitchAction::Cancel);
 assert(close(false,true,peer,self)==SwitchAction::Cancel);
 assert(close(false,true,0,0)==SwitchAction::Cancel);
 assert(close(true,true,0,self)==SwitchAction::Open);
 assert(close(true,true,peer,self)==SwitchAction::Cancel);
 assert(close(false,false,0,0)==SwitchAction::Open);
 assert(close(true,false,0,0)==SwitchAction::Open);
 // Do not reopen before actual native menu close, even with live claim.
 assert(DecideSwitch(SwitchPhase::Closing,SwitchAccess(false,true,self,self),
                    true,oldTarget,oldTarget,newTarget,true,false)==SwitchAction::Wait);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"chest_click.cpp";src.write_text(code)
    exe=Path(d)/"chest_click"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined","-I",str(common),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
chest=input_body(personal,"UI_MESSAGE_RESULTS ChestMessage(")
assert "press.Down(clickFrame,p)" in chest and "press.Up(clickFrame,p,toggle)" in chest
assert "Toggle(frame)" in chest and "ClickFrame(frame)" in chest
assert "hudFrame.load()!=expected" in input_body(personal,"void Toggle(")
switch=input_body(personal,"void AdvanceSwitch()")
assert "SwitchAccess(pending.WasAssigned,online,owner," in switch
assert "DecideSwitch(pending.Phase,valid&&access," in switch
assert switch.index("DecideSwitch(pending.Phase,valid&&access,")<switch.index("!SetAssigned(point,!pending.WasAssigned)")
print("PASS personal chest press and switch: native target, modal absence, stale generation, live claim at close and solo release")

# D: run actual MCM snapshot/read/submit through the existing world epoch,
# including invalid settings, guest access, failed admission and rebind
# in the narrow interval where Queue would otherwise take a new ticket.
mcm=(client/"Services/Generic/McmGameplaySettings.cpp").read_text()
methods="".join(input_body(mcm,s) for s in (
 "void McmGameplaySettings::Publish(","void McmGameplaySettings::Reset(",
 "int32_t McmGameplaySettings::Read(","int32_t McmGameplaySettings::Submit("))
code=r"""
#include <cassert>
#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>
#include <utility>
#include "GameplaySetting.h"
#include "WorldTaskEpoch.h"
struct ServerSettings{
 bool CanEditGameplay{},GreetingsEnabled{},PvpEnabled{},SyncPlayerCalendar{},AutoPartyJoin{},ConsoleCommandsAllowed{},PairQuickSaves{};
 uint32_t Difficulty{},TimeScale{},PeriodicSaveMinutes{},QuickSaveChoice{},QuickSavePeer{};
};
std::atomic<uint64_t> snapshot{};
unsigned refresh{};
namespace Utils{int failed=0;void ShowHudMessage(const char*){++failed;}}
void RefreshOpenMenu(){++refresh;}
namespace McmGameplaySettings{
 void Publish(const ServerSettings&)noexcept;void Reset()noexcept;
 int32_t Read(int32_t)noexcept;int32_t Submit(int32_t,int32_t)noexcept;
}
struct RequestGameplaySetting{uint32_t Key{},Value{};};
struct Transport{
 bool online=true;uint32_t self=10;std::vector<RequestGameplaySetting> sent;
 bool IsOnline(){return online;}uint32_t GetLocalPlayerId(){return self;}
 bool refuse=false;bool Send(RequestGameplaySetting r){if(refuse)return false;sent.push_back(r);return true;}
};
struct Runner{
 WorldTaskEpoch epoch;
 bool race{};std::vector<std::function<void()>> queued;
 uint64_t WorldTicket(){return epoch.Ticket();}
 bool AllowsWorldTicket(uint64_t t){return epoch.Allows(t);}
 void Queue(std::function<void()> fn){
   if(race){epoch.Invalidate();race=false;}
   const auto t=epoch.Ticket();
   if(epoch.Allows(t))queued.emplace_back([this,t,fn=std::move(fn)]{if(epoch.Allows(t))fn();});
 }
 void Drain(){auto tasks=std::move(queued);queued.clear();for(auto& f:tasks)f();}
};
struct World{
 static inline bool exists=true;
 bool loading{},pending{};ServerSettings settings;Runner runner;Transport transport;
 static bool Exists(){return exists;}static World& Get(){static World w;return w;}
 Runner& GetRunner(){return runner;}Transport& GetTransport(){return transport;}
 const ServerSettings& GetServerSettings(){return settings;}
 bool IsLoadingSave(){return loading;}bool IsWorldResetPending(){return pending;}
};
""" + methods + r"""
int main(){
 using namespace McmGameplaySettings;
 auto& w=World::Get();auto& r=w.runner;auto& t=w.transport;
 Reset();assert(Read(0)==0&&!Submit(GameplaySetting::Difficulty,4));
 w.settings.QuickSavePeer=20;w.settings.TimeScale=20;w.settings.Difficulty=2;
 Publish(w.settings);assert(Read(0)==1&&Read(11)==0&&!Submit(GameplaySetting::Difficulty,4));
 w.settings.CanEditGameplay=true;Publish(w.settings);
 assert(Read(0)==2&&Read(11)==1&&Read(GameplaySetting::TimeScale)==20);
 assert(!Submit(-1,0)&&!Submit(GameplaySetting::Difficulty,6)&&!Submit(GameplaySetting::QuickSaveInitiator,3));
 assert(Submit(GameplaySetting::Difficulty,4));assert(t.sent.empty());r.Drain();
 assert(t.sent.size()==1&&t.sent.back().Value==4);
 assert(Submit(GameplaySetting::QuickSaveInitiator,2));r.Drain();
 assert(t.sent.size()==2&&t.sent.back().Value==20);
 assert(Submit(GameplaySetting::QuickSaveInitiator,1));r.Drain();
 assert(t.sent.size()==3&&t.sent.back().Value==10);
 assert(Submit(GameplaySetting::QuickSaveInitiator,2));w.settings.QuickSavePeer=30;r.Drain();
 assert(t.sent.size()==3);
 Publish(w.settings);
 assert(Submit(GameplaySetting::Difficulty,5));w.settings.CanEditGameplay=false;r.Drain();
 assert(t.sent.size()==3);
 w.settings.CanEditGameplay=true;
 assert(Submit(GameplaySetting::Difficulty,5));w.pending=true;r.Drain();w.pending=false;
 assert(t.sent.size()==3);
 assert(Submit(GameplaySetting::Difficulty,5));r.epoch.Invalidate();r.Drain();
 assert(t.sent.size()==3);
 r.race=true;assert(Submit(GameplaySetting::Difficulty,5));r.Drain();
 assert(t.sent.size()==3);
 r.epoch.Suspend();assert(!Submit(GameplaySetting::Difficulty,5));r.epoch.Resume();
 Reset();assert(Read(0)==0&&!Submit(GameplaySetting::Difficulty,5));
 Publish(w.settings);assert(Submit(GameplaySetting::Difficulty,5));r.Drain();
 assert(t.sent.size()==4&&t.sent.back().Value==5);
 w.settings.PairQuickSaves=false;Publish(w.settings);
 t.refuse=true;assert(Submit(GameplaySetting::PairQuickSaves,1));r.Drain();
 assert(Utils::failed==1 && t.sent.size()==4 && Read(9)==0);
 t.refuse=false;assert(Submit(GameplaySetting::PairQuickSaves,1));r.Drain();
 assert(t.sent.size()==5 && t.sent.back().Key==9 && t.sent.back().Value==1 && Read(9)==0);
 w.settings.PairQuickSaves=true;Publish(w.settings);assert(Read(9)==1);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"mcm_epoch.cpp";src.write_text(code)
    exe=Path(d)/"mcm_epoch"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined","-I",str(common),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS MCM confirmed settings, admin/peer checks, original world ticket across enqueue/rebind")

# Compare the actual two footer layouts. A smaller Win32 client (75%) must
# not move the control out of the Skyrim cursor's normalized rectangle.
imgui=(client/"Services/Generic/ImguiService.cpp").read_text()
assert imgui.index("ImGui_ImplWin32_NewFrame();") < imgui.index("io.DisplaySize=buffer;") < imgui.index("ImGui::NewFrame();")
assert "QueueToggle()" in personal and "ClickFrame(frame)) Toggle(frame)" in personal
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"footer.cpp"
    src.write_text(r"""
#include <cassert>
#include "PersonalStorageHud.h"
using namespace PersonalStorageHud;
int main(){
    for (auto width:{1280,1920,2560}) {
        const float h=width*9.f/16;
        const Point p{width*.54f/width,h*.9375f/h};
        assert(Hit(p)&&!Hit({.9f,.95f})&&!Hit({.4f,.9375f}));
        assert(Left>.41f&&Right<.69f&&Top>.91f&&Bottom<.98f);
        Press press;bool toggle=false;
        assert(press.Down(5,p)&&press.Up(5,p,toggle)&&toggle);
    }
}
""".replace("#include <cassert>","#include <cassert>\n#include <initializer_list>"))
    exe=Path(d)/"footer"
    subprocess.run(["g++","-std=c++20","-I",str(client.parent/"common"),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS footer row, mouse capture and shared HUD viewport ordering")
