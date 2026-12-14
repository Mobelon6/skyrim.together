"""Compile selected production connection routines with deterministic DNS/Steam substitutes."""
from pathlib import Path
import subprocess, tempfile, sys
connect=Path(sys.argv[1],"Code/connect/src/Client.cpp").read_text()
transport=Path(sys.argv[2],"Code/client/Services/Generic/TransportService.cpp").read_text()
def section(src,start,end):
    return src[src.index(start):src.index(end,src.index(start))]
dns=section(connect,"    bool Client::Connect(const std::string&","    bool Client::Connect(const SteamNetworkingIPAddr&")
close=section(connect,"    void Client::Close()","    void Client::Update()")
status=section(connect,"    void Client::OnSteamNetConnectionStatusChanged(","    void Client::HandleMessage(")
disconnect=section(transport,"void TransportService::OnDisconnected(","void TransportService::OnUpdate()")
harness=r"""
#include <string>
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <utility>
#include <netdb.h>
#include <netinet/in.h>
#include <cstdint>
constexpr int k_HSteamNetConnection_Invalid=0, UV_ECANCELED=-125;
struct uv_loop_t {void* data;};
struct uv_getaddrinfo_t {uv_loop_t* loop;};
using uv_req_t=uv_getaddrinfo_t;
using Callback=void(*)(uv_getaddrinfo_t*,int,addrinfo*);
uv_getaddrinfo_t* pending{};
Callback cb{};
int submitError{}, cancelled{}, addressFrees{}, allocations{};
int uv_getaddrinfo(uv_loop_t* loop,uv_getaddrinfo_t* h,Callback callback,const char*,const char*,void*) {
 if(submitError)return submitError;
 assert(!pending);h->loop=loop;pending=h;cb=callback;return 0;
}
int uv_cancel(uv_req_t*){++cancelled;return -16;} // UV_EBUSY
void uv_freeaddrinfo(addrinfo*){++addressFrees;}
struct Allocator {
 static Allocator* GetDefault(){static Allocator a;return &a;}
 void* Allocate(size_t n){++allocations;return std::malloc(n);}
 void Free(void* p){--allocations;std::free(p);}
};
struct SteamNetworkingIPAddr {
 void SetIPv4(uint32_t,uint16_t){}
 void SetIPv6(const unsigned char*,uint16_t){}
};
enum {k_ESteamNetworkingConnectionState_None,k_ESteamNetworkingConnectionState_ClosedByPeer,
 k_ESteamNetworkingConnectionState_ProblemDetectedLocally,k_ESteamNetworkingConnectionState_Connecting,
 k_ESteamNetworkingConnectionState_Connected};
struct SteamNetConnectionStatusChangedCallback_t{int m_hConn; struct{int m_eState;} m_info; int m_eOldState;};
struct Steam {int closes{};void CloseConnection(int,int,const char*,bool){++closes;}};
struct Clock {void Reset(){}};
struct Client {
 enum EDisconnectReason{kTimeout,kLocalProblem,kKicked,kCannotResolve,kAborted,kNormal};
 uv_loop_t loop{this}; void* m_pLoop=&loop; void* m_pHandle{};bool m_dnsCancelled{};
 int m_connection{};Steam steam;Steam* m_pInterface=&steam;Clock m_clock;
 int connects{}, disconnects{};EDisconnectReason reason{};
 bool Connect(const std::string&) noexcept;
 bool Connect(const SteamNetworkingIPAddr&) noexcept {++connects;m_connection=7;return true;}
 void Close() noexcept;
 void OnSteamNetConnectionStatusChanged(SteamNetConnectionStatusChangedCallback_t*);
 void OnDisconnected(EDisconnectReason r){++disconnects;reason=r;}
};
void deliver(int status,addrinfo* address){
 auto* h=std::exchange(pending,nullptr);assert(h);cb(h,status,address);
}
struct DisconnectedEvent{bool WorldReplaced; explicit DisconnectedEvent(bool v=false):WorldReplaced(v){}};
struct ConnectionErrorEvent{std::string ErrorDetail;};
struct Dispatcher{int game{},errors{};bool replaced{};void trigger(DisconnectedEvent e){++game;replaced=e.WorldReplaced;}void trigger(ConnectionErrorEvent){++errors;}};
namespace McmGameplaySettings {int resets{};void Reset(){++resets;}}
struct Runner{int invalidations{};void InvalidateWorld(){++invalidations;}};
struct Overlay{int calls{};void ExecuteAsync(const char*){++calls;}};
struct OverlayService{Overlay overlay;Overlay* GetOverlayApp(){return &overlay;}};
struct World {Runner runner;OverlayService ui;int resets{};void MarkTrackingReset(){++resets;}Runner& GetRunner(){return runner;}OverlayService& GetOverlayService(){return ui;}};
namespace spdlog {template<class... T>void warn(const char*,T...){}}
struct TransportService {
 using EDisconnectReason=Client::EDisconnectReason;
 static constexpr auto kAborted=Client::kAborted;
 bool m_connected{},m_connectionRequested{},title{};
 bool m_worldReplaced{},m_reloadSent{};
 std::atomic<bool> m_reloadPending{};
 std::string m_serverPassword="secret";
 unsigned m_localPlayerId=42;
 World m_world;Dispatcher m_dispatcher;
 bool AtTitle(){return title;}
 void OnDisconnected(EDisconnectReason);
};
"""
main=r"""
int main(){
 Client c;
 sockaddr_in ip{};addrinfo address{};address.ai_family=AF_INET;
 address.ai_addr=reinterpret_cast<sockaddr*>(&ip);
 assert(c.Connect(std::string("host:1234")));
 assert(!c.Connect(std::string("other")));
 c.Close();assert(cancelled==1&&c.m_pHandle&&c.m_dnsCancelled);
 assert(!c.Connect(std::string("other")));
 deliver(0,&address); // DNS completes successfully despite uv_cancel failure
 assert(!c.m_pHandle&&!c.connects&&c.disconnects==1&&c.reason==Client::kAborted);
 assert(!allocations&&addressFrees==1);
 submitError=-1;assert(!c.Connect(std::string("host")));assert(!allocations&&!c.m_pHandle);
 submitError=0;assert(c.Connect(std::string("host")));deliver(-1,nullptr);
 assert(c.reason==Client::kCannotResolve&&!allocations);
 assert(c.Connect(std::string("host")));deliver(0,&address);assert(c.connects==1&&c.m_connection==7);
 SteamNetConnectionStatusChangedCallback_t late{6,{k_ESteamNetworkingConnectionState_ClosedByPeer},k_ESteamNetworkingConnectionState_Connected};
 c.OnSteamNetConnectionStatusChanged(&late);assert(c.m_connection==7&&!c.steam.closes);
 late.m_hConn=7;c.OnSteamNetConnectionStatusChanged(&late);assert(!c.m_connection&&c.steam.closes==1);
 TransportService t;t.m_connectionRequested=true;t.OnDisconnected(Client::kCannotResolve);
 assert(!t.m_dispatcher.game&&t.m_dispatcher.errors==1&&t.m_world.ui.overlay.calls==1);
 assert(!t.m_connectionRequested&&t.m_serverPassword.empty()&&!t.m_localPlayerId);
 assert(McmGameplaySettings::resets==1);
 t.m_connected=true;t.m_connectionRequested=true;t.OnDisconnected(Client::kKicked);
 assert(t.m_world.resets==1&&McmGameplaySettings::resets==2);
 assert(t.m_dispatcher.game==1&&t.m_dispatcher.errors==1);
 t.OnDisconnected(Client::kAborted);assert(t.m_dispatcher.game==1);
 t.m_connected=true;t.m_connectionRequested=true;t.m_reloadPending=true;t.m_reloadSent=true;
 t.OnDisconnected(Client::kTimeout);assert(t.m_dispatcher.game==2&&t.m_dispatcher.replaced&&!t.m_reloadPending&&!t.m_reloadSent);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"test.cpp");src.write_text(harness+dns+close+status+disconnect+main)
    exe=Path(tmp,"test")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-I",str(Path(sys.argv[2],"Code/common").resolve()),str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS cancelled DNS completion, duplicate request, submission failure, stale connection status, unauthenticated disconnect and authenticated tracking invalidation")

# QA-01 G: execute actual Extract and control codecs with a modeled bit reader.
import re
encoding=Path(sys.argv[2])/"Code/encoding"
messages=encoding/"Messages"
opcodes=(encoding/"Opcodes.h").read_text()
factory_code=""
for direction in ("Client","Server"):
    enum=re.search(r"enum "+direction+r"Opcode\s*:[^{]+\{(.*?)\}",opcodes,re.S).group(1)
    expected=set(re.findall(r"\bk\w+\b",enum))-{f"k{direction}OpcodeMax"}
    header=(messages/f"{direction}MessageFactory.h").read_text()
    types=re.search(r"CreateMessageVisitor<(.*?)>;",header,re.S).group(1)
    actual=[re.search(r"\bOpcode\s*=\s*(k\w+)",(messages/(name.strip()+".h")).read_text()).group(1) for name in types.split(",")]
    assert len(actual)==len(set(actual)) and set(actual)==expected,(direction,set(actual)^expected)
    factory=(messages/f"{direction}MessageFactory.cpp").read_text()
    factory_code+=factory[factory.index(f"UniquePtr<{direction}Message> {direction}MessageFactory::Extract("):]+"\n"
scalar_names=("RequestGameplaySetting","RequestPairedSave","NotifyPairedSave","RequestWorldReload","NotifyWorldReload","RequestDiagnosticCapture","NotifyDiagnosticCapture")
scalar_code="\n".join("\n".join(l for l in (messages/(name+".h")).read_text().splitlines() if not l.startswith("#")) for name in scalar_names)
route_names=("RequestQuestUpdate","NotifyQuestUpdate","ActivateRequest","NotifyActivate")
def stripped(path):
    return "\n".join(l for l in path.read_text().splitlines() if not l.startswith("#"))
route_code=stripped(encoding/"Structs/WireRead.h")+"\n"+"\n".join(stripped(messages/(name+".h"))+"\n"+stripped(messages/(name+".cpp")) for name in route_names)
fixture=r"""
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>
#include <utility>
#include <string>
#include <type_traits>
template<class T>using UniquePtr=std::unique_ptr<T>;
namespace TiltedPhoques {
struct Buffer{
 struct Writer{
  std::vector<bool> bits;
  void WriteBits(uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)bits.push_back((v>>i)&1);}
  void WriteBytes(const uint8_t* p,size_t n){while(bits.size()%8)bits.push_back(false);for(size_t i=0;i<n;++i)WriteBits(p[i],8);}
 };
 struct Reader{
  const std::vector<bool>& bits;size_t limit{},pos{};
  bool ReadBits(uint64_t& v,unsigned n){
   v=0;
   for(unsigned i=0;i<n;++i){
    if(pos>=limit)return false;
    v|=uint64_t(bits[pos++])<<i;
   }
   return true;
  }
  bool ReadBytes(uint8_t* p,size_t n){
   pos=(pos+7)/8*8;
   if(pos>limit||n>(limit-pos)/8)return false;
   for(size_t i=0;i<n;++i){uint64_t v{};if(!ReadBits(v,8))return false;p[i]=static_cast<uint8_t>(v);}
   return true;
  }
 };
};
using String=std::string;
struct Serialization{
 static void WriteVarInt(Buffer::Writer& w,uint64_t v){
  do{w.WriteBits(v,7);v>>=7;w.WriteBits(v!=0,1);}while(v);
 }
 static void WriteString(Buffer::Writer& w,const String& v){
  WriteVarInt(w,v.size());w.WriteBytes(reinterpret_cast<const uint8_t*>(v.data()),v.size());
 }
};
}
using TiltedPhoques::Buffer;
using TiltedPhoques::Serialization;
struct GameId{
 uint32_t BaseId{},ModId{};
 explicit operator bool()const{return BaseId||ModId;}
 bool operator==(const GameId&)const=default;
 void Serialize(Buffer::Writer& w)const{Serialization::WriteVarInt(w,BaseId);Serialization::WriteVarInt(w,ModId);}
};
""" + opcodes.replace("#pragma once","") + r"""
struct ClientMessage{
 ClientOpcode opcode;
 explicit ClientMessage(ClientOpcode op):opcode(op){}
 ClientOpcode GetOpcode()const{return opcode;}
 virtual ~ClientMessage()=default;
 virtual void SerializeRaw(Buffer::Writer&)const noexcept{}
 virtual void DeserializeRaw(Buffer::Reader&)noexcept{}
};
struct ServerMessage{
 ServerOpcode opcode;
 explicit ServerMessage(ServerOpcode op):opcode(op){}
 ServerOpcode GetOpcode()const{return opcode;}
 virtual ~ServerMessage()=default;
 virtual void SerializeRaw(Buffer::Writer&)const noexcept{}
 virtual void DeserializeRaw(Buffer::Reader&)noexcept{}
};
struct ClientMessageFactory{UniquePtr<ClientMessage> Extract(Buffer::Reader&)const noexcept;};
struct ServerMessageFactory{UniquePtr<ServerMessage> Extract(Buffer::Reader&)const noexcept;};
std::function<UniquePtr<ClientMessage>(Buffer::Reader&)> s_clientMessageExtractor[kClientOpcodeMax];
std::function<UniquePtr<ServerMessage>(Buffer::Reader&)> s_serverMessageExtractor[kServerOpcodeMax];
""" + factory_code + scalar_code + route_code + r"""
template<class M,class Check>void exercise(M msg,Check check){
 Buffer::Writer w;msg.SerializeRaw(w);
 for(size_t n=0;n<w.bits.size();++n){
  Buffer::Reader r{w.bits,n};M result=msg;
  result.DeserializeRaw(r);assert(check(result,false));
 }
 Buffer::Reader r{w.bits,w.bits.size()};M result;
 result.DeserializeRaw(r);assert(check(result,true));
}
template<class M>void questRoutes(){
 for(unsigned status=0;status<=M::QuestStateReport;++status){
  M m{};m.Id={123,1};m.Stage=7;m.Status=static_cast<uint8_t>(status);m.ClientQuestType=3;
  m.JournalQuest=true;m.RewardCandidate=true;
  // Derive expectations from the fields actually encoded, including optional branches.
  if(status>M::Stopped&&status<M::HomePurchased){m.RewardToken=88;m.RewardItem={77,0};m.RewardPlayer=5;}
  if(status==M::HomeStewardPiece||status==M::HomeTrophyBuilt||status==M::HomeStewardChanged||
     status==M::HomeConstructionPiece||status==M::HomeSavedConstructionPiece){m.HomePart={99,1};m.HomeIndex=2;}
  if(status==M::HomeResidentPurchased){m.HomeIndex=0;m.HomePart={92,1};}
  if(status==M::QuestStateReport)m.Targets="1:2";
  if constexpr(std::is_same_v<M,RequestQuestUpdate>){
   if(status==M::HomeLumberReport||status==M::HomeLumberDelta){m.HomeTicket=10;m.HomeSequence=3;m.HomeBalance=0;}
  }else if(status==M::HomeLumberBalance){m.HomeTicket=10;m.HomeSequence=3;m.HomeBalance=0;}
  if(status==M::HomeStateRequest){m.Id={};m.Stage=0;}
  exercise(m,[&](auto v,bool ok){return ok?v==m:v.Status==0xff;});
  if(status==M::StageUpdate){
   m.Repeat=true;m.Instance=0xffffffffu;m.Targets="repeat";
   exercise(m,[&](auto v,bool ok){return ok?v==m:v.Status==0xff;});
   m.Targets.clear();exercise(m,[&](auto v,bool ok){return ok?v==m:v.Status==0xff;});
  }
  if(status==M::HomeResidentPurchased){
   m.HomeIndex=2;m.HomePart={};exercise(m,[&](auto v,bool ok){return ok?v==m:v.Status==0xff;});
  }
 }
}
template<class M>void activationRoutes(){
 M m{};m.Id={123,1};m.ActivatorId=7;m.PreActivationOpenState=2;
 if constexpr(std::is_same_v<M,ActivateRequest>)m.CellId={456,0};
 exercise(m,[&](auto v,bool ok){return ok?v==m:v.WorkbenchOp==0xff;});
 m.QuestId={43,1};m.QuestItem={99,0};m.QuestAlias=2;m.QuestStage=3;m.PickupCount=1;
 exercise(m,[&](auto v,bool ok){return ok?v==m:v.WorkbenchOp==0xff;});
 m.QuestId={};m.QuestItem={};m.QuestAlias=m.QuestStage=m.PickupCount=0;
 m.WorkbenchOp=1;m.WorkbenchNonce=0xffffffffu;
 exercise(m,[&](auto v,bool ok){return ok?v==m:v.WorkbenchOp==0xff;});
}
int main(){
 questRoutes<RequestQuestUpdate>();questRoutes<NotifyQuestUpdate>();
 activationRoutes<ActivateRequest>();activationRoutes<NotifyActivate>();
 Buffer::Writer overlong;
 for(unsigned i=0;i<5;++i){overlong.WriteBits(127,7);overlong.WriteBits(1,1);}
 Buffer::Reader bad{overlong.bits,overlong.bits.size()};
 uint32_t value=9;assert(!WireRead::UInt32(bad,value)&&value==9);
 unsigned clientCalls=0,serverCalls=0;
 s_clientMessageExtractor[0]=[&](Buffer::Reader&){++clientCalls;return std::make_unique<ClientMessage>(kAuthenticationRequest);};
 s_serverMessageExtractor[0]=[&](Buffer::Reader&){++serverCalls;return std::make_unique<ServerMessage>(kAuthenticationResponse);};
 for(unsigned op:{0u,1u,255u}){
  Buffer::Writer w;w.WriteBits(op,8);
  for(unsigned n=0;n<8;++n){
   Buffer::Reader c{w.bits,n},s{w.bits,n};
   assert(!ClientMessageFactory{}.Extract(c)&&!ServerMessageFactory{}.Extract(s));
  }
  Buffer::Reader c{w.bits,8},s{w.bits,8};
  assert(bool(ClientMessageFactory{}.Extract(c))==(op==0));
  assert(bool(ServerMessageFactory{}.Extract(s))==(op==0));
 }
 assert(clientCalls==1&&serverCalls==1);
 RequestGameplaySetting setting;setting.Key=7;setting.Value=20;
 exercise(setting,[](auto m,bool ok){return ok?m.Key==7&&m.Value==20:!m.Key&&!m.Value;});
 setting.Value=0;exercise(setting,[](auto m,bool ok){return ok?m.Key==7&&!m.Value:!m.Key&&!m.Value;});
 RequestPairedSave req;req.Token=123;req.Phase=2;req.Success=true;
 exercise(req,[](auto m,bool ok){return ok?m.Token==123&&m.Phase==2&&m.Success:!m.Token&&!m.Phase&&!m.Success;});
 NotifyPairedSave ack;ack.Token=123;ack.Phase=3;ack.Quick=true;ack.Initiator=7;
 exercise(ack,[](auto m,bool ok){return ok?m.Token==123&&m.Phase==3&&m.Quick&&m.Initiator==7:!m.Token&&!m.Phase&&!m.Quick&&!m.Initiator;});
 RequestWorldReload reload;reload.Token=123;
 exercise(reload,[](auto m,bool ok){return m.Token==(ok?123u:0u);});
 NotifyWorldReload done;done.Token=123;
 exercise(done,[](auto m,bool ok){return m.Token==(ok?123u:0u);});
 RequestDiagnosticCapture capture;capture.Local=456;capture.Enabled=true;
 exercise(capture,[](auto m,bool ok){return ok?m.Local==456&&m.Enabled:!m.Local&&!m.Enabled;});
 NotifyDiagnosticCapture link;link.Local=456;link.Server=789;link.Player=7;
 exercise(link,[](auto m,bool ok){return ok?m.Local==456&&m.Server==789&&m.Player==7:!m.Local&&!m.Server&&!m.Player;});
 link.Server=0;exercise(link,[](auto m,bool ok){return ok?m.Local==456&&!m.Server&&m.Player==7:!m.Local&&!m.Server&&!m.Player;});
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"control_protocol.cpp");src.write_text(fixture)
    exe=Path(tmp,"control_protocol")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS opcode coverage, empty/partial/out-of-range/unregistered opcode and complete vs partial control payloads")

