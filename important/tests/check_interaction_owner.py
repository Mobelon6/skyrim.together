"""Exercise the production character owner policy for leader, challenger and follower-owner roles."""
from pathlib import Path
import subprocess, sys, tempfile
root=Path(sys.argv[1],"Code/server")
source=(root/"Services/CharacterService.cpp").read_text()
start=source.index("static bool MatchesDialogueTarget")
end=source.index("void CharacterService::AssignInteractionOwner",start)
rule=source[start:end]
handoff=source[source.index("void CharacterService::RememberLeveledSimulator("):source.index("ActorData CharacterService::BuildActorData(")]
mocks=r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>
#include <type_traits>
#include <utility>
namespace entt{using entity=unsigned;}
namespace spdlog {template<class...T>void debug(T&&...){}template<class...T>void warn(T&&...){}template<class...T>void info(T&&...){}}
namespace glm {struct vec3 {float X{};};float distance(vec3 a,vec3 b){return std::abs(a.X-b.X);}}
struct GameId{unsigned n{},ModId{};auto LogFormat()const{return uint64_t(n);}bool operator==(const GameId&)const=default;explicit operator bool() const{return n!=0;}};
namespace HomeScope {bool Private(unsigned id){return id!=0;}}
struct DialogueAnchor{GameId TargetForm{81};unsigned TargetEntity{42};GameId Cell{3},WorldSpace{};glm::vec3 Position;};
struct MovementComponent {glm::vec3 Position;};
struct FormIdComponent{GameId Id{81};};
struct CellIdComponent{bool near=true;GameId Cell{3},WorldSpaceId{};
 bool HasExteriorEstate()const{return false;}
 bool IsInRange(const CellIdComponent&,bool)const{return near;}
 bool SamePresence(const CellIdComponent& c)const{return near&&c.near;}};
struct AssignCharacterRequest{unsigned Cookie{},ResetServerId{},ResetOwnershipEpoch{};GameId LeveledNpcPickId;
 struct {bool IsDead{};} CurrentActorData;};
struct AssignCharacterResponse{unsigned Cookie{},ServerId{},Epoch{};bool Dead{};GameId Pick;};
struct CharacterSpawnRequest{unsigned ServerId{};};
struct NotifyRemoveCharacter{unsigned ServerId{};};
struct Player{unsigned id{};CellIdComponent cell;AssignCharacterResponse response;
 auto& GetCellComponent(){return cell;}auto GetId(){return id;}auto GetCharacter(){return std::optional<unsigned>{id};}
 void Send(const AssignCharacterResponse& r){response=r;}};
struct OwnerComponent{Player* old{};unsigned OwnershipEpoch{6};std::vector<Player*>InvalidOwners;bool RetainAfterDialogue{};
 uint64_t SimulationCampaign{},LastSimulator{};uint32_t LastSimulationEpoch{};
 auto* GetOwner()const{return old;}
 void SetOwner(Player* p){old=p;RetainAfterDialogue=false;}};
struct CharacterComponent{bool mount{},player{},dead{};GameId LeveledNpcPickId;
 bool IsDead()const{return dead;}bool IsMount()const{return mount;}bool IsPlayer()const{return player;}
 bool IsDragon()const{return false;}bool IsPlayerSummon()const{return false;}};
struct PartyService{struct Party {struct Lease{unsigned Owner;bool Confirmed;std::chrono::steady_clock::time_point Expires;bool Detached{};};
 struct Fight{struct {GameId TargetForm;}Anchor;std::chrono::steady_clock::time_point Expires;};
 struct Talk{DialogueAnchor Anchor;
 std::chrono::steady_clock::time_point Expires;bool Closed{};};
 std::map<unsigned,Talk> Talks;
 std::map<uint64_t,Lease> Followers;std::map<unsigned,Fight>Brawls;std::vector<Player*>Members;};
 Party party;auto& Followers(){return party.Followers;}bool IsPlayerInParty(Player*p){return std::find(party.Members.begin(),party.Members.end(),p)!=party.Members.end();}
 bool IsPlayerLeader(Player*p){return p->id==0;}Party* GetPlayerParty(Player*){return &party;}};
