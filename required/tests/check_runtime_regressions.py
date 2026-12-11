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