assert "aUpdate.Status>NotifyQuestUpdate::QuestStateReport" in (encoding.parent/"client/Services/Generic/QuestService.cpp").read_text()
assert "message.Status>RequestQuestUpdate::QuestStateReport" in (encoding.parent/"server/Services/QuestService.cpp").read_text()
assert "acMessage.WorkbenchOp>NotifyActivate::PersonalOwner" in (encoding.parent/"client/Services/Generic/ObjectService.cpp").read_text()
assert "request.WorkbenchOp>ActivateRequest::PersonalReset" in (encoding.parent/"server/Services/ObjectService.cpp").read_text()

# The signed inventory wire values are uint64_t VarInts (including negative
# deltas). A failed read must preserve the prior complete snapshot.
inventory_code=stripped(encoding/"Structs/Inventory.h")+"\n"+stripped(encoding/"Structs/Inventory.cpp")
actor_code=stripped(encoding/"Structs/ActorValues.h")+"\n"+stripped(encoding/"Structs/ActorValues.cpp")
# Exercise the real vendor request, including the actual GameId void API.
vendor_code=stripped(messages/"AssignObjectsRequest.h")+"\n"+stripped(messages/"AssignObjectsRequest.cpp")
inventory_fixture=fixture[:fixture.index("struct ClientMessage{")]
inventory_fixture=inventory_fixture.replace("#include <cassert>","#include <cassert>\n#include <algorithm>\n#include <optional>\n#include <limits>\n#include <map>")
inventory_fixture=inventory_fixture.replace("using String=std::string;","using String=std::string;\ntemplate<class T>using Vector=std::vector<T>;\ntemplate<class K,class V>using Map=std::map<K,V>;")
inventory_fixture=inventory_fixture.replace(" static void WriteVarInt(", " static void WriteBool(Buffer::Writer& w,bool b){w.WriteBits(b,1);}\n static void WriteFloat(Buffer::Writer& w,float v){w.WriteBytes(reinterpret_cast<const uint8_t*>(&v),sizeof(v));}\n static void WriteVarInt(")
inventory_fixture+=r"""
struct MagicEquipment{
 GameId LeftHandSpell{},RightHandSpell{},Shout{};
 void Serialize(Buffer::Writer& w)const noexcept{
  const bool left=bool(LeftHandSpell),right=bool(RightHandSpell),shout=bool(Shout);
  Serialization::WriteBool(w,left);Serialization::WriteBool(w,right);Serialization::WriteBool(w,shout);
  if(left)LeftHandSpell.Serialize(w);
  if(right)RightHandSpell.Serialize(w);
  if(shout)Shout.Serialize(w);
 }
};
""" + stripped(encoding/"Structs/WireRead.h") + "\n" + inventory_code + "\n" + actor_code + r"""
struct ObjectData{
 uint32_t tag{};
 bool operator==(const ObjectData&)const=default;
 void Serialize(Buffer::Writer& w)const{Serialization::WriteVarInt(w,tag);}
 bool Deserialize(Buffer::Reader& r){return WireRead::UInt32(r,tag);}
};
struct ClientMessage{
 ClientOpcode opcode;
 bool valid=true;
 explicit ClientMessage(ClientOpcode op):opcode(op){}
 virtual ~ClientMessage()=default;
 ClientOpcode GetOpcode()const{return opcode;}
 void InvalidateDecode(){valid=false;}
 virtual void SerializeRaw(Buffer::Writer&)const noexcept{}
 virtual void DeserializeRaw(Buffer::Reader&)noexcept{}
};
""" + vendor_code + r"""
int main(){
 AssignObjectsRequest vendor;vendor.HasVendorView=true;vendor.VendorView={55,1};
 vendor.Objects.push_back({123});
 Buffer::Writer vw;vendor.SerializeRaw(vw);
 for(size_t n=0;n<vw.bits.size();++n){
  Buffer::Reader r{vw.bits,n};AssignObjectsRequest result;result.DeserializeRaw(r);assert(!result.valid);
 }
 Buffer::Reader vr{vw.bits,vw.bits.size()};AssignObjectsRequest result;result.DeserializeRaw(vr);
 assert(result.valid&&result==vendor);
 vendor.VendorView={};Buffer::Writer cw;vendor.SerializeRaw(cw);
 Buffer::Reader cr{cw.bits,cw.bits.size()};AssignObjectsRequest closed;closed.DeserializeRaw(cr);
 assert(closed.valid&&closed==vendor);
 ActorValues av;av.ActorValuesList[1]=25.f;av.ActorMaxValuesList[1]=100.f;av.ActorMaxValuesList[2]=50.f;
 ActorValues previous;previous.ActorValuesList[3]=40.f;previous.ActorMaxValuesList[3]=60.f;
 Buffer::Writer aw;av.Serialize(aw);
 for(size_t n=0;n<aw.bits.size();++n){
  Buffer::Reader r{aw.bits,n};auto copy=previous;
  assert(!copy.Deserialize(r)&&copy.ActorValuesList==previous.ActorValuesList&&copy.ActorMaxValuesList==previous.ActorMaxValuesList);
 }
 Buffer::Reader ar{aw.bits,aw.bits.size()};auto copy=previous;
 assert(copy.Deserialize(ar)&&copy.ActorValuesList==av.ActorValuesList&&copy.ActorMaxValuesList==av.ActorMaxValuesList);
 Buffer::Writer invalid;Serialization::WriteVarInt(invalid,0xffffffffu);
 Buffer::Reader ir{invalid.bits,invalid.bits.size()};copy=previous;
 assert(!copy.Deserialize(ir)&&copy.ActorValuesList==previous.ActorValuesList);
 Buffer::Writer duplicate;Serialization::WriteVarInt(duplicate,2);
 for(int i=0;i<2;++i){Serialization::WriteVarInt(duplicate,1);Serialization::WriteFloat(duplicate,25.f);}
 Serialization::WriteVarInt(duplicate,0);
 Buffer::Reader dr{duplicate.bits,duplicate.bits.size()};assert(!copy.Deserialize(dr));

 Inventory inv;
 Inventory::Entry e{};
 e.BaseId={123,1};e.Count=-8;e.ExtraName="named";e.ExtraChargePresent=true;
 e.ExtraHealth=1.5f;e.ExtraSoulLevel=2;e.ExtraEnchantCharge=5;
 Inventory::EffectItem effect{};effect.EffectId={345,2};effect.Area=-1;effect.Duration=10;effect.RawCost=2.f;effect.Magnitude=3.f;
 e.EnchantData.Effects.push_back(effect);e.ExtraEnchantId={77,0xffffffffu};
 inv.Entries.push_back(e);inv.CurrentMagicEquipment.LeftHandSpell={55,1};
 Buffer::Writer w;inv.Serialize(w);
 Inventory prior;Inventory::Entry old{};old.BaseId={44,1};old.Count=99;prior.Entries.push_back(old);
 for(size_t n=0;n<w.bits.size();++n){
  Buffer::Reader r{w.bits,n};auto decoded=prior;
  assert(!decoded.Deserialize(r));assert(decoded==prior);
 }
 Buffer::Reader r{w.bits,w.bits.size()};auto decoded=prior;
 assert(decoded.Deserialize(r)&&decoded==inv);
 assert(decoded.CurrentMagicEquipment.LeftHandSpell==inv.CurrentMagicEquipment.LeftHandSpell);
 Buffer::Writer empty;Inventory{}.Serialize(empty);
 Buffer::Reader er{empty.bits,empty.bits.size()};assert(decoded.Deserialize(er)&&decoded.Entries.empty());
 Buffer::Writer huge;Serialization::WriteVarInt(huge,0xffffffffu);
 Buffer::Reader hr{huge.bits,huge.bits.size()};decoded=prior;
 assert(!decoded.Deserialize(hr)&&decoded==prior);
 Buffer::Writer overlong;for(unsigned i=0;i<10;++i){overlong.WriteBits(127,7);overlong.WriteBits(1,1);}
 Buffer::Reader bad{overlong.bits,overlong.bits.size()};uint64_t number=99;
 assert(!WireRead::UInt64(bad,number)&&number==99);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"inventory_wire.cpp");src.write_text(inventory_fixture)
    exe=Path(tmp,"inventory_wire")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
for direction in ("Client","Server"):
    assert "if (!ptr->DecodeValid())" in (messages/f"{direction}MessageFactory.cpp").read_text()
print("PASS inventory checked decode: signed delta, every truncated prefix, true empty snapshot, oversized count and invalid varint")

print("PASS vendor request checked GameId and actor values current/max complete decoding")

# QA-01 G: production animation, action, replay and movement codecs.
# Only the quantized coordinate representation and cache/reader are modeled.
anim_fixture=inventory_fixture[:inventory_fixture.index("struct MagicEquipment{")]
anim_fixture=anim_fixture.replace("#include <cassert>","#include <cassert>\n#include <sstream>\n#include <iostream>\n#include <bit>")
anim_fixture+=r"""
using TiltedPhoques::String;
using TiltedPhoques::Vector;
struct StringCache{
 static StringCache& Get(){static StringCache cache;return cache;}
 std::optional<uint32_t> operator[](const String& s)const{
  if(s=="cached")return 0;
  return {};
 }
 std::optional<const String> operator[](uint32_t id)const{
  if(id==0)return String("cached");
  return {};
 }
 void AddWanted(const String&){}
};
namespace glm{struct vec3{};}
struct Vector3_NetQuantize{
 uint64_t value{};
 Vector3_NetQuantize& operator=(const glm::vec3&){value=0;return *this;}
 bool operator==(const Vector3_NetQuantize&)const=default;
 void Serialize(Buffer::Writer& w)const{w.WriteBits(value,64);}
 void Unpack(uint64_t v){value=v;}
};
struct Rotator2_NetQuantize{
 uint32_t value{};
 bool operator==(const Rotator2_NetQuantize&)const=default;
 void Serialize(Buffer::Writer& w)const{w.WriteBits(value,32);}
 void Unpack(uint32_t v){value=v;}
};
struct ClientMessage{
 ClientOpcode opcode;
 bool valid=true;
 explicit ClientMessage(ClientOpcode op):opcode(op){}
 virtual ~ClientMessage()=default;
 ClientOpcode GetOpcode()const{return opcode;}
 void InvalidateDecode(){valid=false;}
 virtual void SerializeRaw(Buffer::Writer&)const noexcept{}
 virtual void DeserializeRaw(Buffer::Reader&)noexcept{}
};
struct ServerMessage{
 ServerOpcode opcode;
 bool valid=true;
 explicit ServerMessage(ServerOpcode op):opcode(op){}
 virtual ~ServerMessage()=default;
 ServerOpcode GetOpcode()const{return opcode;}
 void InvalidateDecode(){valid=false;}
 virtual void SerializeRaw(Buffer::Writer&)const noexcept{}
 virtual void DeserializeRaw(Buffer::Reader&)noexcept{}
};
""" + stripped(encoding/"Structs/WireRead.h") + "\n"
for name in ("AnimationVariables","CachedString","ActionEvent","ActionReplayChain","Tints","Movement"):
    anim_fixture+=stripped(encoding/"Structs"/(name+".h"))+"\n"+stripped(encoding/"Structs"/(name+".cpp"))+"\n"
for name in ("RequestActionEvents","NotifyActionEvents","ClientReferencesMoveRequest","ServerReferencesMoveRequest","ScriptAnimationRequest","NotifyScriptAnimation"):
    anim_fixture+=stripped(messages/(name+".h"))+"\n"+stripped(messages/(name+".cpp"))+"\n"
anim_fixture+=r"""
template<class M>void packet(const M& m){
 Buffer::Writer w;m.SerializeRaw(w);
 for(size_t n=0;n<w.bits.size();++n){
  Buffer::Reader r{w.bits,n};M result{};result.DeserializeRaw(r);assert(!result.valid);
 }
 Buffer::Reader r{w.bits,w.bits.size()};M result{};result.DeserializeRaw(r);
 assert(result.valid&&result==m);
}
int main(){
 AnimationVariables prior;prior.Booleans={false,true};prior.Integers={7,8};prior.Floats={1.f,2.f};
 auto wanted=prior;wanted.Booleans[0]=true;wanted.Integers[1]=99;wanted.Floats[0]=3.5f;
 Buffer::Writer w;wanted.GenerateDiff(prior,w);
 for(size_t n=0;n<w.bits.size();++n){
  Buffer::Reader r{w.bits,n};auto copy=prior;assert(!copy.ApplyDiff(r)&&copy==prior);
 }
 Buffer::Reader r{w.bits,w.bits.size()};auto copy=prior;assert(copy.ApplyDiff(r)&&copy==wanted);
 // Huge count or a short change table must fail before vector allocation.
 for(uint32_t n:{9u,0xffffffffu}){
  Buffer::Writer bad;Serialization::WriteVarInt(bad,n);
  Serialization::WriteVarInt(bad,0);Serialization::WriteVarInt(bad,0);
  Serialization::WriteString(bad,String(1,'x'));
  Buffer::Reader br{bad.bits,bad.bits.size()};copy=prior;assert(!copy.ApplyDiff(br)&&copy==prior);
 }
 CachedString cached;cached=String("cached");Buffer::Writer cw;cached.Serialize(cw);
 Buffer::Reader cr{cw.bits,cw.bits.size()};CachedString c;assert(c.Deserialize(cr)&&c==cached);
 Buffer::Writer missing;missing.WriteBits(1,1);Serialization::WriteVarInt(missing,999);
 Buffer::Reader mr{missing.bits,missing.bits.size()};assert(!c.Deserialize(mr)&&c==cached);
 ActionEvent action;action.Tick=123;action.ActionId=5;action.TargetId=6;action.IdleId=7;
 action.State1=1;action.State2=2;action.Type=3;action.EventName=String("cached");
 action.TargetEventName=String("literal");action.Variables=wanted;
 RequestActionEvents req;req.Actions[42]={action};req.Epochs[42]=7;packet(req);
 NotifyActionEvents note;note.Actions=req.Actions;note.Epochs=req.Epochs;packet(note);
 Buffer::Writer big;Serialization::WriteVarInt(big,1);Serialization::WriteVarInt(big,42);
 Serialization::WriteVarInt(big,7);Serialization::WriteVarInt(big,0xffffffffu);
 Buffer::Reader bigr{big.bits,big.bits.size()};RequestActionEvents rejected;rejected.DeserializeRaw(bigr);assert(!rejected.valid);
 ActionReplayChain chain;chain.ResetAnimationGraph=true;chain.Actions={action};
 Buffer::Writer rw;chain.Serialize(rw);
 for(size_t n=0;n<rw.bits.size();++n){Buffer::Reader rr{rw.bits,n};ActionReplayChain result;assert(!result.Deserialize(rr));}
 Buffer::Reader rr{rw.bits,rw.bits.size()};ActionReplayChain replay;assert(replay.Deserialize(rr)&&replay==chain);
 Movement move;move.OwnershipEpoch=7;move.CellId={123,1};move.WorldSpaceId={55,0};
 move.Position.value=37;move.Rotation.value=11;move.Variables=wanted;move.Direction=2.5f;
 move.CombatMode=2;move.Drawn=true;move.ConfirmedDead=true;move.BleedingOut=true;move.NativeFollower=true;move.HasLookAt=true;move.LookOffset.value=99;
 ClientReferencesMoveRequest movement;movement.Tick=123;movement.Updates[42]=move;packet(movement);
 movement.Updates[42].Furniture={17,201};packet(movement);
 ServerReferencesMoveRequest movement2;movement2.Tick=movement.Tick;movement2.Updates=movement.Updates;packet(movement2);
 ScriptAnimationRequest script;script.FormID=42;script.Animation=String("cached");script.EventName=String("literal");packet(script);
 NotifyScriptAnimation script2;script2.FormID=script.FormID;script2.Animation=script.Animation;script2.EventName=script.EventName;packet(script2);
 Tints tint;Tints::Entry entry{};entry.Type=1;entry.Color=0x123456;entry.Alpha=.5f;entry.Name=String("cached");tint.Entries.push_back(entry);
 Buffer::Writer tw;tint.Serialize(tw);
 for(size_t n=0;n<tw.bits.size();++n){Buffer::Reader tr{tw.bits,n};Tints result;assert(!result.Deserialize(tr));}
 Buffer::Reader tr{tw.bits,tw.bits.size()};Tints decoded;assert(decoded.Deserialize(tr)&&decoded==tint);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"animation_wire.cpp");src.write_text(anim_fixture)
    exe=Path(tmp,"animation_wire")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS animation/action/replay/movement/script/tint checked decoding, exact differential and truncated/oversized payload")

