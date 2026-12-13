"""Exercise the actual clean World load boundary with deterministic engine stubs."""
import subprocess, sys, tempfile
from pathlib import Path
root=Path(sys.argv[1])/"Code/client"
world=(root/"World.cpp").read_text()
def function(signature,source=world):
    start=source.index(signature)
    i=source.index("{",start)
    depth=1
    j=i+1
    while depth:
        depth+=(source[j]=="{")-(source[j]=="}")
        j+=1
    return source[start:j]+"\n"
engine=(root/"Games/SaveLoad.cpp").read_text()
assert '0x610480' in engine and '0x605F90' in engine and '1.6.1170.0' in engine
# Exercise the exact native wrapper rather than requiring a particular
# spelling of its return statement. Diagnostic recording must not change
# the call count, result or balanced world boundary.
wrapper = r"""
#include <DiagnosticSession.h>
#include <cassert>
#include <iterator>
#include <memory>
#include <functional>
#include <chrono>
#include <stdexcept>
namespace fmt {
std::string format(const char*,bool value){return value?"accepted=true":"accepted=false";}
}
struct World {
    static inline World* instance{};
    unsigned epoch=1;
    World& GetRunner(){return *this;}
    unsigned WorldTicket(){return epoch;}
    bool AllowsWorldTicket(unsigned t){return epoch==t;}
    bool IsWorldResetPending(){return false;}
    int begins{},ends{},depth{};
    static bool Exists(){return instance!=nullptr;}
    static World& Get(){return *instance;}
    void BeginSaveLoad(){++begins;++depth;}
    void EndSaveLoad(){assert(depth==1);--depth;++ends;}
};
"""
wrapper += function('template <class Fn,class... Args>\nbool WithLoadBoundary(',engine)
wrapper += r"""
struct BGSSaveLoadManager {};
using SaveRequest=bool(BGSSaveLoadManager*,int32_t,uint32_t,const char*);
SaveRequest* realSaveRequest{};
std::atomic<unsigned> nativeSaveDepth{};
"""
wrapper += "namespace spdlog{void info(const char*){}}\n"
wrapper += engine[engine.index("struct PendingSave"):engine.index("bool ObserveSave(")]
wrapper += function('bool ObserveSave(',engine)
wrapper += r"""
BGSSaveLoadManager* SaveManager(){static BGSSaveLoadManager m;return &m;}
unsigned queued{};
auto queueNativeQuick=+[](BGSSaveLoadManager*,uint32_t flag){assert(flag==0xF0000080u);++queued;};
namespace NativeSave {void Poll() noexcept;}
namespace spdlog {void warn(const char*){}}
"""
wrapper += function("bool QueueNamed(",engine)+function("void NativeSave::Poll(",engine)
wrapper += r"""
int calls{};
bool NativeLoad(bool result,int argument){
    ++calls;assert(argument==42);
    if(World::Exists())assert(World::Get().depth==1);
    return result;
}
bool ThrowLoad(){++calls;throw std::runtime_error("native failure");}
bool NativeWrite(BGSSaveLoadManager*,int32_t device,uint32_t stats,const char* name){
    ++calls;assert(nativeSaveDepth.load()==1);
    if(device==5)assert(name&&std::string(name)=="private-name");
    else if(device==4)assert(!name);
    else assert(device==2);
    return stats!=0;
}
int main(int argc,char** argv){
    assert(argc==2);
    World w;World::instance=&w;realSaveRequest=&NativeWrite;
    assert(WithLoadBoundary(&NativeLoad,true,42));
    assert(!WithLoadBoundary(&NativeLoad,false,42));
    assert(calls==2&&w.begins==2&&w.ends==2&&!w.depth);
    auto& recorder=RuntimeDiagnostics::Recorder();
    assert(recorder.Start(std::filesystem::path(argv[1]),"client","test"));
    assert(WithLoadBoundary(&NativeLoad,true,42));
    assert(!WithLoadBoundary(&NativeLoad,false,42));
    assert(calls==4&&w.begins==4&&w.ends==4&&!w.depth);
    try{WithLoadBoundary(&ThrowLoad);assert(false);}catch(const std::runtime_error&){}
    assert(calls==5&&w.begins==5&&w.ends==5&&!w.depth);
    World::instance=nullptr;
    assert(WithLoadBoundary(&NativeLoad,true,42));
    BGSSaveLoadManager manager;
    assert(ObserveSave(&manager,2,1,"private-name"));
    assert(!ObserveSave(&manager,2,0,"private-name"));
    assert(calls==8&&!nativeSaveDepth.load());
    World::instance=&w;
    int done=0;
    auto finish=[&](bool ok,bool adapter){assert(!ok&&adapter);++done;};
    assert(QueueNamed("private-name",nullptr,finish));
    assert(!QueueNamed("second",nullptr,finish));
    NativeSave::Poll();assert(calls==8&&!done&&queued==1);
    assert(ObserveSave(&manager,2,1,"other"));
    assert(!ObserveSave(&manager,4,0,nullptr));
    NativeSave::Poll();assert(!done&&calls==10);
    assert(!ObserveSave(&manager,5,0,nullptr));
    assert(!done&&calls==11);NativeSave::Poll();NativeSave::Poll();assert(done==1);
    assert(QueueNamed("stale",nullptr,finish));++w.epoch;NativeSave::Poll();assert(done==1&&!pendingSave.load());
    assert(QueueNamed("timeout",nullptr,finish));pendingSave.load()->Deadline={};
    NativeSave::Poll();assert(done==2&&!pendingSave.load()&&calls==11);
    bool visible=false;int checks=0;
    realSaveRequest=+[](BGSSaveLoadManager*,int32_t,uint32_t,const char*){return true;};
    assert(QueueNamed("delayed",nullptr,[&](bool ok,bool adapter){assert(ok&&adapter);++done;},
        [&]{++checks;return visible;}));
    assert(ObserveSave(&manager,5,0,nullptr));
    NativeSave::Poll();NativeSave::Poll();assert(done==2&&checks==1&&pendingSave.load());
    visible=true;pendingSave.load()->NextCheck={};NativeSave::Poll();
    assert(done==3&&checks==2&&!pendingSave.load());
    recorder.Stop();recorder.Wait();
    assert(recorder.GetState()==RuntimeDiagnostics::State::Complete);
    std::ifstream in(recorder.Path());
    std::string report((std::istreambuf_iterator<char>(in)),{});
    assert(report.find("native_load_return\taccepted=true")!=std::string::npos);
    assert(report.find("native_load_return\taccepted=false")!=std::string::npos);
    assert(report.find("native_save_return\taccepted=true")!=std::string::npos);
    assert(report.find("native_save_return\taccepted=false")!=std::string::npos);
    assert(report.find("private-name")==std::string::npos);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"wrapper.cpp";path.write_text(wrapper)
    exe=Path(tmp)/"wrapper"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror",
                    "-I",str((root.parent/"common").resolve()),str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe),tmp],check=True)
print("PASS native save/load wrapper returns unchanged result, balances boundary, records opt-in outcomes")
assert 'HookSaveRequest' not in engine and 'Campaign' not in engine
assert 'm_world.NoteWorldLoaded();' in (root/"Services/Generic/DiscoveryService.cpp").read_text()
assert world.index('m_lateReset.exchange') < world.index('m_dispatcher.trigger(PreUpdateEvent')
# A network disconnect can invalidate runner tickets without replacing the ESS.
transport=(root/"Services/Generic/TransportService.cpp").read_text()
assert 'm_world.GetRunner().InvalidateWorld();' in transport
assert 'NativeHomePurchase::ClearWorld' not in transport
assert 'NativeHomePurchase::ClearWorld' not in function('void World::ResetWorldTracking()')
assert 'bool m_isDeathSystemEnabled = false;' in (root/"Services/PlayerService.h").read_text()
code=r"""
#include <atomic>
#include <mutex>
#include <thread>
#include <cassert>
#include <cstdint>
#include <Services/SavedInventoryEvidence.h>
#include <Services/NativeHomePurchase.h>
thread_local uint32_t threadId=1;
uint32_t GetCurrentThreadId(){return threadId;}
struct Transport {
    bool suspended{},replaced{};int resets{};
    void SuspendForSaveLoad(){suspended=true;}
    void ResetForSaveLoad(bool late){assert(suspended);++resets;replaced=late;}
    bool AtTitle(){return suspended;}
};
struct World {
    std::recursive_mutex m_frameMutex;
    std::atomic<unsigned> m_loadDepth{};
    std::atomic<bool> m_lateReset{};
    uint32_t m_gameThreadId=1;
    bool m_inWorldFrame{};
    Transport m_transport;
    int resets{};
    void BeginSaveLoad() noexcept;
    void EndSaveLoad() noexcept;
    void NoteWorldLoaded() noexcept;
    bool IsLoadingSave()const{return m_loadDepth.load()!=0;}
    void ResetWorldTracking(){++resets;}
};
"""
for name in ('void World::BeginSaveLoad()', 'void World::EndSaveLoad()', 'void World::NoteWorldLoaded()'):
    code+=function(name)
code+=r"""
int main(){
    World w;
    SavedInventoryEvidence::Remember(0x1234);
    NativeHomePurchase::PendingWaivers.store(1);
    w.BeginSaveLoad();assert(w.IsLoadingSave()&&w.m_transport.suspended&&w.m_transport.resets==1&&w.resets==1);
    assert(!SavedInventoryEvidence::Known(0x1234));
    assert(NativeHomePurchase::PendingWaivers.load()==0);
    SavedInventoryEvidence::Remember(0x5678);
    NativeHomePurchase::PendingWaivers.store(2);
    w.BeginSaveLoad();w.NoteWorldLoaded();assert(w.m_transport.resets==1&&!w.m_lateReset);
    assert(SavedInventoryEvidence::Known(0x5678));
    assert(NativeHomePurchase::PendingWaivers.load()==2);
    w.EndSaveLoad();assert(w.IsLoadingSave());
    w.EndSaveLoad();assert(!w.IsLoadingSave());
    World worker;
    std::thread loader([&]{threadId=2;worker.BeginSaveLoad();assert(worker.IsLoadingSave());worker.EndSaveLoad();});loader.join();
    assert(worker.m_lateReset&&worker.m_transport.suspended&&!worker.resets&&!worker.m_transport.resets&&!worker.IsLoadingSave());
    assert(!SavedInventoryEvidence::Known(0x5678));
    assert(NativeHomePurchase::PendingWaivers.load()==0);
    World nested;nested.m_inWorldFrame=true;nested.BeginSaveLoad();nested.EndSaveLoad();
    assert(nested.m_lateReset&&!nested.resets&&!nested.m_transport.resets);
    World event;SavedInventoryEvidence::Remember(0x4321);
    NativeHomePurchase::PendingWaivers.store(4);
    event.NoteWorldLoaded();assert(event.m_lateReset&&event.m_transport.suspended);
    assert(!SavedInventoryEvidence::Known(0x4321));
    assert(NativeHomePurchase::PendingWaivers.load()==0);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"test.cpp";path.write_text(code)
    exe=Path(tmp)/"test"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-I",str(root.resolve()),str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS early/nested/worker/native-event load boundaries; native load never gated")
