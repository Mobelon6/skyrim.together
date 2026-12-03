"""Exercise the production character owner policy for leader, challenger and follower-owner roles."""
from pathlib import Path
import subprocess, sys, tempfile
root=Path(sys.argv[1],"Code/server")
source=(root/"Services/CharacterService.cpp").read_text()
start=source.index("static bool MatchesDialogueTarget")
end=source.index("void CharacterService::AssignInteractionOwner",start)
rule=source[start:end]
handoff=source[source.index("void CharacterService::TransferToNextOwner("):source.index("ActorData CharacterService::BuildActorData(")]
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
namespace entt{using entity=unsigned;}
namespace spdlog {template<class...T>void debug(T&&...){}template<class...T>void warn(T&&...){}}
namespace glm {struct vec3 {float X{};};float distance(vec3 a,vec3 b){return std::abs(a.X-b.X);}}
struct GameId{unsigned n{};auto LogFormat()const{return uint64_t(n);}bool operator==(const GameId&)const=default;explicit operator bool() const{return n!=0;}};
struct DialogueAnchor{GameId TargetForm{81};unsigned TargetEntity{42};GameId Cell{3},WorldSpace{};glm::vec3 Position;};
struct MovementComponent {glm::vec3 Position;};
struct FormIdComponent{GameId Id{81};};
struct CellIdComponent{bool near=true;GameId Cell{3},WorldSpaceId{};
 bool IsInRange(const CellIdComponent&,bool)const{return near;}
 bool SamePresence(const CellIdComponent& c)const{return near&&c.near;}};
struct Player{unsigned id{};CellIdComponent cell;auto& GetCellComponent(){return cell;}auto GetId(){return id;}auto GetCharacter(){return std::optional<unsigned>{id};}};
struct OwnerComponent{Player* old{};unsigned OwnershipEpoch{6};std::vector<Player*>InvalidOwners;bool RetainAfterDialogue{};auto* GetOwner()const{return old;}};
struct CharacterComponent{bool mount{},player{},dead{};bool IsDead()const{return dead;}bool IsMount()const{return mount;}bool IsPlayer()const{return player;}bool IsDragon()const{return false;}};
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
 template<class...Ts> auto& view(){return *this;}const unsigned*find(unsigned)const{return &token;}const unsigned*end()const{return nullptr;}unsigned token{};
 template<class T>const T& get(unsigned)const{if constexpr(std::is_same_v<T,OwnerComponent>)return o;else if constexpr(std::is_same_v<T,CellIdComponent>)return loc;else if constexpr(std::is_same_v<T,FormIdComponent>)return f;else return c;}
 PartyService& GetPartyService(){return ps;}static unsigned ToInteger(unsigned n){return n;}};
namespace CampaignAccess{bool RestoreFollowers(World&){return true;}}
struct CharacterService{World&m_world;enum class OwnershipTransferReason{LeaderAssignment,LeaderClaim,PartyInteraction};
 static const char*GetOwnershipTransferReasonName(OwnershipTransferReason){return "";}
 bool CanClaimOwnership(Player*,entt::entity,uint32_t,OwnershipTransferReason)const noexcept;
 void TransferToNextOwner(entt::entity,OwnershipTransferReason)const noexcept;
 bool TransferOwnership(Player* p,entt::entity,OwnershipTransferReason,bool reset)const noexcept{assert(!reset);m_world.o.old=p;return true;}};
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
}
"""
with tempfile.TemporaryDirectory() as temp:
    binary=Path(temp,"owner")
    subprocess.run(["g++","-std=c++20","-x","c++","-","-o",binary],input=mocks+rule+handoff+checks,text=True,check=True)
    subprocess.run([binary],check=True)
print("PASS production ownership: leader default, follower owner, challenger, expiry, scope, player exclusion and stale epochs")
client=(root.parent/"client/Services/Generic/CharacterService.cpp").read_text()
teleport=client[client.index("void CharacterService::OnNotifyActorTeleport("):client.index("void CharacterService::OnPartyJoinedEvent(")]
assert teleport.index("quest && quest->GetAliasedRef(0)==pActor")<teleport.index("MoveActor(pActor,")
print("PASS follower hirer preference during fallback handoff and native alias teleport guard")
