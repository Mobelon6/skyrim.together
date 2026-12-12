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