# Exercise the real transport load boundary with the authenticated socket
# modeled independently of the local world gate.
assert 'm_transport.CloseWorld' not in function('void World::BeginSaveLoad()')
assert 'm_transport.ResetForSaveLoad(true)' in world
assert 'opcode==StringCacheUpdate::Opcode' in transport
assert 'opcode==NotifyWorldReload::Opcode' in transport
code=r"""
#include <atomic>
#include <chrono>
#include <cassert>
#include <cstdint>
#include <DiagnosticSession.h>
struct Client {bool socket=true;bool IsConnected()const{return socket;}};
struct RequestWorldReload {uint64_t Token{};};
struct NotifyWorldReload {uint64_t Token{};};
struct DisconnectedEvent {bool replaced,keep;};
struct ConnectedEvent {uint32_t id;bool reload;};
struct Dispatcher {
 int resets{},joins{};bool replaced{};uint32_t id{};
 void trigger(DisconnectedEvent event){assert(event.keep);++resets;replaced=event.replaced;}
 void trigger(ConnectedEvent event){assert(event.reload);++joins;id=event.id;}
};
struct Runner {bool suspended{};void SuspendWorld(){suspended=true;}void ResumeWorld(){suspended=false;}};
struct World {Runner runner;bool loading{},late{};Runner& GetRunner(){return runner;}bool IsLoadingSave(){return loading;}bool IsWorldResetPending(){return loading||late;}};
namespace Utils {void ShowHudMessage(const char*){}}
namespace McmGameplaySettings {int resets{};void Reset() noexcept{++resets;}}
namespace spdlog {template<class...T>void info(const char*,T...){}}
bool titleOpen{},ready=true;
bool TitleOpen(){return titleOpen;}
bool ReadyToConnect(){return ready;}
struct TransportService:Client {
 World m_world;Dispatcher m_dispatcher;
 std::atomic<bool> m_connected{true},m_title{},m_reloadPending{};
 bool m_connectionRequested{true},m_reloadSent{};
 uint64_t m_reloadToken{},sent{};uint32_t m_localPlayerId{42};
 std::chrono::steady_clock::time_point m_reloadDeadline{};
 int closes{};bool closedReplaced{};
 bool AtTitle()const{return m_title;}
 bool HasWorldSession()const{return m_connected||m_connectionRequested;}
 void CloseWorld(bool replaced=false){++closes;closedReplaced=replaced;socket=false;m_connected=false;m_connectionRequested=false;m_reloadPending=false;m_reloadSent=false;}
 bool Send(const RequestWorldReload& request){assert(m_connected&&AtTitle()&&m_reloadPending);sent=request.Token;return socket;}
 void SuspendForSaveLoad() noexcept;
 void ResetForSaveLoad(bool) noexcept;
 bool PrepareWorldFrame() noexcept;
 void HandleWorldReload(const NotifyWorldReload&) noexcept;
};
"""
for name in ('void TransportService::SuspendForSaveLoad()', 'void TransportService::ResetForSaveLoad(', 'bool TransportService::PrepareWorldFrame()', 'void TransportService::HandleWorldReload('):
    code+=function(name,transport)