struct CharacterRemoveEvent{unsigned id;};
struct World{bool hasForm=true;OwnerComponent o;CharacterComponent c;CellIdComponent loc;FormIdComponent f;PartyService ps;std::map<unsigned,MovementComponent> moves{{0,{}},{2,{}},{42,{}}};
 struct Manager{std::vector<Player*> players;auto begin(){return players.begin();}auto end(){return players.end();}Player* GetById(unsigned id){for(auto* p:players)if(p->id==id)return p;return nullptr;}} manager;
 struct Dispatcher{bool removed{};void trigger(CharacterRemoveEvent){removed=true;}} dispatcher;
 auto& GetPlayerManager(){return manager;}auto& GetDispatcher(){return dispatcher;}
 template<class T>const T* try_get(unsigned n)const{
 if constexpr(std::is_same_v<T,MovementComponent>)return moves.contains(n)?&moves.at(n):nullptr;
 else if constexpr(std::is_same_v<T,FormIdComponent>)return hasForm?&f:nullptr;
 else return &get<T>(n);}
 struct View{World* world;unsigned token{};
  const unsigned* find(unsigned)const{return &token;}const unsigned* end()const{return nullptr;}
  template<class T>T& get(unsigned n)const{return world->get<T>(n);}};
 template<class...Ts> View view(){return {this};}
 template<class T>const T& get(unsigned)const{if constexpr(std::is_same_v<T,OwnerComponent>)return o;else if constexpr(std::is_same_v<T,CellIdComponent>)return loc;else if constexpr(std::is_same_v<T,FormIdComponent>)return f;else return c;}
 template<class T>T& get(unsigned n){return const_cast<T&>(std::as_const(*this).get<T>(n));}
 PartyService& GetPartyService(){return ps;}static unsigned ToInteger(unsigned n){return n;}};
namespace CampaignReplication{struct Link{enum class Mode{Ready,Disabled};uint64_t Campaign{8};Mode mode{Mode::Ready};Mode State()const{return mode;}};}
namespace CampaignAccess{bool RestoreFollowers(World&){return true;}
 CampaignReplication::Link& Authority(){static CampaignReplication::Link link;return link;}
 uint64_t Character(const Player& p){return p.id+1;}}
struct GameServer{unsigned retired{},published{};static GameServer* Get(){static GameServer server;return &server;}
 void SendToPlayers(const NotifyRemoveCharacter& msg){retired=msg.ServerId;}
 void SendToPlayersInRange(const CharacterSpawnRequest& msg,entt::entity e,Player*){assert(msg.ServerId==e);published=e;}};
struct CharacterService{World&m_world;enum class OwnershipTransferReason{LeaderAssignment,LeaderClaim,PartyInteraction,ResumeSimulation};
 static const char*GetOwnershipTransferReasonName(OwnershipTransferReason){return "";}
 bool CanClaimOwnership(Player*,entt::entity,uint32_t,OwnershipTransferReason)const noexcept;
 void TransferToNextOwner(entt::entity,OwnershipTransferReason)const noexcept;
 void RememberLeveledSimulator(OwnerComponent&,const CharacterComponent&)const noexcept;
 bool SuspendLeveledActor(entt::entity,OwnerComponent&,const CharacterComponent&,const CellIdComponent&)const noexcept;
 bool ResumeLeveledActor(entt::entity,Player&,const AssignCharacterRequest&)const noexcept;
 void PopulateAssignmentResponse(entt::entity id, AssignCharacterResponse& r) const {r.ServerId=id;r.Epoch=m_world.o.OwnershipEpoch;r.Dead=m_world.c.dead;r.Pick=m_world.c.LeveledNpcPickId;}
 static void Serialize(World&,entt::entity id,CharacterSpawnRequest* r){r->ServerId=id;}
 bool TransferOwnership(Player* p,entt::entity,OwnershipTransferReason reason,bool reset=true)const noexcept{
  assert(reset==(reason==OwnershipTransferReason::ResumeSimulation));m_world.o.old=p;
  if(reset) ++m_world.o.OwnershipEpoch;return true;}};
