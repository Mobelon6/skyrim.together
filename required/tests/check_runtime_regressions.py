"""Execute production send/clock/health/quest paths against deterministic engine boundaries."""
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(sys.argv[1]).resolve()
client = root / "Code/client"
services = client / "Services/Generic"
net = root / "Libraries/TiltedConnect/Code/connect/src"


def function(path, signature):
    text = path.read_text()
    start = text.index(signature)
    depth = 0
    for pos in range(text.index("{", start), len(text)):
        depth += (text[pos] == "{") - (text[pos] == "}")
        if not depth:
            return text[start:pos + 1]
    raise ValueError(signature)


cpp = r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
using namespace std::chrono_literals;
namespace TiltedPhoques {using EPacketFlags=int;}
using namespace TiltedPhoques;
using ConnectionId_t=int;
constexpr int kPayload=0,kCompressedPayload=1,k_EResultOK=1;
int ToSteamSendFlags(int flags){return flags;}
namespace snappy {void Compress(char*p,unsigned n,std::string*out){out->assign(p,n);}}
struct Packet{char m_pData[4]{};unsigned m_size=4;char* GetData(){return m_pData+1;}unsigned GetSize(){return m_size-1;}};
struct Interface{int result=0;int SendMessageToConnection(int,char*,unsigned,int,void*){return result;}} socketStub;
struct Client{
 mutable struct{int UncompressedSentBytes{}, SentBytes{};}m_currentFrame;
 int m_connection=1;Interface* m_pInterface=&socketStub;
 bool Send(Packet*,int) const noexcept;
};
struct Server:Client{bool Send(int,Packet*,int) const noexcept;};
"""
for side in ("Client", "Server"):
    cpp += function(net / (side + ".cpp"), "bool " + side + "::Send(")

cpp += r"""
namespace spdlog {template<class...T> void debug(T...){}}
struct RequestHealthChangeBroadcast{unsigned Id,OwnershipEpoch;float DeltaHealth;};
struct ActorValueService{
 struct Pending {unsigned Epoch;float Delta;};
 std::map<unsigned,Pending> m_smallHealthChanges;
 struct Wire{float health=100;void Send(RequestHealthChangeBroadcast p){health+=p.DeltaHealth;}}m_transport;
 void RunSmallHealthUpdates(bool flush=false) noexcept;
 void RunActorValuesUpdates() noexcept;
 void BroadcastActorValues(){m_transport.health=99.5f;}
};
"""
for fn in ("RunSmallHealthUpdates", "RunActorValuesUpdates"):
    cpp += function(services / "ActorValueService.cpp", "void ActorValueService::" + fn + "(")
cpp += """
struct TESQuest {
 enum class State {WaitingPromotion,Running,Stopped,WaitingForStage};
 enum Flags {StageWait=128};uint16_t flags{};uint64_t unkFlags{};State getState();
};
"""
cpp += function(client / "Games/Skyrim/Forms/TESQuest.cpp", "TESQuest::State TESQuest::getState()")
clock = (services / "CalendarService.cpp").read_text()
cpp += """
struct DateTime{float GetDeltaTime(uint64_t aDeltaTick) const noexcept;
 struct{float TimeScale=20;}m_timeModel;
}m_onlineTime;
"""
cpp += function(root / "Code/common/DateTime.cpp", "float DateTime::GetDeltaTime(")
cpp += """
int main(){
 Packet p; Client c; Server s;
 for(int result:{1,25,2}){
    socketStub.result=result;
    assert(c.Send(&p,0)==(result==1));
    assert(s.Send(1,&p,0)==(result==1));
 }
 TESQuest q;
 for(unsigned f=0;f<=65535;f++){
   q.flags=f;assert((q.getState()==TESQuest::State::WaitingForStage)==bool(f&128));
 }
 ActorValueService av;
 av.RunSmallHealthUpdates(true);
 av.m_smallHealthChanges[1]={1,-0.5f};
 av.RunActorValuesUpdates();
 assert(av.m_smallHealthChanges.empty());
 av.RunSmallHealthUpdates(true);
 assert(av.m_transport.health==99.5f);
 for(int fps:{50,60,120})for(float start:{10.f,100.f,128.f,256.f}){
    struct Global{float f;}daysPassed{start};
    struct Clock{Global* GameDaysPassed;} clock{&daysPassed};auto*t=&clock;
    double m_dayRemainder=0;
    for(int i=1;i<=3600*fps;i++){
        uint64_t delta=i*1000/fps-(i-1)*1000/fps;
        if(i==1800*fps)daysPassed.f+=1.f;
"""
cpp += clock[clock.index("    auto& days=t->GameDaysPassed->f;"):clock.index("    if(m_fadeTimer<kTransitionSpeed)")]
cpp += """
    }
    assert(std::abs(24*(daysPassed.f-start)-44)<.001);
 }
}
"""
transport = services / "TransportService.cpp"
assert 'return Client::Send(' in function(transport, 'bool TransportService::Send(')
assert 'ReadPlayerClock(request.PlayerTime)' in function(transport,'void TransportService::OnConnected(')
assert 'return BindSaved(world,ref,d);' in function(services/'LiveDropClient.cpp','bool RestoreCandidate(')
weather = function(services/'WeatherService.cpp','void WeatherService::OnUpdate(')
assert weather.index('m_transport.Send(request)') < weather.index('m_cachedWeatherId=weather->formID')
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp)/"test.cpp"
    path.write_text(cpp)
    subprocess.run(["g++","-std=c++20","-O2",str(path),"-o",str(path.with_suffix(""))],check=True)
    subprocess.run([str(path.with_suffix(""))],check=True)
print("PASS network refusal, health ordering, stage wait, fractional time, drop and weather routing")

# Production close and grant handlers. Failed queue admission cannot leave
# a phantom open session or cause a second grant of a native item.
server = root/"Code/server/Services/TradeService.cpp"
trade = services/"NativeTrade.cpp"
code = r"""
#include <cassert>
#include <chrono>
#include <map>
#include <array>
#include <vector>
#include <cstdint>
using namespace std::chrono_literals;
namespace TradeWire{enum Op{Close,Grant,Stock,Debit,Invited,Offer};
struct Item{struct{unsigned BaseId,ModId;}BaseId;int Count;};
struct Event{TradeWire::Op Op;unsigned Session,Peer,Nonce;Item item;};}
using namespace TradeWire;
using Clock=std::chrono::steady_clock;
struct Inventory{std::vector<Item> Entries;};
struct NotifyTrade{Event Trade;Inventory Contents;};
void ApplySharedContainerDelta(Inventory&,const Item&){}
namespace RuntimeDiagnostics{template<class F> void RecordLazy(const char*,F){}}
namespace fmt{template<class...Args> int format(Args...){return 0;}}
struct Player{
 bool reject=false;
 unsigned grants=0,closes=0;
 bool Send(const NotifyTrade&m){
   grants+=m.Trade.Op==Grant;closes+=m.Trade.Op==Close;
   return !reject;
 }
};
struct World{Player peers[2];World& GetPlayerManager(){return *this;}
 Player* GetById(unsigned id){return &peers[id-1];}
 static bool Exists(){return true;}static World& Get(){static World w;return w;}
 World& GetTransport(){return *this;}bool IsOnline(){return true;}
};
struct TradeService{
 struct Part{unsigned Owner;TradeWire::Item Item;};
 struct Session{std::array<unsigned,2> Players{1,2};Inventory Contributions[2];
 unsigned Grant{},Recipient=2,TakeRequest{};bool Healing{},Closing{};
 Clock::time_point Deadline;std::vector<Part> Pending;};
 World m_world;std::map<unsigned,Session> m_sessions;unsigned m_nextGrant{};
 bool Send(unsigned,Event)noexcept;void Finish(unsigned)noexcept;
 void Publish(unsigned,Session&,unsigned=0,unsigned=0)noexcept;
 void NextGrant(unsigned,Session&)noexcept;
};
"""
for name in ('bool TradeService::Send(', 'void TradeService::Publish(',
             'void TradeService::Finish(', 'void TradeService::NextGrant('):
    code += function(server,name)
code += """
struct Local{unsigned Session{},Peer{};bool Closing{},Open{},RequestPending{},Healing{};Clock::time_point Deadline,RetryClose;}trade;
bool recoverIdle=false;int attempts=0;
void Hide(){}
bool Send(Event e){assert(e.Op==Close && e.Session==7);return ++attempts==2;}
"""
code += function(trade,"static bool CanStartInvitation(")
code += function(trade,"void QueueClose(")+function(trade,"void Finish(bool notify)")
code += """
int main(){
 Event ack{Invited,9,2},incoming{Offer,9,2};
 assert(!CanStartInvitation(ack) && CanStartInvitation(incoming));
 trade.RequestPending=true;trade.Peer=2;
 assert(CanStartInvitation(ack) && CanStartInvitation(incoming));
 trade.Healing=true;
 assert(!CanStartInvitation(ack) && !CanStartInvitation(incoming));
 trade.Healing=false;trade.Peer=3;
 assert(!CanStartInvitation(ack) && !CanStartInvitation(incoming));
 trade={};
 TradeService s;
 auto& p=s.m_world.peers[1];p.reject=true;
 s.Publish(1,s.m_sessions[1]);assert(s.m_sessions.empty());
 auto& pending=s.m_sessions[2];pending.Grant=3;
 s.Publish(2,pending);assert(s.m_sessions.size()==1 && pending.Closing);
 s.Finish(2);
 auto& grant=s.m_sessions[3];grant.Pending.push_back({1,{}});
 s.NextGrant(3,grant);assert(p.grants==1 && s.m_sessions.empty());
 p.reject=false;
 auto& ok=s.m_sessions[4];ok.Pending.push_back({1,{}});
 s.NextGrant(4,ok);assert(p.grants==2 && ok.Grant && !ok.Closing);
 trade.Session=7;Finish(true);
 assert(trade.Closing && !recoverIdle && trade.RetryClose!=Clock::time_point{});
 const auto end=trade.Deadline;
 Finish(true);assert(attempts==1);
 QueueClose(trade.RetryClose);assert(trade.RetryClose==Clock::time_point{} && trade.Deadline==end);
 Finish(false);assert(!trade.Session && recoverIdle);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"trade.cpp"
    path.write_text(code)
    subprocess.run(["g++","-std=c++20","-D_GLIBCXX_ASSERTIONS",str(path),"-o",str(path.with_suffix(""))],check=True)
    subprocess.run([str(path.with_suffix(""))],check=True)
print("PASS trade rejected stock/grant, pending receipt, bounded close retry")

actor = client/"Games/Skyrim/Actor.cpp"
motion = root/"Code/server/Services/InventoryService.cpp"
native = r"""
#include <cassert>
#include <cstdint>
struct LiveDropWire{enum{None,Held,Settling,Released,Restore};};
struct TESForm{
    uint32_t formID=7;
    static inline TESForm* found{};
    static TESForm* GetById(uint32_t id){return id==7?found:nullptr;}
};
struct Actor{};
struct PlayerCharacter{static inline Actor* active{};static Actor* Get(){return active;}};
struct World{
    unsigned epoch=1;bool online=true,loading=false;
    static bool Exists(){return true;}
    static World& Get(){static World w;return w;}
    World& GetRunner(){return *this;}
    World& GetTransport(){return *this;}
    bool IsLoadingSave(){return loading;}
    bool IsOnline(){return online;}
    uint64_t WorldTicket(){return epoch;}
    bool AllowsWorldTicket(uint64_t t){return epoch==t;}
};
""" + function(actor,"struct PlayerItemOperation") + ";\n" + function(motion,"static bool AcceptDropMotion(") + r"""
int main(){
    Actor p,other;TESForm base,replaced;
    PlayerCharacter::active=&p;TESForm::found=&base;
    auto& w=World::Get();PlayerItemOperation op(&base);
    assert(op.Current(&p,&base));
    TESForm::found=&replaced;assert(!op.Current(&p,&base));TESForm::found=&base;
    PlayerCharacter::active=&other;assert(!op.Current(&p,&base));PlayerCharacter::active=&p;
    w.loading=true;assert(!op.Current(&p,&base));w.loading=false;
    w.online=false;assert(!op.Current(&p,&base));
    PlayerItemOperation solo(&base);assert(solo.Current(&p,&base));
    ++w.epoch;assert(!solo.Current(&p,&base));w.online=true;assert(!op.Current(&p,&base));
    using D=LiveDropWire;
    assert(AcceptDropMotion(D::Held,1,0,10,0));
    assert(!AcceptDropMotion(D::Held,2,1,10,11));
    assert(AcceptDropMotion(D::Held,2,1,11,11));
    assert(!AcceptDropMotion(D::Settling,1,1,12,11));
    assert(AcceptDropMotion(D::Released,1,1,12,11));
    assert(!AcceptDropMotion(D::Released,1,2,12,11));
    assert(!AcceptDropMotion(D::Released,1,0,12,11));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"native.cpp"
    path.write_text(native)
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(path),"-o",str(path.with_suffix(""))],check=True)
    subprocess.run([str(path.with_suffix(""))],check=True)
print("PASS player item operation lifetime and late release without stealing a new grab")

activation = r"""
#include <cassert>
#include <chrono>
#include <cstdint>
using namespace std::chrono_literals;
using Clock=std::chrono::steady_clock;
struct World {
    unsigned epoch=2;
    static World& Get(){static World w;return w;}
    static bool Exists(){return true;}
    bool IsGameThread(){return true;}
    bool IsOnline(){return true;}
    bool IsLoadingSave(){return false;}
    World& GetRunner(){return *this;}
    World& GetTransport(){return *this;}
    unsigned WorldTicket(){return epoch;}
    bool AllowsWorldTicket(unsigned t){return epoch==t;}
};
struct TESObjectREFR{unsigned formID=7;};
struct Actor:TESObjectREFR{
    struct State{bool fallen{};bool IsBleedingOut()const{return fallen;}}actorState;
    Actor* GetExtension(){return this;}
    bool IsRemotePlayer(){return true;}
} target;
struct TESForm{static TESObjectREFR* GetById(unsigned id){return id==7?&target:nullptr;}};
template<class T>T* Cast(TESObjectREFR* p){return static_cast<T*>(p);}
namespace RuntimeDiagnostics{template<class F> void RecordLazy(const char*,F){}}
namespace fmt{template<class...Args> int format(Args...){return 0;}}
namespace Utils{void ShowHudMessage(const char*){}}
struct State{
    unsigned Session{},Peer{};
    bool RequestPending{},Incoming{},Closing{},Open{},Healing{};
    Clock::time_point Deadline{};
}trade;
enum {Invite=1,Accept,RescueInvite};
enum class ReturnResult{Complete,NotReady};
struct Message{unsigned op{},session{},peer{};};
Message sent{};
bool Send(Message e){assert(!sent.op);sent=e;return true;}
bool ReadyPlayer(){return true;}
bool SupportedRuntime(){return true;}
bool PartyPeer(World&,unsigned){return true;}
unsigned peer=2;
unsigned NearPeer(World&,TESObjectREFR*,bool){return peer;}
bool Escrow(){return true;}
bool Display(){return true;}
void Finish(bool){trade.Closing=true;}
void (*duringTransfer)(){};
ReturnResult ReturnEscrow(World&){if(duringTransfer)duringTransfer();return ReturnResult::Complete;}
""" + function(trade,"bool TryActivate(TESObjectREFR* target)") + r"""
int main(){
    assert(TryActivate(&target)&&sent.op==Invite&&trade.RequestPending);
    sent={};trade={7,2,false,true};
    duringTransfer=[](){trade.Session=8;};
    assert(TryActivate(&target)&&!sent.op&&!trade.Closing&&trade.Incoming);
    duringTransfer=[](){++World::Get().epoch;};
    assert(TryActivate(&target)&&!sent.op&&!trade.Closing);
    duringTransfer=[](){peer=0;};
    assert(TryActivate(&target)&&!sent.op&&trade.Closing);
    peer=2;trade={9,2,false,true};duringTransfer=nullptr;
    assert(TryActivate(&target)&&sent.op==Accept&&sent.session==9&&!trade.Incoming);
    sent={};trade={};target.actorState.fallen=true;
    assert(TryActivate(&target)&&sent.op==RescueInvite&&trade.Healing);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"activation.cpp"
    path.write_text(activation)
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(path),"-o",str(path.with_suffix(""))],check=True)
    subprocess.run([str(path.with_suffix(""))],check=True)