# QA-01 G: actual connection dictionary update codec and cache append.
cache_fixture=inventory_fixture[:inventory_fixture.index("struct MagicEquipment{")]
cache_fixture=cache_fixture.replace("#include <cassert>","#include <cassert>\n#include <set>\n#include <iostream>")
cache_fixture+=r"""
using TiltedPhoques::String;
using TiltedPhoques::Vector;
namespace TiltedPhoques{
 template<class T>using Set=std::set<T>;
 struct Allocator{static int GetDefault(){return 0;}};
 struct ScopedAllocator{explicit ScopedAllocator(int){}};
}
#define TP_NOCOPYMOVE(T) T(const T&)=delete; T& operator=(const T&)=delete
struct ServerMessage{
 ServerOpcode opcode;
 bool valid=true;
 explicit ServerMessage(ServerOpcode op):opcode(op){}
 virtual ~ServerMessage()=default;
 ServerOpcode GetOpcode()const{return opcode;}
 void InvalidateDecode(){valid=false;}
 virtual void SerializeRaw(Buffer::Writer&)const noexcept{}
 virtual void DeserializeRaw(Buffer::Reader&)noexcept{}
};
""" + stripped(encoding/"Structs/WireRead.h") + "\n" + stripped(messages/"StringCacheUpdate.h")+"\n"+stripped(messages/"StringCacheUpdate.cpp")+"\n"+stripped(encoding/"StringCache.h")+"\n"+stripped(encoding/"StringCache.cpp")+r"""
int main(){
 auto& cache=StringCache::Get();cache.Clear();
 StringCacheUpdate update;update.StartId=0;update.Values={"first","second"};
 Buffer::Writer w;update.SerializeRaw(w);
 for(size_t n=0;n<w.bits.size();++n){
  Buffer::Reader r{w.bits,n};StringCacheUpdate got;got.DeserializeRaw(r);assert(!got.valid);
 }
 Buffer::Reader r{w.bits,w.bits.size()};StringCacheUpdate got;got.DeserializeRaw(r);
 assert(got.valid&&got==update&&cache.Deserialize(got));
 assert(cache.Size()==2&&cache[0u].value()=="first"&&cache[1u].value()=="second");
 assert(!cache.Deserialize(got)&&cache.Size()==2);
 StringCacheUpdate gap;gap.StartId=3;gap.Values={"later"};
 assert(!cache.Deserialize(gap)&&cache.Size()==2);
 StringCacheUpdate duplicate;duplicate.StartId=2;duplicate.Values={"third","third"};
 assert(!cache.Deserialize(duplicate)&&cache.Size()==2&&!cache.Contains("third"));
 duplicate.Values={"third","first"};
 assert(!cache.Deserialize(duplicate)&&cache.Size()==2&&!cache.Contains("third"));
 duplicate.Values={"third","fourth"};assert(cache.Deserialize(duplicate));
 assert(cache.Size()==4&&cache[2u].value()=="third"&&cache[3u].value()=="fourth");
 for(const auto start:{65535u,65536u}){
  Buffer::Writer bad;Serialization::WriteVarInt(bad,start);Serialization::WriteVarInt(bad,1);
  Serialization::WriteString(bad,"x");
  Buffer::Reader br{bad.bits,bad.bits.size()};StringCacheUpdate result;result.DeserializeRaw(br);assert(!result.valid);
 }
 cache.Clear();
 cache.AddWanted("new");assert(cache.ProcessDirty());cache.AddWanted("new");assert(!cache.ProcessDirty());
 cache.Clear();
 for(uint32_t i=0;i<StringCache::MaxEntries;++i)assert(cache.Add(std::to_string(i))==i);
 assert(cache.Add("literal-only")==StringCache::UncachedId&&!cache.Contains("literal-only"));
 cache.AddWanted("literal-only");assert(!cache.ProcessDirty());
 uint32_t cursor=StringCache::MaxEntries-1;
 auto tail=cache.Serialize(cursor);
 assert(tail.StartId==StringCache::MaxEntries-1&&tail.Values.size()==1&&cursor==StringCache::MaxEntries);
 auto empty=cache.Serialize(cursor);assert(empty.StartId==StringCache::MaxEntries&&empty.Values.empty());
 assert(cache.Deserialize(empty));
 cache.Clear();
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"string_cache_wire.cpp");src.write_text(cache_fixture)
    exe=Path(tmp,"string_cache_wire")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS string cache: complete codec, truncated updates, gap and duplicate rejection, atomic append, uint16 cursor boundary and literal fallback")

# QA-01 G: real group travel, follower, health and clock codecs.
group_fixture=anim_fixture[:anim_fixture.index("namespace WireRead")]
group_fixture=group_fixture.replace("#include <cassert>","#include <cassert>\n#include <cmath>")
group_fixture+=stripped(encoding/"Structs/WireRead.h")+"\n"+stripped(encoding/"Structs/TimeModel.h")+"\n"+stripped(encoding/"Structs/TimeModel.cpp")+"\n"
for name in ("PartyTravelRequest","NotifyPartyTravel","RequestHealthChangeBroadcast","NotifyHealthChangeBroadcast","ServerTimeSettings"):
    group_fixture+=stripped(messages/(name+".h"))+"\n"+stripped(messages/(name+".cpp"))+"\n"
for name in ("RequestRestTime","RequestFollowerState","NotifyFollowerState"):
    group_fixture+=stripped(messages/(name+".h"))+"\n"
group_fixture+=r"""
template<class M,class Check>void complete(const M& m,Check check){
 Buffer::Writer w;m.SerializeRaw(w);
 for(size_t n=0;n<w.bits.size();++n){
  Buffer::Reader r{w.bits,n};M result{};result.DeserializeRaw(r);assert(!result.valid);
 }
 Buffer::Reader r{w.bits,w.bits.size()};M result{};result.DeserializeRaw(r);
 assert(result.valid&&check(result));
}
template<class M>void packet(const M& m){complete(m,[&](const M& got){return got==m;});}
template<class M>void invalid(const M& m){
 Buffer::Writer w;m.SerializeRaw(w);Buffer::Reader r{w.bits,w.bits.size()};M got{};got.DeserializeRaw(r);assert(!got.valid);
}
int main(){
 for(uint32_t action=0;action<=ArriveByMarker;++action){
  PartyTravelRequest m;m.Action=action;m.Rider=7;m.Trip=19;m.Cell={55,1};m.Position.value=37;packet(m);
 }
 PartyTravelRequest unknown;unknown.Action=255;invalid(unknown);
 for(uint32_t kind=0;kind<=InviteMarkerPassenger;++kind){
  NotifyPartyTravel m;m.Kind=kind;m.Rider=7;m.Trip=19;m.Name="player";
  if(kind==TransportPassenger){m.Cell={55,1};m.Position.value=37;}
  packet(m);
 }
 NotifyPartyTravel unknownNotice;unknownNotice.Kind=255;invalid(unknownNotice);
 RequestFollowerState report;complete(report,[&](const auto& m){return !m.Npc&&!m.Token&&m.Kind==report.Report;});
 report.Kind=report.Reserve;report.Npc={55,1};report.Token=7;
 complete(report,[&](const auto& m){return m.Kind==report.Kind&&m.Npc==report.Npc&&m.Token==report.Token;});
 report.Kind=report.Teammate;invalid(report);report.Token=1;complete(report,[&](const auto& m){return m.Kind==report.Teammate&&m.Token==1;});
 for(uint8_t kind=0;kind<=NotifyFollowerState::Denied;++kind){
  NotifyFollowerState m;m.Kind=kind;m.Npc={55,1};m.Token=7;
  complete(m,[&](const auto& got){return got.Kind==m.Kind&&got.Npc==m.Npc&&got.Token==m.Token;});
 }
 RequestHealthChangeBroadcast health;health.Id=9;health.OwnershipEpoch=3;health.DeltaHealth=-7.5f;health.KeepAlive=true;packet(health);
 health.DeltaHealth=std::numeric_limits<float>::quiet_NaN();invalid(health);
 NotifyHealthChangeBroadcast notice;notice.Id=9;notice.OwnershipEpoch=3;notice.DeltaHealth=7.5f;packet(notice);
 notice.DeltaHealth=std::numeric_limits<float>::infinity();invalid(notice);
 RequestRestTime rest;rest.Start.Day=7;rest.Arrival=rest.Start;rest.Arrival.Time=17;rest.Revision=0;packet(rest);
 rest.Arrival.Time=std::numeric_limits<float>::quiet_NaN();invalid(rest);
 ServerTimeSettings clock;clock.timeModel.Time=23;clock.Revision=5;clock.RestAdvance=true;packet(clock);
 clock.timeModel.TimeScale=0;clock.Revision=0;clock.RestAdvance=false;packet(clock);
 clock.timeModel.Time=std::numeric_limits<float>::infinity();invalid(clock);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"group_wire.cpp");src.write_text(group_fixture)
    exe=Path(tmp,"group_wire")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS travel/follower/health/rest/time codecs: complete, every truncated prefix, explicit empty follower report, zero revision and nonfinite fields")