code+=r"""
int main(){
 TransportService t;
 t.SuspendForSaveLoad();t.ResetForSaveLoad(false);
 assert(McmGameplaySettings::resets==1);
 assert(t.AtTitle()&&t.socket&&t.m_connected&&t.m_world.runner.suspended&&t.m_dispatcher.resets==1&&!t.closes);
 ready=false;assert(!t.PrepareWorldFrame()&&!t.sent);
 ready=true;assert(!t.PrepareWorldFrame()&&t.sent==1);
 t.HandleWorldReload({2});assert(t.AtTitle()&&!t.m_dispatcher.joins);
 t.m_world.late=true;t.HandleWorldReload({1});assert(t.AtTitle()&&!t.m_dispatcher.joins);
 assert(!t.PrepareWorldFrame());t.m_world.late=false;
 t.HandleWorldReload({1});assert(!t.AtTitle()&&t.socket&&t.m_connected&&t.m_dispatcher.id==42&&t.m_dispatcher.joins==1&&!t.m_world.runner.suspended);
 t.SuspendForSaveLoad();t.ResetForSaveLoad(true);assert(t.m_dispatcher.replaced&&!t.closes);
 assert(!t.PrepareWorldFrame()&&t.sent==2);
 t.SuspendForSaveLoad();t.ResetForSaveLoad(true);assert(!t.PrepareWorldFrame()&&t.sent==3);
 t.HandleWorldReload({2});assert(t.AtTitle());
 t.HandleWorldReload({3});assert(!t.AtTitle()&&t.m_dispatcher.joins==2&&!t.closes);
 t.SuspendForSaveLoad();t.ResetForSaveLoad(false);titleOpen=true;
 assert(!t.PrepareWorldFrame()&&t.closes==1&&!t.socket);
 titleOpen=false;
 TransportService timeout;timeout.SuspendForSaveLoad();timeout.ResetForSaveLoad(false);
 assert(!timeout.PrepareWorldFrame());
 timeout.m_reloadDeadline=std::chrono::steady_clock::now()-std::chrono::seconds(1);
 assert(!timeout.PrepareWorldFrame()&&timeout.closes==1&&!timeout.m_reloadPending&&timeout.closedReplaced);
 // A valid ack can arrive just as the player crosses another cell.
 // Do not open the barrier on an unready world or lose the sole ack.
 TransportService transition;transition.SuspendForSaveLoad();transition.ResetForSaveLoad(false);
 assert(!transition.PrepareWorldFrame()&&transition.sent==1);
 ready=false;transition.HandleWorldReload({1});
 assert(transition.AtTitle()&&transition.socket&&transition.m_reloadPending&&!transition.m_reloadSent&&transition.m_reloadToken==2);
 assert(!transition.PrepareWorldFrame()&&transition.sent==1&&!transition.closes);
 transition.HandleWorldReload({1});assert(transition.m_reloadToken==2);
 ready=true;assert(!transition.PrepareWorldFrame()&&transition.sent==2);
 transition.HandleWorldReload({1});assert(transition.AtTitle()&&!transition.m_dispatcher.joins);
 transition.HandleWorldReload({2});assert(!transition.AtTitle()&&transition.m_dispatcher.joins==1&&transition.socket&&!transition.closes);
 TransportService failedSend;failedSend.SuspendForSaveLoad();failedSend.ResetForSaveLoad(false);failedSend.socket=false;
 assert(!failedSend.PrepareWorldFrame()&&failedSend.closes==1&&failedSend.closedReplaced);
 TransportService solo;solo.m_connected=false;solo.socket=false;solo.m_connectionRequested=false;
 const auto priorMcmResets=McmGameplaySettings::resets;
 solo.SuspendForSaveLoad();solo.ResetForSaveLoad(false);
 assert(McmGameplaySettings::resets==priorMcmResets);
 assert(solo.PrepareWorldFrame()&&!solo.AtTitle()&&!solo.closes&&!solo.sent);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"test.cpp";path.write_text(code)
    exe=Path(tmp)/"test"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror","-I",str((root.parent/"common").resolve()),str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS authenticated world reload barrier, stale reply, repeated load, readiness change, failed send, title, timeout and solo")


# Test the production packet gate itself, including a boundary that starts
# inside the parser. Network and engine APIs are deterministic stubs.
code=r"""
#include <atomic>
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <WorldTaskEpoch.h>
template<class T>using UniquePtr=std::unique_ptr<T>;
struct ServerMessage {
    unsigned opcode;explicit ServerMessage(unsigned op):opcode(op){}
    virtual ~ServerMessage()=default;
    unsigned GetOpcode()const{return opcode;}
};
struct AuthenticationResponse:ServerMessage {static constexpr unsigned Opcode=0;};
struct StringCacheUpdate:ServerMessage {static constexpr unsigned Opcode=1;};
struct NotifyWorldReload:ServerMessage {
    static constexpr unsigned Opcode=2;
    NotifyWorldReload():ServerMessage(Opcode){}
};
namespace TiltedPhoques {
struct ViewBuffer{ViewBuffer(uint8_t*,uint32_t){}};
template<class T,class U>UniquePtr<T> CastUnique(UniquePtr<U> p){return UniquePtr<T>(static_cast<T*>(p.release()));}
}
struct Buffer{struct Reader{explicit Reader(TiltedPhoques::ViewBuffer*){}};};
unsigned packetOpcode=3;bool invalidPacket{};
std::function<void()> decodeHook;
struct ServerMessageFactory{
    UniquePtr<ServerMessage> Extract(Buffer::Reader&){
        if(decodeHook)decodeHook();
        if(invalidPacket)return {};
        if(packetOpcode==NotifyWorldReload::Opcode)return std::make_unique<NotifyWorldReload>();
        return std::make_unique<ServerMessage>(packetOpcode);
    }
};
namespace spdlog{void error(const char*){}}
struct Runner{
    WorldTaskEpoch epoch;
    uint64_t WorldTicket()const{return epoch.Ticket();}
    bool AllowsWorldTicket(uint64_t t)const{return epoch.Allows(t);}
};
struct World{
    Runner runner;bool pending{};
    Runner& GetRunner(){return runner;}
    bool IsWorldResetPending()const{return pending;}
};
struct TransportService{
    World m_world;
    std::atomic<bool> m_connected{true},m_title{},m_reloadPending{};
    bool m_connectionRequested=true;
    int auth{},cache{},ack{},game{};
    bool AtTitle()const{return m_title;}
    void HandleWorldReload(const NotifyWorldReload&){++ack;}
    std::function<void(UniquePtr<ServerMessage>&)> m_messageHandlers[4];
    TransportService(){
        m_messageHandlers[0]=[&](auto&){++auth;};
        m_messageHandlers[1]=[&](auto&){++cache;};
        m_messageHandlers[3]=[&](auto&){++game;};
    }
    void OnConsume(const void*,uint32_t);
};
"""
code+=function("void TransportService::OnConsume(",transport)
code+=r"""
int main(){
    TransportService t;uint8_t payload{};
    auto receive=[&](unsigned opcode){packetOpcode=opcode;t.OnConsume(&payload,1);};
    receive(3);assert(t.game==1);
    // Transition begins before parsing finishes.
    decodeHook=[&]{t.m_title=true;t.m_world.runner.epoch.Suspend();t.m_world.pending=true;};
    receive(3);assert(t.game==1);
    decodeHook={};
    // Even in the interval before reloadPending is published, keep cache.
    receive(1);assert(t.cache==1);
    receive(3);assert(t.game==1);
    t.m_reloadPending=true;
    receive(2);assert(t.ack==0);
    t.m_world.pending=false;
    receive(2);assert(t.ack==1);
    receive(3);assert(t.game==1);
    t.m_title=false;t.m_reloadPending=false;t.m_world.runner.epoch.Resume();
    receive(3);assert(t.game==2);
    // Epoch changes even if the gate is open again by dispatch time.
    decodeHook=[&]{t.m_world.runner.epoch.Invalidate();};
    receive(3);assert(t.game==2);
    receive(1);assert(t.cache==2);
    decodeHook={};
    t.m_connected=false;receive(1);assert(t.cache==2);receive(0);assert(t.auth==1);
    t.m_connectionRequested=false;receive(0);assert(t.auth==1);
    t.m_connectionRequested=true;t.m_connected=true;invalidPacket=true;
    receive(3);assert(t.game==2);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"packet.cpp";path.write_text(code)
    exe=Path(tmp)/"packet"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror",
                    "-I",str((root.parent/"common").resolve()),str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS packet gate rechecked after decode; stale gameplay rejected and connection dictionary preserved")

# QA-01 G: execute the real paired-save client, with deterministic game
# state, native results and queued work. Verify party changes invalidate
# pending writes without erasing independently confirmed local save evidence.
paired=(root/"Services/Generic/PairedSaveClient.cpp").read_text()
party=(root/"Services/Generic/PartyService.cpp").read_text()
server_party=(root.parent/"server/Services/PartyService.cpp").read_text()
paired_code=r"""
#include <cassert>
#include <cstdint>
#include <chrono>
#include <algorithm>
#include <vector>
#include <functional>
#include <string>
#include <utility>
#include <PairedSave.h>
namespace RuntimeDiagnostics {template<class F>void RecordLazy(const char*,F&&){}}
namespace fmt {template<class... A>std::string format(const char*,A...){return {};}}
struct NotifyPairedSave{uint64_t Token{};uint8_t Phase{};bool Quick{};uint32_t Initiator{};};
struct RequestPairedSave{uint64_t Token{};uint8_t Phase{};bool Success{};};
namespace Utils{std::vector<std::string> messages;void ShowHudMessage(const char* text){messages.emplace_back(text);}}
namespace NativeSave{
 uint64_t evidence{};
 unsigned writes{},rotations{},resets{};
 bool ready=true;
 bool HasQuick(uint64_t t){return t&&t==evidence;}
 bool QuickReady(){return ready;}
 bool Ready(){return ready;}
 bool WriteQuick(uint64_t t){++writes;evidence=t;return ready;}
 bool WritePeriodic(uint64_t){++writes;return ready;}
 void RotateQuick(uint64_t t){assert(HasQuick(t));++rotations;}
 void RotatePeriodic(uint64_t){++rotations;}
 void ResetEvidence(){++resets;evidence=0;}
}
struct Transport{
 bool online=true;
 uint32_t id=1;
 std::vector<RequestPairedSave> replies;
 bool IsOnline()const{return online;}
 uint32_t GetLocalPlayerId()const{return id;}
 bool Send(const RequestPairedSave& msg){replies.push_back(msg);return true;}
};
struct Party{
 bool joined=true;
 std::vector<uint32_t> members{1,2};
 bool IsInParty()const{return joined;}
 const auto& GetPartyMembers()const{return members;}
};
struct Settings{bool PairQuickSaves=true,CanStartPairedQuick=true;};
struct Runner{
 std::vector<std::function<void()>> queued;
 void Queue(std::function<void()> fn){queued.push_back(std::move(fn));}
 void Drain(){auto work=std::move(queued);queued.clear();for(auto& f:work)f();}
};
struct World{
 bool loading{};
 Transport transport;
 Party party;
 Settings settings;
 Runner runner;
 static World& Get(){static World w;return w;}
 static bool Exists(){return true;}
 bool IsLoadingSave()const{return loading;}
 Transport& GetTransport(){return transport;}
 Party& GetPartyService(){return party;}
 const Settings& GetServerSettings()const{return settings;}
 Runner& GetRunner(){return runner;}
};
namespace PairedSaveClient{
 void Reset()noexcept;void PartyChanged()noexcept;void WriteFinished(uint64_t,bool)noexcept;
 uint64_t NextQuickToken()noexcept;
 bool RequestQuick(uint64_t,bool=false)noexcept;
 void OnMessage(const NotifyPairedSave&)noexcept;
}
"""
paired_code+="\n".join(l for l in paired.splitlines() if not l.startswith("#include"))+"\n"
paired_code+=r"""
int main(){
 using namespace PairedSave;
 auto& w=World::Get();
 auto notice=[](uint64_t t,Phase p,bool q=false,uint32_t i=0){
  PairedSaveClient::OnMessage({t,p,q,i});
 };
 PairedSaveClient::Reset();
 auto& r=w.transport.replies;
 NativeSave::evidence=100;
 assert(PairedSaveClient::RequestQuick(100)&&r.back().Phase==QuickStart);
 notice(100,Prepare,true,1);assert(r.back().Success&&r.back().Phase==Prepare);
 notice(100,Complete,true,1);w.runner.Drain();assert(!NativeSave::rotations);
 notice(100,Write,true,1);w.runner.Drain();
 assert(r.back().Success&&r.back().Phase==Write&&NativeSave::writes==0);
 notice(100,Complete,true,1);w.runner.Drain();assert(NativeSave::rotations==1);
 // A completed round must not be reported as failed on a later roster change.
 auto messages=Utils::messages.size();PairedSaveClient::PartyChanged();
 assert(Utils::messages.size()==messages);
 // Membership update before the pending write drains. Even if the
 // roster becomes a duo again, it cannot revive the old round.
 notice(101,Prepare);notice(101,Write);
 PairedSaveClient::PartyChanged();w.party.members={1,2,3};
 w.party.members={1,3};PairedSaveClient::PartyChanged();
 w.runner.Drain();assert(!NativeSave::writes&&NativeSave::evidence==100);
 auto count=r.size();notice(101,Prepare);notice(101,Write);w.runner.Drain();assert(r.size()==count);
 // A quick request sent but not yet prepared is cancelled locally.
 NativeSave::evidence=102;
 assert(PairedSaveClient::RequestQuick(102));
 PairedSaveClient::PartyChanged();assert(NativeSave::evidence==102);
 // A subsequent real round works normally and retains the initiator's file.
 assert(PairedSaveClient::RequestQuick(103)==false);
 NativeSave::evidence=103;assert(PairedSaveClient::RequestQuick(103));
 notice(103,Prepare,true,1);notice(103,Write,true,1);w.runner.Drain();
 notice(103,Partial,true,1);w.runner.Drain();assert(NativeSave::rotations==1&&NativeSave::evidence==103);
 // Another actual successful periodic round works after cancellation.
 notice(104,Prepare);notice(104,Write);w.runner.Drain();assert(NativeSave::writes==1);
 assert(r.back().Phase==Prepare);
 PairedSaveClient::WriteFinished(103,true);assert(r.back().Phase==Prepare);
 PairedSaveClient::WriteFinished(104,true);assert(r.back().Phase==Write&&r.back().Success);
 notice(104,Complete);w.runner.Drain();assert(NativeSave::rotations==2);
 // Native write accepted, files missing. Allow peer write but never report pair success.
 assert(PairedSaveClient::RequestQuick(105,true));
 notice(105,Prepare,true,1);assert(r.back().Success);
 notice(105,Write,true,1);w.runner.Drain();assert(!r.back().Success);
 notice(105,Partial,true,1);w.runner.Drain();assert(NativeSave::rotations==2);
 auto resets=NativeSave::resets;PairedSaveClient::Reset();
 assert(NativeSave::resets==resets+1&&!NativeSave::evidence);
 // Existing server Round result/deadline/duplicate contracts.
 uint64_t next=120000;bool retry=false;
 RetryPreparation(Partial,false,1000,next,retry);RetryPreparation(Cancelled,true,1000,next,retry);
 assert(!retry&&next==120000);RetryPreparation(Cancelled,false,1000,next,retry);
 assert(retry&&next==31000);RetryPreparation(Cancelled,false,1100,next,retry);assert(next==31000);
 Round round;round.Start(200,1,3,1000);
 assert(round.Reply(200,1,Prepare,true,1001)==Idle);
 assert(round.Reply(200,1,Prepare,true,1002)==Idle);
 assert(round.Reply(200,3,Prepare,true,1002)==Write);
 assert(round.Reply(200,1,Write,true,1003)==Idle);
 assert(round.Reply(200,3,Write,false,1004)==Partial);
 round.Start(201,1,3,1000,true);
 assert(round.Expired(5999)==Idle&&round.Expired(6000)==Cancelled);
 assert(round.Reply(201,1,Prepare,false,6000)==Idle);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"paired_save.cpp";path.write_text(paired_code)
    exe=Path(tmp)/"paired_save"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",
                    "-I",str((root.parent/"common").resolve()),str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
# Admission at the actual roster mutation points, not leader changes.
for signature in ("void PartyService::OnPartyInfo(","void PartyService::OnPartyJoined(","void PartyService::DestroyParty("):
    assert "PairedSaveClient::PartyChanged()" in function(signature,party)
for signature,mutation in (("void PartyService::OnPlayerJoin(","party.Members.push_back(acEvent.pPlayer)"),
                           ("void PartyService::OnPartyAcceptInvite(","party.Members.push_back(pSelf)"),
                           ("void PartyService::RemovePlayerFromParty(","members.erase(")):
    route=function(signature,server_party)
    assert route.index("SendPairedSave(party,")<route.index(mutation)
    assert route.index("party.Save={};party.NextSave=0;")<route.index(mutation)
print("PASS paired save native write/rotation, partial result, stale roster work, local evidence and server round expiry")

# QA-01 G: run the production rotation against real temporary files.
# Model only native path/owner/readiness and SKSE companion requirements.
rotation_code=r"""
#include <SavePool.h>
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>
#include <utility>
#include <strings.h>
namespace fs=std::filesystem;
int _stricmp(const char* a,const char* b){return strcasecmp(a,b);}
namespace RuntimeDiagnostics {template<class F>void RecordLazy(const char*,F&&){}}
namespace fmt {template<class... A>std::string format(const char*,A...){return {};}}
namespace spdlog {template<class... A>void warn(const char*,A...){}}
struct WrittenSave {uint64_t Token{};fs::path Ess;std::string Owner;};
WrittenSave proof;
WrittenSave& Evidence(SavePool::Kind){return proof;}
fs::path dir;
const std::string owner="00000001_0_41";
bool SaveReady(bool){return true;}
int SaveManager(){return 0;}
struct PlayerCharacter {static int Get(){return 0;}};
std::string SaveOwner(int,int){return owner;}
fs::path NativeSavePath(const std::string& name){return dir/name;}
uint32_t PoolLimit(SavePool::Kind){return 2;}
"""
file_checks=r"""
#include <unordered_set>
#include <cstdio>
namespace spdlog {void warn(const char*){}}
constexpr int GENERIC_WRITE=1,FILE_SHARE_READ=2,CREATE_NEW=3,FILE_ATTRIBUTE_NORMAL=4;
constexpr auto INVALID_HANDLE_VALUE=nullptr;
bool denyMarker=false;
auto CreateFileW(const char* path,int,int,void*,int mode,int,void*){
 assert(mode==CREATE_NEW);
 return denyMarker?nullptr:std::fopen(path,"wx");
}
void CloseHandle(std::FILE* file){std::fclose(file);}
bool OrdinaryFile(const fs::path& p){return fs::is_regular_file(p)&&fs::file_size(p)>0;}
bool IsScriptExtenderLoaded(){return true;}
""" + engine[engine.index('std::filesystem::path Companion('):engine.index('uint32_t PoolLimit(')]
rotation_code+=file_checks+function('void RotateNamed(',engine)
rotation_code+=r"""
fs::path add(unsigned number,uint64_t token,bool complete=true,
             std::string character=owner){
 auto path=dir/("Save"+std::to_string(number)+"_"+character+
    "_STMQuick-"+std::to_string(token)+"_000000_20261211194730_1_1.ess");
 std::ofstream(path)<<"ESS";
 if(complete)std::ofstream(Companion(path))<<"SKSE";
 return path;
}
void reset(const fs::path& root,const char* name){dir=root/name;fs::create_directory(dir);}
int main(int argc,char** argv){
 assert(argc==2);using SavePool::Kind;
 reset(argv[1],"numbered");
 auto ordinary=dir/"Save4_manual.ess";std::ofstream(ordinary)<<"ordinary";
 auto periodic=dir/("Save5_"+owner+"_STMPeriodic-01-300_000000_20261211194730_1_1.ess");
 std::ofstream(periodic)<<"ESS";std::ofstream(Companion(periodic))<<"SKSE";
 for(unsigned i=1;i<=7;++i){
   SavePool::Slots slots;
   for(const auto& item:fs::directory_iterator(dir)){
     auto path=item.path();
     if(path.extension()!=".ess")continue;
     auto entry=SavePool::Parse(path.stem().string(),owner,Kind::Quick);
     if(entry&&ConfirmedFiles(path))slots.Include(*entry);
   }
   auto slot=slots.Next(2);assert(slot==1+(i-1)%2);
   auto token=400+i;
   auto path=dir/("Save"+std::to_string(10+i)+"_"+owner+"_STMQuick-0"+std::to_string(slot)+"-"+
                  std::to_string(token)+"_000000_20261211194730_1_1.ess");
   std::ofstream(path)<<"ESS";std::ofstream(Companion(path))<<"SKSE";
   proof={token,path,owner};RotateNamed(token,Kind::Quick);
   unsigned count=0;SavePool::LatestQuick latest;
   for(const auto& item:fs::directory_iterator(dir)){
     if(item.path().extension()!=".ess")continue;
     auto entry=SavePool::Parse(item.path().stem().string(),owner,Kind::Quick);
     if(entry){assert(ConfirmedFiles(item.path()));++count;latest.Consider(*entry);}
   }
   assert(count==std::min(i,2u)&&latest.Ready()&&latest.Number==10+i);
   assert(fs::exists(ordinary)&&ConfirmedFiles(periodic));
 }
 reset(argv[1],"local-order");
 auto first=add(1,900),second=add(2,100),fresh=add(3,200);
 auto foreign=add(4,300,true,"00000002_0_42");
 auto manual=dir/"Save5_manual.ess";std::ofstream(manual)<<"manual";
 proof={200,fresh,owner};RotateNamed(200,Kind::Quick);
 assert(!fs::exists(first)&&!fs::exists(Companion(first)));
 assert(ConfirmedFiles(second)&&ConfirmedFiles(fresh)&&ConfirmedFiles(foreign)&&fs::exists(manual));
 reset(argv[1],"incomplete");
 first=add(1,101);auto incomplete=add(2,102,false);fresh=add(3,103);
 proof={103,fresh,owner};RotateNamed(103,Kind::Quick);
 assert(ConfirmedFiles(first)&&fs::exists(incomplete)&&ConfirmedFiles(fresh));
 reset(argv[1],"rejected");
 first=add(1,101);second=add(2,102);fresh=add(3,103);
 assert(MarkFailedWrite(second));
 assert(!MarkFailedWrite(second));
 rejectedNamedSaves.clear();
 proof={103,fresh,owner};RotateNamed(103,Kind::Quick);
 assert(ConfirmedFiles(first)&&CompleteFiles(second)&&!ConfirmedFiles(second)&&ConfirmedFiles(fresh));
 reset(argv[1],"ambiguous-number");
 first=add(1,101);second=add(1,102);fresh=add(2,103);
 proof={103,fresh,owner};RotateNamed(103,Kind::Quick);
 assert(ConfirmedFiles(first)&&ConfirmedFiles(second)&&ConfirmedFiles(fresh));
 reset(argv[1],"ambiguous-token");
 first=add(1,101);second=add(2,101);fresh=add(3,103);
 proof={103,fresh,owner};RotateNamed(103,Kind::Quick);
 assert(ConfirmedFiles(first)&&ConfirmedFiles(second)&&ConfirmedFiles(fresh));
 reset(argv[1],"newer-local");
 first=add(1,101);fresh=add(2,103);second=add(3,102);
 proof={103,fresh,owner};RotateNamed(103,Kind::Quick);
 assert(ConfirmedFiles(first)&&ConfirmedFiles(second)&&ConfirmedFiles(fresh));
 reset(argv[1],"missing-proof");
 first=add(1,101);second=add(2,102);fresh=add(3,103,false);
 proof={103,fresh,owner};RotateNamed(103,Kind::Quick);
 assert(ConfirmedFiles(first)&&ConfirmedFiles(second)&&fs::exists(fresh));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"rotation.cpp";path.write_text(rotation_code)
    exe=Path(tmp)/"rotation"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",
                    "-I",str((root.parent/"common").resolve()),str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe),tmp],check=True)