"""
checks=r"""
int main(){World registry;Player leader{0},guest{2},stranger{3};registry.ps.party.Members={&leader,&guest};
 auto& party=registry.ps.party;CharacterService s{registry};using Why=CharacterService::OwnershipTransferReason;
 auto can=[&](Player* p,Why why,unsigned epoch=6){return s.CanClaimOwnership(p,42,epoch,why);};
 registry.o.old=&guest;assert(can(&leader,Why::LeaderClaim));assert(!can(&leader,Why::PartyInteraction));
 registry.o.old=&leader;assert(!can(&guest,Why::LeaderClaim));
 party.Followers[81]={2,true,{}};assert(can(&guest,Why::PartyInteraction));assert(!can(&guest,Why::PartyInteraction,5));
 guest.cell.near=false;assert(!can(&guest,Why::PartyInteraction));guest.cell.near=true;
 registry.o.old=&guest;assert(!can(&leader,Why::LeaderClaim));
 party.Followers.clear();assert(can(&leader,Why::LeaderClaim));
 party.Brawls[2]={{GameId{81}},std::chrono::steady_clock::now()+std::chrono::minutes(1)};
 assert(!can(&leader,Why::LeaderClaim));registry.o.old=&leader;assert(can(&guest,Why::PartyInteraction));
 registry.c.player=true;assert(!can(&guest,Why::PartyInteraction));registry.c.player=false;
 registry.o.old=&stranger;assert(!can(&guest,Why::PartyInteraction));
 party.Followers[81]={2,true,{}};party.Members.clear();assert(can(&guest,Why::PartyInteraction));assert(!can(&leader,Why::LeaderClaim));
 party.Followers.clear();party.Members={&leader,&guest};
 registry.o.old=&leader;party.Brawls[2].Expires={};assert(!can(&guest,Why::PartyInteraction));
 auto& talk=party.Talks[2];
 talk.Expires=std::chrono::steady_clock::now()+std::chrono::seconds(10);
 assert(can(&guest,Why::PartyInteraction));
 talk.Anchor.TargetEntity=43;assert(!can(&guest,Why::PartyInteraction));talk.Anchor.TargetEntity=42;
 registry.moves[2].Position.X=500;assert(!can(&guest,Why::PartyInteraction));registry.moves[2].Position.X=0;
 registry.o.old=&guest;assert(!can(&leader,Why::LeaderClaim));
 talk.Closed=true;assert(can(&leader,Why::LeaderClaim));
 registry.o.RetainAfterDialogue=true;assert(!can(&leader,Why::LeaderClaim));
 guest.cell.near=false;assert(can(&leader,Why::LeaderClaim));guest.cell.near=true;
 registry.o.old=&leader;registry.o.RetainAfterDialogue=false;
 registry.hasForm=false;talk.Closed=false;talk.Anchor.TargetForm={};
 assert(can(&guest,Why::PartyInteraction));
 talk.Anchor.TargetEntity=UINT32_MAX;assert(!can(&guest,Why::PartyInteraction));
 talk.Anchor.TargetEntity=42;talk.Anchor.TargetForm={81};assert(!can(&guest,Why::PartyInteraction));
 talk.Anchor.TargetForm={};talk.Anchor.Cell={4};assert(!can(&guest,Why::PartyInteraction));
 talk.Anchor.Cell={3};assert(can(&guest,Why::PartyInteraction));
 registry.hasForm=true;
 party.Talks.clear();
 // A fallback handoff must try the real hirer before an arbitrary nearby peer.
 registry.manager.players={&leader,&stranger,&guest};
 party.Followers[81]={2,true,{}};
 registry.o.old=&leader;s.TransferToNextOwner(42,Why::PartyInteraction);assert(registry.o.old==&guest);
 registry.o.old=&leader;registry.o.InvalidOwners={&guest};
 s.TransferToNextOwner(42,Why::PartyInteraction);assert(registry.o.old==&stranger);
 registry.o.InvalidOwners.clear();registry.o.old=&leader;party.Followers[81].Detached=true;
 s.TransferToNextOwner(42,Why::PartyInteraction);assert(registry.o.old==&stranger);
 registry.o.old=&leader;party.Followers[81].Detached=false;guest.cell.near=false;
 s.TransferToNextOwner(42,Why::PartyInteraction);assert(registry.o.old==&stranger);

 // The last real simulator survives a rejected grant. Waking keeps the same actor, state and reference.
 registry.manager.players={&guest};guest.cell.near=true;
 party.Followers.clear();registry.c.LeveledNpcPickId={102};registry.c.dead=true;
 registry.o.old=&leader;s.RememberLeveledSimulator(registry.o,registry.c);
 const auto originalEpoch=registry.o.OwnershipEpoch;
 registry.o.old=&guest;++registry.o.OwnershipEpoch;
 s.TransferToNextOwner(42,Why::PartyInteraction);
 assert(!registry.o.old&&!registry.dispatcher.removed&&GameServer::Get()->retired==42);
 assert(registry.o.LastSimulator==1&&registry.o.LastSimulationEpoch==originalEpoch);
 registry.loc.near=false;
 assert(s.ResumeLeveledActor(42,guest,{7})&&!registry.o.old&&guest.response.Cookie==7&&!guest.response.Epoch);
 registry.loc.near=true;
 assert(s.ResumeLeveledActor(42,guest,{8,42,originalEpoch,{115}})); // wrong simulator cannot reset the saved life
 assert(!registry.dispatcher.removed&&registry.o.old==&guest&&guest.response.ServerId==42);
 assert(guest.response.Dead&&guest.response.Pick.n==102&&registry.o.OwnershipEpoch==originalEpoch+2);
 assert(GameServer::Get()->published==42);
 s.TransferToNextOwner(42,Why::PartyInteraction);
 assert(!registry.o.old);
 assert(s.ResumeLeveledActor(42,leader,{9,42,originalEpoch+1,{115}})&&!registry.dispatcher.removed);
 registry.manager.players.clear();
 s.TransferToNextOwner(42,Why::PartyInteraction);
 assert(s.ResumeLeveledActor(42,leader,{9,42,originalEpoch,{115},{true}})&&!registry.dispatcher.removed);
 s.TransferToNextOwner(42,Why::PartyInteraction);
 assert(!s.ResumeLeveledActor(42,leader,{9,42,originalEpoch,{115}})&&registry.dispatcher.removed);
}
"""
with tempfile.TemporaryDirectory() as temp:
    binary=Path(temp,"owner")
    subprocess.run(["g++","-std=c++20","-x","c++","-","-o",binary],input=mocks+rule+handoff+checks,text=True,check=True)
    subprocess.run([binary],check=True)
print("PASS production ownership: leader default, follower owner, challenger, expiry, scope, player exclusion and stale epochs")
print("PASS placed leveled actor keeps its server ID and corpse state while unowned; reset requires the last simulator and epoch")
client=(root.parent/"client/Services/Generic/CharacterService.cpp").read_text()
teleport=client[client.index("void CharacterService::OnNotifyActorTeleport("):client.index("void CharacterService::OnPartyJoinedEvent(")]
server_release=source[source.index("void CharacterService::OnOwnershipTransferRequest("):
                      source.index("void CharacterService::OnOwnershipTransferEvent(")]
start=server_release.index("NotifyActorTeleport notify{};")
send=server_release.index("SendToPlayersInRange(notify, cEntity, acMessage.pPlayer);",start)
assert "notify.ServerId = message.ServerId;" in server_release[start:send]
assert "notify.OwnershipEpoch = ownerComponent.OwnershipEpoch;" in server_release[start:send]
assert send<server_release.index("cellIdComponent.WorldSpaceId = message.WorldSpaceId;",send)

messages=root.parent/"encoding/Messages"
teleport_header="\n".join(line for line in (messages/"NotifyActorTeleport.h").read_text().splitlines()
                          if not line.startswith(("#include", "#pragma")))
teleport_codec=(messages/"NotifyActorTeleport.cpp").read_text().split("\n",1)[1]
grant_header="\n".join(line for line in (messages/"NotifyOwnershipTransfer.h").read_text().splitlines()
                        if not line.startswith(("#include", "#pragma")))
grant_codec=(messages/"NotifyOwnershipTransfer.cpp").read_text().split("\n",1)[1]
teleport_wire_fixture=r"""
#include <array>
#include <cassert>
#include <cstdint>
#include <optional>
#include <type_traits>
namespace TiltedPhoques {
struct Buffer {
    struct Writer { std::array<uint64_t,10> fields{}; unsigned count{}; };
    struct Reader { Writer output; unsigned index{}; };
};
}
namespace Serialization {
void WriteVarInt(TiltedPhoques::Buffer::Writer& w,uint64_t value){w.fields.at(w.count++)=value;}
uint64_t ReadVarInt(TiltedPhoques::Buffer::Reader& r){return r.output.fields.at(r.index++);}
void WriteBool(TiltedPhoques::Buffer::Writer& w,bool value){WriteVarInt(w,value);}
bool ReadBool(TiltedPhoques::Buffer::Reader& r){return ReadVarInt(r)!=0;}
}
enum ServerOpcode { kNotifyActorTeleport,kNotifyOwnershipTransfer };
struct ServerMessage {
    explicit ServerMessage(ServerOpcode id): opcode(id) {}
    ServerOpcode GetOpcode() const { return opcode; }
    ServerOpcode opcode;
    virtual void SerializeRaw(TiltedPhoques::Buffer::Writer&) const noexcept {}
    virtual void DeserializeRaw(TiltedPhoques::Buffer::Reader&) noexcept {}
};
struct Scalar {
    uint32_t Value{};
    void Serialize(TiltedPhoques::Buffer::Writer& w) const { Serialization::WriteVarInt(w,Value); }
    void Deserialize(TiltedPhoques::Buffer::Reader& r){ Value=Serialization::ReadVarInt(r); }
    bool operator==(const Scalar&)const=default;
};
struct GameId:Scalar {uint32_t ModId{};uint64_t LogFormat()const{return Value;}bool operator==(const GameId&)const=default;};
using Vector3_NetQuantize=Scalar;
using ActorData=Scalar;
using Factions=Scalar;
"""
teleport_runtime_fixture=r"""
namespace spdlog {template<class...T>void info(T...){}}
namespace HomeScope {bool Private(uint32_t mod){return mod!=0;}}
namespace HomeInstance {bool PrivateCell(uint32_t cell){return cell==6;}bool ProjectionForm(uint32_t cell){return cell==7;}}
struct TESObjectCELL {uint32_t formID{};};
struct TESForm {
    virtual ~TESForm()=default;
    static TESForm* GetById(uint32_t id);
    uint32_t formID=17;
};
struct Actor:TESForm { TESObjectCELL* GetParentCellEx(){return &cell;} TESObjectCELL cell; } npc;
struct TESQuest:TESForm { Actor* follower{}; Actor* GetAliasedRef(unsigned){return follower;} } quest;
TESForm* TESForm::GetById(uint32_t id){return id==17?static_cast<TESForm*>(&npc):id==0x750BA?&quest:nullptr;}
template<class T>T* Cast(TESForm* p){return dynamic_cast<T*>(p);}
struct LocalComponent {};
struct RemoteComponent {uint32_t OwnershipEpoch{4},CachedRefId{17};};
struct FormIdComponent {uint32_t Id{17};};
struct World {
    bool local{},compatible{true};
    RemoteComponent remote;
    FormIdComponent form;
    template<class T>bool any_of(unsigned){return local;}
    template<class T>const T* try_get(unsigned){
        if constexpr(std::is_same_v<T,RemoteComponent>)return &remote;
        else return &form;
    }
    World& GetModSystem(){return *this;}
    uint32_t GetGameId(const GameId& id){return id.Value;}
};
namespace Utils {std::optional<unsigned> FindEntityByServerId(uint32_t id){return id==42?std::optional<unsigned>(1):std::nullopt;}}
bool AcceptHomeSpawn(World& world,const GameId&,const GameId&){return world.compatible;}
struct CharacterService {
    World m_world;
    unsigned moves{};
    void MoveActor(Actor* actor,const GameId&,const GameId&,const Vector3_NetQuantize&){assert(actor==&npc);++moves;}
    void OnNotifyActorTeleport(const NotifyActorTeleport&) noexcept;
};
"""
teleport_cases=r"""
int main(){
    NotifyActorTeleport message;
    message.ServerId=42;message.OwnershipEpoch=4;message.FormId.Value=17;
    message.CellId.Value=6;message.WorldSpaceId.Value=9;message.Position.Value=18;
    TiltedPhoques::Buffer::Writer writer;
    message.SerializeRaw(writer);
    TiltedPhoques::Buffer::Reader reader{writer};
    NotifyActorTeleport decoded;decoded.DeserializeRaw(reader);
    assert(decoded==message && reader.index==6);

    NotifyOwnershipTransfer grant;
    grant.ServerId=42;grant.OwnershipEpoch=5;grant.OwnerPlayerId=2;
    grant.FinalPosition.emplace();
    grant.FinalPosition->CellId.Value=6;
    grant.FinalPosition->WorldSpaceId.Value=9;
    grant.FinalPosition->Position.Value=18;
    writer={};grant.SerializeRaw(writer);reader={writer};
    NotifyOwnershipTransfer decodedGrant;decodedGrant.DeserializeRaw(reader);
    assert(decodedGrant==grant && reader.index==10);
    grant.FinalPosition.reset();
    writer={};grant.SerializeRaw(writer);reader={writer};
    decodedGrant.DeserializeRaw(reader);
    assert(decodedGrant==grant && reader.index==7);

    CharacterService service;
    service.OnNotifyActorTeleport(decoded);assert(service.moves==1);
    decoded.ServerId=41;service.OnNotifyActorTeleport(decoded);decoded.ServerId=42;
    decoded.OwnershipEpoch=3;service.OnNotifyActorTeleport(decoded);
    decoded.OwnershipEpoch=0;service.OnNotifyActorTeleport(decoded);decoded.OwnershipEpoch=4;
    service.m_world.local=true;service.OnNotifyActorTeleport(decoded);service.m_world.local=false;
    decoded.FormId.Value=18;service.OnNotifyActorTeleport(decoded);decoded.FormId.Value=17;
    service.m_world.remote.CachedRefId=16;service.OnNotifyActorTeleport(decoded);service.m_world.remote.CachedRefId=17;
    quest.follower=&npc;service.OnNotifyActorTeleport(decoded);quest.follower=nullptr;
    decoded.CellId.ModId=1;service.OnNotifyActorTeleport(decoded);decoded.CellId.ModId=0;
    npc.cell.formID=7;service.OnNotifyActorTeleport(decoded);npc.cell.formID=0;
    service.m_world.compatible=false;service.OnNotifyActorTeleport(decoded);
    assert(service.moves==1);
}
"""
with tempfile.TemporaryDirectory() as temp:
    binary=Path(temp,"teleport")
    subprocess.run(["g++","-std=c++20","-x","c++","-","-o",binary],
                   input=teleport_wire_fixture+teleport_header+teleport_codec+grant_header+grant_codec+
                   teleport_runtime_fixture+teleport+teleport_cases,text=True,check=True)
    subprocess.run([binary],check=True)
print("PASS relinquish relocation is scoped to the current replica, preserves follower and room guards, and round-trips both identity fields")