# QA-01 G: actual faction and quest-log payloads, and full NPC assignment.
assignment_fixture=anim_fixture[:anim_fixture.index("template<class M>void packet(")]
# Only the unused legacy individual decoder needs that interface; compile
# the production Faction writer/equality, not its unchecked legacy reader.
faction_src=stripped(encoding/"Structs/Faction.cpp")
faction_src=faction_src[:faction_src.index("void Faction::Deserialize(")]
assignment_fixture+=stripped(encoding/"Structs/Faction.h")+"\n"+faction_src+"\n"
assignment_fixture+=inventory_fixture[inventory_fixture.index("struct MagicEquipment{"):inventory_fixture.index("namespace WireRead",inventory_fixture.index("struct MagicEquipment{"))]
assignment_fixture+=inventory_code+"\n"+actor_code+"\n"
for name in ("Factions","QuestLog","ActorData","CharacterData"):
    assignment_fixture+=stripped(encoding/"Structs"/(name+".h"))+"\n"+stripped(encoding/"Structs"/(name+".cpp"))+"\n"
for name in ("AssignCharacterRequest","AssignCharacterResponse","CharacterSpawnRequest","NotifyOwnershipTransfer","RequestFactionsChanges","NotifyFactionsChanges"):
    assignment_fixture+=stripped(messages/(name+".h"))+"\n"+stripped(messages/(name+".cpp"))+"\n"