print("PASS production save rotation: local write order, incomplete files, ambiguous identity and missing proof")

# QA-01 G: actual SKSE adapter callback implementation with the native
# serialization ABI modeled in-process. No Skyrim or Win32 runtime claimed.
cosave_code=r"""
#include <cassert>
#include <stdexcept>
#include <Bridge.cpp>
struct TestRecord{U type,version;Bytes bytes;bool shortRead{};};
std::vector<TestRecord> records;
size_t nextRecord{};
bool writeFail{},writeThrow{};
bool writeRecord(U type,U version,const void* ptr,U length){
    if(writeThrow)throw std::runtime_error("modeled SKSE stream failure");
    if(writeFail)return false;
    const auto* p=static_cast<const uint8_t*>(ptr);
    records.push_back({type,version,Bytes(p,p+length),false});
    return true;
}
bool next(U* type,U* version,U* length){
    if(nextRecord==records.size())return false;
    const auto& r=records[nextRecord++];
    *type=r.type;*version=r.version;*length=static_cast<U>(r.bytes.size());
    return true;
}
U readRecord(void* out,U length){
    const auto& r=records[nextRecord-1];
    if(r.shortRead)return length-1;
    assert(length==r.bytes.size());std::memcpy(out,r.bytes.data(),length);return length;
}
bool resolve(U in,U* out){
    if(in==0x02000001)return false;
    *out=in>=0xff000000u?in:in+0x01000000u;return true;
}
Bytes emptyStock(U form,U cell,U flags){
    Bytes bytes;Append(bytes,Header{form,cell,0,flags});return bytes;
}
int main(){
    Serialization api{};
    api.WriteRecord=writeRecord;api.GetNextRecordInfo=next;
    api.ReadRecordData=readRecord;api.ResolveFormId=resolve;
    Revert(&api);assert(!STMCoSaveAny());
    const auto stock=emptyStock(0x01000010,0x01000020,ExactCycle);
    assert(STMCoSavePut(stock.data(),static_cast<U>(stock.size())));
    const DropBinding drop{42,0xff000010,0x01000030,0x01000020,2};
    assert(STMCoSaveDropPut(&drop));
    // A disconnected session must not retain exact replacement authority.
    STMCoSaveDetach();
    assert(STMCoSaveFlags(0x01000010)==Restored);
    assert(STMCoSaveAny()&&STMCoSaveDropSeen(42));
    // A later positively observed live cycle can publish exact data again.
    assert(STMCoSavePut(stock.data(),static_cast<U>(stock.size())));
    assert(STMCoSaveFlags(0x01000010)==ExactCycle);
    const auto initial=STMCoSaveWriteStamp();
    Save(&api);auto stamp=STMCoSaveWriteStamp();
    assert(stamp!=initial&&(stamp&1)&&records.size()==2);
    auto saved=records;
    writeFail=true;Save(&api);
    auto failure=STMCoSaveWriteStamp();
    assert(failure!=stamp&&!(failure&1)&&STMCoSaveAny()&&STMCoSaveDropSeen(42));
    writeFail=false;writeThrow=true;
    // SKSE's actual caller catches exceptions. This callback must not
    // terminate through a noexcept boundary and must retain pending data.
    try{Save(&api);assert(false);}catch(const std::runtime_error&){}
    assert(STMCoSaveWriteStamp()!=failure&&!(STMCoSaveWriteStamp()&1));
    assert(STMCoSaveAny()&&STMCoSaveDropSeen(42));
    writeThrow=false;records=saved;
    Revert(&api);assert(!STMCoSaveAny()&&!STMCoSaveDropSeen(42));
    // The full record, remapped form and cell, restored rather than exact
    // cycle; known empty remains a real pending record.
    nextRecord=0;Load(&api);
    assert(!STMCoSaveRead(0x01000010,nullptr,0));
    assert(STMCoSaveRead(0x02000010,nullptr,0)==sizeof(Header));
    assert(STMCoSaveFlags(0x02000010)==Restored);
    DropBinding restored{};assert(STMCoSaveDropRead(drop.Form,&restored));
    assert(restored.Token==42&&restored.Base==0x02000030&&restored.Cell==0x02000020);
    // Unsupported, unresolved and short reads cannot publish empty stock
    // or inherit pending data from a previous ESS.
    records.clear();
    records.push_back({Record,Version+1,stock,false});
    records.push_back({Record,Version,emptyStock(0x02000001,0x01000020,0),false});
    records.push_back({Record,Version,stock,true});
    nextRecord=0;Load(&api);
    assert(!STMCoSaveAny()&&!STMCoSaveDropSeen(42));
    records=saved;nextRecord=0;Load(&api);assert(STMCoSaveAny());
    records.clear();nextRecord=0;Load(&api);
    assert(!STMCoSaveAny()&&!STMCoSaveDropSeen(42));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"cosave.cpp";path.write_text(cosave_code)
    (Path(tmp)/"Windows.h").write_text("#pragma once\n#define __declspec(x)\ninline void OutputDebugStringA(const char*){}\n")
    exe=Path(tmp)/"cosave"
    subprocess.run(["g++","-std=c++20","-pthread","-Wall","-Wextra","-Werror",
                    "-I",tmp,"-I",str((root.parent/"common").resolve()),
                    "-I",str((root.parent/"stm_cosave").resolve()),str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
# Compile the full named-save function, including timestamp construction
# and adapter export lookup, rather than only asserting source order.
named=function("bool WriteNamed(uint64_t token,SavePool::Kind kind,bool paired) noexcept",engine)
named_code=r"""
namespace spdlog{void info(const char*){}}
#include <SavePool.h>
#include <cassert>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <ctime>
#include <charconv>
#include <string>
#include <strings.h>
namespace fs=std::filesystem;
int _stricmp(const char* a,const char* b){return strcasecmp(a,b);}
int gmtime_s(std::tm* out,const std::time_t* in){return gmtime_r(in,out)?0:1;}
struct WrittenSave{uint64_t Token{};fs::path Ess;std::string Owner;};
WrittenSave proof;
WrittenSave& Evidence(SavePool::Kind){return proof;}
fs::path dir;
const std::string owner="00000001_0_41";
struct PlayerCharacter {
 static PlayerCharacter* Get(){static PlayerCharacter p;return &p;}
 unsigned GetLevel(){return 1;}
};
int* SaveManager(){static int m;return &m;}
std::string SaveOwner(int*,PlayerCharacter*){return owner;}
namespace NativeSave {bool Ready(){return true;}}
bool SaveReady(bool){return true;}
uint32_t PoolLimit(SavePool::Kind){return 2;}
bool WriteNamed(uint64_t,SavePool::Kind,bool=true) noexcept;
fs::path NativeSavePath(const std::string& name){return dir/name;}
""" + file_checks + r"""
namespace RuntimeDiagnostics {template<class F>void RecordLazy(const char*,F&&){}}
namespace fmt {
 std::string format(const char*,uint32_t number,const std::string& own,std::string_view marker,
                    unsigned slot,uint64_t token,const char* stamp,unsigned level){
   return "Save"+std::to_string(number)+"_"+own+"_"+std::string(marker)+"0"+std::to_string(slot)+"-"+std::to_string(token)+
     "_000000_"+stamp+"_"+std::to_string(level)+"_1";
 }
 // Exact diagnostic overload only: a generic variadic overload would
 // win over the filename overload for the mutable char stamp[16].
 std::string format(const char*,bool,bool,bool,bool){return {};}
 std::string format(const char*,uint64_t,unsigned,bool,bool,bool){return {};}
 std::string format(const char*,uint64_t,const char*){return {};}
}
unsigned nativeCalls{};
bool exportPresent=true,callback=true,success=true,accepted=true;
uint64_t writeEvidence{};
uint64_t AdapterStamp(){return writeEvidence;}
void* GetModuleHandleW(const wchar_t*){return exportPresent?&exportPresent:nullptr;}
auto GetProcAddress(void*,const char*){return &AdapterStamp;}
bool ObserveSave(int*,int,uint32_t,const char* name){
 ++nativeCalls;
 const auto entry=SavePool::Parse(name,owner,SavePool::Kind::Quick);
 assert(entry&&entry->Slot==(nativeCalls==1?1u:2u));
 assert(entry&&entry->Number==nativeCalls&&entry->Token==1000u*nativeCalls);
 auto ess=dir/(std::string(name)+".ess");auto co=ess;co.replace_extension(".skse");
 std::ofstream(ess)<<"ESS";std::ofstream(co)<<"SKSE";
 if(callback)writeEvidence=(writeEvidence&~uint64_t{1})+2+(success?1:0);
 return accepted;
}
"""
named_code+=r"""
namespace PairedSaveClient {void WriteFinished(uint64_t,bool){} bool RequestQuick(uint64_t,bool){return false;}}
namespace Utils {void ShowHudMessage(const char*){}}
void FinishLocalQuick(uint64_t,uint32_t){}
template<class F,class V>bool QueueNamed(const std::string& name,uint64_t (*stamp)(),F finish,V visible){
 (void)visible;
 auto before=stamp?stamp():0;
 bool ok=ObserveSave(nullptr,2,0,name.c_str());
 auto after=stamp?stamp():0;
 finish(ok,!stamp||(before!=after&&(after&1)));
 return true;
}
"""
named_code+=named
named_code+=r"""
int main(int argc,char** argv){
 assert(argc==2);dir=argv[1];using SavePool::Kind;
 assert(WriteNamed(1000,Kind::Quick)&&proof.Token==1000&&nativeCalls==1);
 auto first=proof.Ess;assert(ConfirmedFiles(first));
 success=false;assert(WriteNamed(2000,Kind::Quick)&&!proof.Token&&nativeCalls==2);
 assert(ConfirmedFiles(first));
 assert(!HasFailureMarker(first));
 assert(rejectedNamedSaves.size()==1&&CompleteFiles(*rejectedNamedSaves.begin()));
 auto failed=*rejectedNamedSaves.begin();
 assert(fs::file_size(FailureMarker(failed))==0);
 rejectedNamedSaves.clear();
 assert(!ConfirmedFiles(failed));
 SavePool::LatestQuick latest;
 for(const auto& item:fs::directory_iterator(dir)){
   auto path=item.path();
   if(path.extension()!=".ess")continue;
   auto entry=SavePool::Parse(path.stem().string(),owner,Kind::Quick);
   if(entry && ConfirmedFiles(path))latest.Consider(*entry);
 }
 assert(latest.Ready() && latest.Number==1);
 denyMarker=true;
 success=true;callback=false;assert(WriteNamed(3000,Kind::Quick)&&!proof.Token&&nativeCalls==3);
 assert(rejectedNamedSaves.size()==1);
 auto denied=*rejectedNamedSaves.begin();
 assert(!ConfirmedFiles(denied)&&!HasFailureMarker(denied));
 denyMarker=false;
 callback=true;accepted=false;assert(WriteNamed(4000,Kind::Quick)&&!proof.Token&&nativeCalls==4);
 accepted=true;exportPresent=false;callback=false;
 assert(WriteNamed(5000,Kind::Quick)&&proof.Token==5000&&nativeCalls==5);
 assert(ConfirmedFiles(first)&&ConfirmedFiles(proof.Ess)&&first!=proof.Ess);
 SavePool::Slots slots;
 assert(slots.Next(0)==0&&slots.Next(21)==0);
 for(unsigned i=1;i<=13;++i){
   const auto slot=slots.Next(5);assert(slot==(i-1)%5+1);
   slots.Include({i,100+i,slot});
 }
 assert(slots.Next(5)==4&&slots.Next(6)==6);
 assert(!SavePool::Parse("Save9_00000001_0_41_STMQuick-00-9_000000_20261211194730_1_1",owner,Kind::Quick));
 assert(!SavePool::Parse("Save9_00000001_0_41_STMQuick-21-9_000000_20261211194730_1_1",owner,Kind::Quick));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"named_save.cpp";path.write_text(named_code)
    exe=Path(tmp)/"named_save"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",
                    "-I",str((root.parent/"common").resolve()),str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe),tmp],check=True)