print("PASS native trade activation, replacement offer, changed world, departed peer, acceptance and rescue")

# Compare base rows for the requested form only, then apply signed native changes.
skyrim=client/"Games/Skyrim"
counts=r"""
#include <cassert>
#include <cstdint>
#include <vector>
struct TESForm{};
struct TESContainer{
    struct Entry{uint32_t count;TESForm* form;};
    Entry** entries;uint32_t count;
    int64_t GetItemCount(TESForm*)const noexcept;
};
struct Row{TESForm* form;int32_t count;};
struct Changes{std::vector<Row*>* entries;};
struct TESObjectREFR{
    TESContainer* base;Changes* changes;
    TESContainer* GetContainer()const{return base;}
    Changes* GetContainerChanges()const{return changes;}
    int64_t GetItemCountInInventory(TESForm*)const noexcept;
};
""" + function(skyrim/"Components/TESContainer.cpp","int64_t TESContainer::GetItemCount(") + function(skyrim/"TESObjectREFR.cpp","int64_t TESObjectREFR::GetItemCountInInventory(") + r"""
int main(){
    TESForm a,b,c;TESContainer::Entry x{2,&a},y{7,&b},z{3,&a};
    TESContainer::Entry* items[]{&x,nullptr,&y,&z};
    TESContainer base{items,4};
    Row taken{&a,-2},other{&b,4};std::vector<Row*> rows{nullptr,&taken,&other};
    Changes changes{&rows};TESObjectREFR r{&base,&changes};
    assert(r.GetItemCountInInventory(&a)==3 && r.GetItemCountInInventory(&b)==11);
    assert(r.GetItemCountInInventory(&c)==0 && r.GetItemCountInInventory(nullptr)==-1);
    taken.count=-6;assert(r.GetItemCountInInventory(&a)==-1);
    rows.clear();assert(r.GetItemCountInInventory(&a)==5);
    x.count=INT32_MAX;assert(r.GetItemCountInInventory(&a)==-1);
    base.entries=nullptr;assert(r.GetItemCountInInventory(&a)==-1);
    base.count=0;assert(r.GetItemCountInInventory(&a)==0);
    changes.entries=nullptr;assert(r.GetItemCountInInventory(&a)==-1);
    r.changes=nullptr;assert(r.GetItemCountInInventory(&a)==-1);
    r.base=nullptr;assert(r.GetItemCountInInventory(&a)==-1);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"counts.cpp"
    path.write_text(counts)
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(path),"-o",str(path.with_suffix(""))],check=True)
    subprocess.run([str(path.with_suffix(""))],check=True)
print("PASS requested item base count, signed adjustments, unknown inventory and overflow")

# Compare the actual scoped animation filter and actual server follower branches.
character_server=(root/"Code/server/Services/CharacterService.cpp").read_text()
rights=character_server[character_server.index("    if (req.Kind==RequestFollowerState::Teammate)"):character_server.index("    if (!req.Npc || !req.Token) return;")]
tests=r"""
#include <cassert>
#include <map>
#include <array>
#include <chrono>
#include <Games/ReplicaTransition.h>
struct Actor{};
struct Id{
    uint32_t BaseId{},ModId{};
    bool operator==(const Id&)const=default;
    explicit operator bool()const{return BaseId!=0;}
    uint64_t LogFormat()const{return (uint64_t(ModId)<<32)|BaseId;}
};
struct RequestFollowerState{enum{Report,Teammate};unsigned Kind;Id Npc;unsigned Token;};
struct NotifyFollowerState{enum{Busy,Free};Id Npc;int Kind{};};
struct Player{unsigned busy{};void Send(NotifyFollowerState s){if(s.Kind==s.Busy)++busy;}};
struct FormIdComponent{struct Id Id;};
struct OwnerComponent{bool NativeFollower=true;};
struct World{
    FormIdComponent form{{55,1}};OwnerComponent owner;
    template<class...T>std::array<int,1> view(){return {0};}
    template<class T>T& get(int){if constexpr(std::is_same_v<T,OwnerComponent>)return owner;else return form;}
}m_world;
namespace RuntimeDiagnostics{template<class F> void RecordLazy(const char*,F){}}
namespace fmt{template<class...Args> int format(Args...){return 0;}}
void BroadcastFollower(Id,unsigned,bool){}
struct FollowerRight{Id Npc;unsigned Owner,Token;bool Confirmed;std::chrono::steady_clock::time_point Deadline;bool Extra{};};
std::map<uint64_t,FollowerRight> m_followerRights;
void apply(Player* player,unsigned id,RequestFollowerState req){
""" + rights + r"""
}
int main(){
    using namespace ReplicaTransition;
    Actor a,b;
    {ScopedReplicaTransition first(&a);
     {ScopedReplicaTransition second(&b);assert(ScopedReplicaTransition::Current==&b);}
     assert(ScopedReplicaTransition::Current==&a);}
    assert(!ScopedReplicaTransition::Current);
    assert(RejectAction(0x489ED,100,0)&&RejectAction(0x13EC9,150,0));
    assert(RejectAction(0x9BB4E,80,90)&&!RejectAction(0x9BB4E,91,90));
    assert(MergeState(0,7u<<14,false)==0);
    assert(MergeState(3u<<14,0,false)==(3u<<14));
    assert(MergeState(7u<<21,2u<<21,false)==(7u<<21));
    assert(MergeState(0,7u<<25,true)==0 && MergeState(0,7u<<25,false)==(7u<<25));
    Player host,leader;Id mod{55,1},standard{99,0};
    apply(&host,4,{1,mod,1});apply(&host,4,{0,standard,0});
    assert(m_followerRights.size()==2);
    apply(&leader,3,{1,mod,1});assert(leader.busy==1);
    apply(&leader,3,{1,mod,0});assert(m_followerRights.at(mod.LogFormat()).Owner==4);
    apply(&host,4,{0,{},0});assert(m_followerRights.size()==1);
    apply(&host,4,{1,mod,0});assert(m_followerRights.empty()&&!m_world.owner.NativeFollower);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)/"replica.cpp"
    path.write_text(tests)
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined","-I",str(client),str(path),"-o",str(path.with_suffix(""))],check=True)
    subprocess.run([str(path.with_suffix(""))],check=True)
print("PASS scoped transition, death/knockdown replay, mod teammate and alias coexistence, leader conflict and dismissal")