assignment_fixture+=r"""
template<class M,class Check>void assignmentPacket(const M& m,Check check){
 Buffer::Writer w;m.SerializeRaw(w);
 for(size_t n=0;n<w.bits.size();++n){
  Buffer::Reader r{w.bits,n};M result{};result.DeserializeRaw(r);assert(!result.valid);
 }
 Buffer::Reader r{w.bits,w.bits.size()};M result{};result.DeserializeRaw(r);
 assert(result.valid&&result==m&&check(result));
}
template<class M>void assignmentPacket(const M& m){assignmentPacket(m,[](const M&){return true;});}
int main(){
 Factions factions;Faction f{};f.Id={123,1};f.Rank=-1;
 factions.NpcFactions.push_back(f);f.Rank=5;f.Id={456,2};factions.ExtraFactions.push_back(f);
 Buffer::Writer fw;factions.Serialize(fw);
 Factions original;original.NpcFactions.push_back(f);
 for(size_t n=0;n<fw.bits.size();++n){Buffer::Reader r{fw.bits,n};auto copy=original;assert(!copy.Deserialize(r)&&copy==original);}
 Buffer::Reader fr{fw.bits,fw.bits.size()};auto copy=original;assert(copy.Deserialize(fr)&&copy==factions);
 for(bool extra:{false,true}){
  Buffer::Writer bad;if(extra)Serialization::WriteVarInt(bad,0);
  Serialization::WriteVarInt(bad,512);
  Buffer::Reader r{bad.bits,bad.bits.size()};copy=original;assert(!copy.Deserialize(r)&&copy==original);
 }
 QuestLog quests;quests.Entries.push_back({{99,1},65535});
 Buffer::Writer qw;quests.Serialize(qw);
 QuestLog prior;prior.Entries.push_back({{88,2},10});
 for(size_t n=0;n<qw.bits.size();++n){Buffer::Reader r{qw.bits,n};auto q=prior;assert(!q.Deserialize(r)&&q==prior);}
 Buffer::Reader qr{qw.bits,qw.bits.size()};auto q=prior;assert(q.Deserialize(qr)&&q==quests);
 RequestFactionsChanges fc;fc.Changes[9]=factions;assignmentPacket(fc);
 NotifyFactionsChanges fn;fn.Changes=fc.Changes;assignmentPacket(fn);
 AssignCharacterRequest req;req.Cookie=1;req.ReferenceId={77,1};req.FormId={66,1};
 req.CellId={55,1};req.Position.value=31;req.Rotation.value=11;
 req.AppearanceBuffer="appearance";req.FactionsContent=factions;req.QuestContent=quests;
 req.LatestAction.EventName=String("cached");req.HasNativeInventory=true;
 req.HasSavedCorpseInventory=true;req.LeveledNpcPickId={44,1};req.ResetLeveledGeneration=7;
 req.CurrentActorData.InitialActorValues.ActorValuesList[1]=100;
 req.CurrentActorData.InitialActorValues.ActorMaxValuesList[1]=200;
 Inventory::Entry item{};item.BaseId={333,1};item.Count=9;req.CurrentActorData.InitialInventory.Entries.push_back(item);
 assignmentPacket(req,[&](const auto& m){return m.CurrentActorData==req.CurrentActorData&&m.CurrentActorData.InitialActorValues.ActorMaxValuesList==req.CurrentActorData.InitialActorValues.ActorMaxValuesList;});
 req.HasNativeInventory=false;req.HasSavedCorpseInventory=false;req.ResetLeveledGeneration=0;assignmentPacket(req);
 AssignCharacterResponse resp;resp.Cookie=1;resp.ServerId=17;resp.PlayerId=2;resp.Owner=true;resp.OwnershipEpoch=3;
 resp.Position.value=31;resp.CellId=req.CellId;resp.LeveledNpcPickId=req.LeveledNpcPickId;resp.LeveledGeneration=7;
 resp.RestoredCorpseInventory=true;resp.CurrentInventory=req.CurrentActorData.InitialInventory;
 assignmentPacket(resp);
 CharacterSpawnRequest spawn;spawn.ServerId=17;spawn.FormId=req.ReferenceId;spawn.BaseId=req.FormId;
 spawn.CellId=req.CellId;spawn.Position.value=31;spawn.Rotation.value=11;spawn.AppearanceBuffer=req.AppearanceBuffer;
 spawn.FactionsContent=factions;spawn.InventoryContent=resp.CurrentInventory;spawn.LeveledNpcPickId=resp.LeveledNpcPickId;
 spawn.LeveledGeneration=7;spawn.OwnershipEpoch=3;spawn.IsPlayerSummon=true;
 spawn.InitialActorValues=req.CurrentActorData.InitialActorValues;
 assignmentPacket(spawn,[&](const auto& m){return m.InitialActorValues.ActorMaxValuesList==spawn.InitialActorValues.ActorMaxValuesList;});
 NotifyOwnershipTransfer transfer;transfer.ServerId=17;transfer.OwnerPlayerId=2;transfer.OwnershipEpoch=4;
 transfer.CurrentActorData=req.CurrentActorData;transfer.LeveledNpcPickId=resp.LeveledNpcPickId;
 transfer.LeveledGeneration=7;transfer.FactionsContent=factions;
 assignmentPacket(transfer);
 auto& location=transfer.FinalPosition.emplace();location.CellId=req.CellId;location.Position.value=42;
 assignmentPacket(transfer);
 CharacterData data;data.ReferenceId=req.ReferenceId;data.FormId=req.FormId;data.CellId=req.CellId;
 data.FactionsContent=factions;data.QuestContent=quests;data.IsDead=true;data.IsWeaponDrawn=true;
 Buffer::Writer dw;data.Serialize(dw);
 for(size_t n=0;n<dw.bits.size();++n){Buffer::Reader r{dw.bits,n};CharacterData result;assert(!result.Deserialize(r));}
 Buffer::Reader dr{dw.bits,dw.bits.size()};CharacterData result;assert(result.Deserialize(dr)&&result==data);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"assignment_wire.cpp");src.write_text(assignment_fixture)
    exe=Path(tmp,"assignment_wire")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS faction/quest and complete character assignment/spawn/handoff payloads, signed rank, oversized counts and every truncated prefix")

# QA-01 G: actual authentication, settings and remaining STM actor metadata codecs.
auth_fixture=assignment_fixture[:assignment_fixture.index("template<class M,class Check>void assignmentPacket(")]
auth_fixture=auth_fixture.replace("#include <cassert>","#include <cassert>\n#include <cmath>")
for name in ("Mods","ServerSettings","TimeModel"):
    auth_fixture+=stripped(encoding/"Structs"/(name+".h"))+"\n"+stripped(encoding/"Structs"/(name+".cpp"))+"\n"
for name in ("AuthenticationRequest","AuthenticationResponse","NotifySettingsChange","RequestOwnershipClaim","RequestEquipmentChanges","NotifyEquipmentChanges","NotifyActorTeleport","NotifyRemoveCharacter","NotifyPlayerCellChanged","PlayerRespawnRequest"):
    auth_fixture+=stripped(messages/(name+".h"))+"\n"+stripped(messages/(name+".cpp"))+"\n"
auth_fixture+=r"""
template<class M,class Check>void authPacket(const M& m,Check check){
 Buffer::Writer w;m.SerializeRaw(w);
 for(size_t n=0;n<w.bits.size();++n){
  Buffer::Reader r{w.bits,n};M result{};result.DeserializeRaw(r);assert(!result.valid);
 }
 Buffer::Reader r{w.bits,w.bits.size()};M result{};result.DeserializeRaw(r);
 assert(result.valid&&result==m&&check(result));
}
template<class M>void authPacket(const M& m){authPacket(m,[](const M&){return true;});}
int main(){
 Mods mods;mods.ModList.push_back({"Skyrim.esm",0,false});mods.ModList.push_back({"Patch.esl",0,true});
 Mods previous;previous.ModList.push_back({"Old.esp",7,false});
 Buffer::Writer mw;mods.Serialize(mw);
 for(size_t n=0;n<mw.bits.size();++n){Buffer::Reader r{mw.bits,n};auto copy=previous;assert(!copy.Deserialize(r)&&copy==previous);}
 Buffer::Reader mr{mw.bits,mw.bits.size()};auto mcopy=previous;assert(mcopy.Deserialize(mr)&&mcopy==mods);
 ServerSettings settings;settings.Difficulty=4;settings.PvpEnabled=true;settings.ConsoleCommandsAllowed=false;
 settings.TimeScale=0;settings.PeriodicSaveMinutes=10;settings.CanEditGameplay=true;settings.PairQuickSaves=true;
 settings.CanStartPairedQuick=true;settings.QuickSavePeer=17;settings.QuickSaveChoice=2;
 ServerSettings oldSettings;oldSettings.Difficulty=1;
 Buffer::Writer sw;settings.Serialize(sw);
 for(size_t n=0;n<sw.bits.size();++n){Buffer::Reader r{sw.bits,n};auto copy=oldSettings;assert(!copy.Deserialize(r)&&copy==oldSettings);}
 Buffer::Reader sr{sw.bits,sw.bits.size()};auto copy=oldSettings;assert(copy.Deserialize(sr)&&copy==settings);
 AuthenticationRequest req;req.DiscordId=0xfedcba9876543210ull;req.SKSEActive=true;req.MO2Active=true;
 req.Version="build";req.Username="player";req.UserMods=mods;req.Token="example";req.CellId={55,1};req.Level=42;
 authPacket(req);req.Token.clear();authPacket(req);
 AuthenticationResponse response;response.Type=AuthenticationResponse::ResponseType::kAccepted;
 response.PlayerId=2;response.UserMods=mods;response.Settings=settings;response.Version="build";response.SKSEActive=true;response.MO2Active=true;
 authPacket(response,[&](const auto& got){return got.Version==response.Version&&got.SKSEActive&&got.MO2Active;});
 for(uint32_t type=1;type<=static_cast<uint32_t>(AuthenticationResponse::ResponseType::kServerFull);++type){
  response.Type=static_cast<AuthenticationResponse::ResponseType>(type);response.PlayerId=0;authPacket(response);
 }
 response.Type=static_cast<AuthenticationResponse::ResponseType>(255);
 Buffer::Writer bad;response.SerializeRaw(bad);Buffer::Reader br{bad.bits,bad.bits.size()};AuthenticationResponse rejected;rejected.DeserializeRaw(br);assert(!rejected.valid);
 NotifySettingsChange changed;changed.Settings=settings;authPacket(changed);
 RequestOwnershipClaim claim;claim.ServerId=17;claim.ExpectedOwnershipEpoch=4;claim.NativeFollower=true;authPacket(claim);
 claim.ExpectedOwnershipEpoch=0;authPacket(claim);
 RequestEquipmentChanges equip;equip.ServerId=17;equip.OwnershipEpoch=4;equip.ItemId={333,1};equip.Count=2;equip.IsAmmo=true;
 Inventory::Entry item{};item.BaseId=equip.ItemId;item.Count=9;equip.CurrentInventory.Entries.push_back(item);authPacket(equip);
 NotifyEquipmentChanges eq;eq.ServerId=17;eq.OwnershipEpoch=4;eq.ItemId=equip.ItemId;eq.Count=2;eq.Unequip=true;authPacket(eq);
 NotifyActorTeleport tele;tele.ServerId=17;tele.OwnershipEpoch=4;tele.FormId={66,1};tele.CellId={55,1};tele.Position.value=31;authPacket(tele);
 NotifyRemoveCharacter remove;remove.ServerId=17;remove.OutOfRange=true;authPacket(remove);remove.OutOfRange=false;authPacket(remove);
 NotifyPlayerCellChanged cell;cell.PlayerId=2;cell.CellId=tele.CellId;authPacket(cell);
 cell.HasPosition=true;cell.Position.value=42;authPacket(cell);
 PlayerRespawnRequest respawn;authPacket(respawn);respawn.InPlace=true;authPacket(respawn);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"auth_actor_wire.cpp");src.write_text(auth_fixture)
    exe=Path(tmp,"auth_actor_wire")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS authentication/settings/mod lists/ownership/equipment/teleport/remove/cell/respawn, valid zero/false fields and all truncated prefixes")