# Exercise the exact client admission expression for old optional adapters.
pending_source=(root/"Services/Generic/PendingInventorySave.cpp").read_text()
read_pending=function("bool PendingInventorySave::Read(",pending_source)
flag_expression=read_pending.split("exactCycle=",1)[1].split(";",1)[0]
flags_code=r"""
#include <STMCoSaveFormat.h>
#include <cassert>
using namespace STMCoSave;
bool Exact(uint32_t flags){
 Header h{};h.Flags=flags;return """
flags_code+=flag_expression+";\n}\n"
flags_code+=r"""
int main(){
 assert(Exact(ExactCycle));
 assert(!Exact(ExactCycle|Restored));
 assert(!Exact(ExactCycle|Conflict));
 assert(!Exact(Restored));
 assert(!Exact(0));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"pending_flags.cpp";path.write_text(flags_code)
    exe=Path(tmp)/"pending_flags"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",
                    "-I",str((root.parent/"common").resolve()),str(path),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS production named save and detached snapshot admission; write evidence and optional adapter fallback")
print("PASS production SKSE callbacks: write failure/exception evidence, remap, revert, empty/missing/version/short records")

# The named F9 path must defer to the same native eligibility decision as
# QuickSaveLoadHandler. A rejected request leaves the original button route.
quick_test=r"""
#include <cassert>
#include <atomic>
struct BGSSaveLoadManager{} manager;
BGSSaveLoadManager* SaveManager(){return &manager;}
bool realLoadRequest=true;
std::atomic<unsigned> nativeSaveDepth{};
struct World{
 static bool Exists(){return true;}
 static World& Get(){static World w;return w;}
 bool IsSaveFrame(){return true;}
 bool IsLoadingSave(){return false;}
 World& GetTransport(){return *this;}
 World& GetOverlayService(){return *this;}
 bool AtTitle(){return false;}
 bool GetActive(){return false;}
};
using BSFixedString=const char*;
struct UI{
 static UI* Get(){static UI u;return &u;}
 bool GetMenuOpen(BSFixedString){return false;}
 unsigned numPausesGame{};
};
struct PlayerCharacter{static bool Get(){return true;}};
bool allow=false;
unsigned calls=0;
bool predicate(BGSSaveLoadManager* p){assert(p==&manager);++calls;return allow;}
""" + engine[engine.index('using CanQuickLoad='):engine.index('bool RequestLatestQuickLoad()')] + r"""
int main(){
 assert(!QuickLoadReady());
 canQuickLoad=predicate;
 assert(!QuickLoadReady() && calls==1);
 allow=true;
 UI::Get()->numPausesGame=1;
 assert(!QuickLoadReady() && calls==1);
 UI::Get()->numPausesGame=0;
 assert(QuickLoadReady() && calls==2);
 allow=false;
 assert(!QuickLoadReady() && calls==3);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/'quick_load.cpp'
    path.write_text(quick_test)
    subprocess.run(['g++','-std=c++20','-Wall','-Werror',str(path),'-o',str(path.with_suffix(''))],check=True)
    subprocess.run([str(path.with_suffix(''))],check=True)
assert function('bool RequestLatestQuickLoad()',engine).count('QuickLoadReady()')==2
print("PASS F9: native admission, paused menu, queued readiness recheck")

# Compare local F5 with the extra restrictions for cooperative requests.
# Exercise the exact predicate and the actual server membership lookup.
code=r"""
#include <algorithm>
#include <cassert>
#include <atomic>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>
namespace RuntimeDiagnostics {template<class F> void RecordLazy(const char*,F&& f){f();}}
namespace fmt {std::string format(const char*,const char* reason){return reason;}}
std::atomic<unsigned> nativeSaveDepth{};
int* SaveManager(){static int m;return &m;}
bool allowed=true;
bool predicateSave(int* m,bool quick){assert(m==SaveManager()&&quick);return allowed;}
auto* canQuickSave=&predicateSave;
struct World{
 bool loading{};
 static World& Get(){static World w;return w;}
 static bool Exists(){return true;}
 bool IsSaveFrame(){return true;}bool IsLoadingSave(){return loading;}
 World& GetTransport(){return *this;}bool AtTitle(){return false;}
 World& GetOverlayService(){return *this;}bool GetActive(){return false;}
};
struct PlayerCharacter{
 bool combat{};
 static PlayerCharacter* Get(){static PlayerCharacter p;return &p;}
 bool GetNiNode(){return true;}PlayerCharacter* GetParentCellEx(){return this;}
 bool IsAttached(){return true;}bool IsDead(){return false;}bool IsInCombat(){return combat;}
 struct State{bool IsBleedingOut(){return false;}} actorState;
};
using BSFixedString=const char*;
struct UI{
 unsigned numPausesGame{},numDisablePauseMenu{};
 static UI* Get(){static UI u;return &u;}bool IsUnpausedMenuOpen(){return false;}
 bool GetMenuOpen(const char*){return false;}
};
namespace BSInputEnableManager{bool move=true;bool IsMovementControlsEnabled(){return move;}}
struct Player {std::optional<uint32_t> JoinedPartyId;Player& GetParty(){return *this;}};
struct PartyService{
 struct Party{std::vector<Player*> Members;};
 std::map<uint32_t,Party> m_parties;
 const Party* GetById(uint32_t id)const noexcept{return m_parties.count(id)?&m_parties.at(id):nullptr;}
 bool IsPlayerInParty(Player*)const noexcept;
 Party* GetPlayerParty(Player*)noexcept;
};
"""+function("bool SaveReady(bool paired) noexcept\n{",engine)+function("bool PartyService::IsPlayerInParty(",server_party)+function("PartyService::Party* PartyService::GetPlayerParty(",server_party)+r"""
int main(){
 assert(SaveReady(false)&&SaveReady(true));
 canQuickSave=nullptr;assert(!SaveReady(false)&&!SaveReady(true));canQuickSave=&predicateSave;
 PlayerCharacter::Get()->combat=true;assert(SaveReady(false)&&!SaveReady(true));
 PlayerCharacter::Get()->combat=false;
 BSInputEnableManager::move=false;assert(SaveReady(false)&&!SaveReady(true));
 BSInputEnableManager::move=true;
 allowed=false;assert(!SaveReady(false)&&!SaveReady(true));allowed=true;
 UI::Get()->numPausesGame=1;assert(!SaveReady(false)&&!SaveReady(true));UI::Get()->numPausesGame=0;
 World::Get().loading=true;assert(!SaveReady(false)&&!SaveReady(true));World::Get().loading=false;
 nativeSaveDepth=1;assert(!SaveReady(false)&&!SaveReady(true));
 PartyService svc; Player p{1},other{1};
 assert(!svc.GetPlayerParty(nullptr)&&!svc.GetPlayerParty(&p)&&svc.m_parties.empty());
 svc.m_parties[1].Members.push_back(&p);
 assert(svc.GetPlayerParty(&p)&&!svc.GetPlayerParty(&other));
 svc.m_parties[1].Members.clear();assert(!svc.GetPlayerParty(&p));
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"admission.cpp";src.write_text(code)
    exe=Path(d)/"admission"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS local F5 vs cooperative readiness, native denial and stale party membership")

# Sender failure is terminal. Never duplicate a native write or wait for a
# response to a packet the transport refused.
dispatch=r"""
#include <PairedSave.h>
#include <vector>
#include <string>
#include <cassert>
namespace RuntimeDiagnostics {template<class F> void RecordLazy(const char*,F&& f){f();}}
struct NotifyPairedSave{uint64_t Token{};uint8_t Phase{};bool Quick{};uint32_t Initiator{};};
struct Player {
 uint32_t id;bool fail{};std::vector<uint8_t> sent{};
 auto GetId(){return id;}
 bool Send(const NotifyPairedSave& msg){
   if(fail){fail=false;return false;}
   sent.push_back(msg.Phase);return true;
 }
};
struct PartyService{
 struct Party{std::vector<Player*> Members;PairedSave::Round Save{};};
 void SendPairedSave(Party&,PairedSave::Phase)noexcept;
};
"""+function('void PartyService::SendPairedSave(',server_party)+r"""
int main(){
 using namespace PairedSave;
 PartyService s;Player a{1},b{2};PartyService::Party p{{&a,&b}};
 p.Save.Start(1,1,2,0,true);b.fail=true;s.SendPairedSave(p,Prepare);
 assert(!p.Save.Token&&a.sent.back()==Cancelled&&b.sent.back()==Cancelled);
 p.Save.Start(2,1,2,1,true);s.SendPairedSave(p,Prepare);
 assert(p.Save.Token==2&&a.sent.back()==Prepare&&b.sent.back()==Prepare);
 auto n=b.sent.size();a.fail=true;s.SendPairedSave(p,Write);
 assert(!p.Save.Token&&b.sent.size()==n+1&&b.sent.back()==Partial);
 p.Save.Start(3,1,2,2,true);n=a.sent.size();b.fail=true;s.SendPairedSave(p,Write);
 assert(!p.Save.Token&&a.sent.size()==n+2&&a.sent[n]==Write&&a.sent.back()==Partial);
 p.Save.Start(4,1,2,3,true);a.fail=true;s.SendPairedSave(p,Complete);
 assert(b.sent.back()==Complete);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"dispatch.cpp";src.write_text(dispatch)
    exe=Path(d)/"dispatch"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-I",str(root.parent/"common"),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS server refusal before prepare and either write, no duplicated write")

buttons=r"""
#include <cassert>
#include <functional>
#include <strings.h>
#define _stricmp strcasecmp
struct SaveButton{const char* UserEvent;float Value,Held;};
struct World{
 bool frame=false; unsigned epoch=1; std::function<void()> pending;
 static World& Get(){static World w;return w;}static bool Exists(){return true;}
 bool IsSaveFrame(){return frame;}bool IsLoadingSave(){return false;}
 World& GetRunner(){return *this;}World& GetTransport(){return *this;}
 bool AtTitle(){return false;}unsigned WorldTicket(){return epoch;}
 bool AllowsWorldTicket(unsigned id){return id==epoch;}
 void Queue(std::function<void()> f){pending=f;}
 void run(){frame=true;pending();frame=false;}
};
namespace RuntimeDiagnostics{template<class F> void RecordLazy(const char*,F f){f();}}
struct UI{unsigned numPausesGame{};static UI* Get(){static UI u;return &u;}};
unsigned nativeSaveDepth{},flag{},original{},calls{};
bool ok=true,allowed=true;
bool TryPoolCommand(bool){assert(World::Get().frame);++calls;return ok;}
int* SaveManager(){static int m;return &m;}
auto canQuickLoad=+[](int*){return allowed;};
auto canQuickSave=+[](int*,bool){return allowed;};
auto originalQuickButton=+[](void*,const SaveButton*){++original;return true;};
auto queueNativeQuick=+[](int*,unsigned f){flag=f;};
"""+function("bool HookQuickButton(",engine)+r"""
int main(){
 auto& w=World::Get();
 SaveButton b{"Quicksave",1,0};
 assert(HookQuickButton(nullptr,&b));b.UserEvent=nullptr;
 assert(!original&&!calls);w.run();assert(calls==1&&!flag);
 b.UserEvent="Quickload";ok=false;HookQuickButton(nullptr,&b);w.run();assert(flag==0xD0000400u);
 b.UserEvent="Quicksave";HookQuickButton(nullptr,&b);w.run();assert(flag==0xF0000200u);
 flag=0;HookQuickButton(nullptr,&b);++w.epoch;w.run();assert(!flag&&calls==3);
 allowed=false;HookQuickButton(nullptr,&b);w.run();assert(!flag&&calls==4);
 w.frame=true;HookQuickButton(nullptr,&b);assert(original==1&&calls==5);
 b.Held=1;HookQuickButton(nullptr,&b);assert(original==2&&calls==5);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"buttons.cpp";src.write_text(buttons)
    exe=Path(d)/"buttons"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS F5/F9 dispatch: borrowed input, epoch change, native fallback and refusal")