# Kick synchronously calls GameServer::OnDisconnection, which owns removal.
srv=Path(sys.argv[2],"Code/server")
game=(srv/"GameServer.cpp").read_text()
steam=Path(sys.argv[1],"Code/connect/src/Server.cpp").read_text()
assert "OnDisconnection(aConnectionId," in section(steam,"void Server::Kick(","uint16_t Server::GetPort(")
assert "GetPlayerManager().Remove(pPlayer)" in section(game,"void GameServer::OnDisconnection(","void GameServer::ReleasePlayerActors(")
duplicate=section(game,"    if (m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId)) return;","    const auto info = GetConnectionInfo")
admit=section(game,"        if (m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId)!=pPlayer)", "        serverResponse.PlayerId = pPlayer")
send=section(game,"        if (!Send(aConnectionId, serverResponse))","        m_pWorld->GetDispatcher().trigger(PlayerJoinEvent")
retry=(srv/"Services/StringCacheService.cpp").read_text()
retry=retry[retry.index("    auto& stringCache = StringCache::Get();"):]
fixture=r"""
#include <cassert>
#include <cstdint>
#include <vector>
#include <string>
namespace spdlog {template<class...T> void info(T...){ } template<class...T> void debug(T...){}}
struct Cell {int WorldSpaceId=0,Cell=0;};
struct Player {
 unsigned cursor=0,calls=0;bool ok=true;
 int GetId(){return 1;} std::string GetUsername(){return "player";} int GetLevel(){return 3;}
 Cell cell;Cell& GetCellComponent(){return cell;}
 unsigned GetStringCacheId(){return cursor;}void SetStringCacheId(unsigned i){cursor=i;}
 bool Send(unsigned i){assert(i==cursor);++calls;return ok;}
};
struct NotifyPlayerJoined{int PlayerId,WorldSpaceId,CellId,Level;std::string Username;};
struct StringCache {
 static StringCache& Get(){static StringCache cache;return cache;}
 bool ProcessDirty(){return false;}
 unsigned Size(){return 3;}
 unsigned Serialize(unsigned& start){auto previous=start;start=Size();return previous;}
};
struct World:std::vector<Player*>{
 World& GetPlayerManager(){return *this;}
 Player* GetByConnectionId(int){return at(0);}
} m_world;
auto* m_pWorld=&m_world;
void update(){
""" + retry + r"""
int kicks=0,queued=0,failAt=0,joins=0;
void Kick(int){assert(m_world[0]);m_world[0]=nullptr;++kicks;}
template<class T>bool Send(int,T){return ++queued!=failAt;}
bool admitted=false;
void beginLogin(int aConnectionId){
""" + duplicate + r"""
 admitted=true;
}
void login(Player* pPlayer,bool canceled){
 int aConnectionId=1,serverResponse=0;std::string reason;
""" + admit + send + r"""
 ++joins;
}
int main(){
 Player a,b;m_world={};m_world.push_back(&a);m_world.push_back(&b);
 beginLogin(1);assert(!admitted);
 login(&a,true);assert(kicks==1&&!joins&&!queued);
 beginLogin(1);assert(admitted);
 login(&a,false);assert(kicks==1&&!joins&&!queued);
 for(failAt=1;failAt<=3;++failAt){
    m_world[0]=&a;queued=0;login(&a,false);
    assert(kicks==failAt+1&&!joins&&queued==failAt);
    assert(a.cursor==(failAt==3?3u:0u));
 }
 m_world[0]=&a;queued=failAt=0;login(&a,false);
 assert(joins==1&&queued==3&&a.cursor==3);
 a.cursor=0;a.ok=false;update();
 assert(!a.cursor&&a.calls==1&&b.cursor==3&&b.calls==1);
 a.ok=true;update();update();
 assert(a.cursor==3&&a.calls==2&&b.calls==1);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp,"join.cpp");src.write_text(fixture)
    exe=Path(tmp,"join")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS server join veto, script disconnect, refused authentication/cache/roster and per-peer dictionary retry")
