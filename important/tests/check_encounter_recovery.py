"""Exercise the shipping actor reconciliation and server quest filter with deterministic frames."""
from pathlib import Path
import tempfile
import subprocess
import sys

root = Path(sys.argv[1], "Code")
actor = (root / "client/Services/Generic/CoopInteraction.cpp").read_text()
server = (root / "server/Services/QuestService.cpp").read_text()
reconcile = actor[actor.index("struct PeaceSnapshot"):actor.index("void ApplyPeace")]
quest_client=(root/"client/Services/Generic/QuestService.cpp").read_text()
named_alias=quest_client[quest_client.index("TESObjectREFR* QuestService::FindNamedReferenceAlias"):
                         quest_client.index("std::string QuestService::CaptureQuestTargets")]
story_trace = quest_client[quest_client.index("static void TraceScriptEventQuest"):
                           quest_client.index("#endif\n\nTESObjectREFR* QuestService::FindNamedReferenceAlias")]
scope_start = server.index("    if (!pParty) return;")
scope = server[scope_start:server.index("    if (message.Status == RequestQuestUpdate::Started", scope_start)]
assert "SharesQuest" in scope and "knownRepeatStart" in scope
party = (root / "server/Services/PartyService.h").read_text()
conversation = party[party.index("        struct Conversation"):party.index("        struct Follower")]
fixture = r"""
#include "Games/ReplicaPose.h"
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <strings.h>
#include <string_view>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <type_traits>
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
namespace glm {
struct vec3 { float x,y,z; };
vec3 operator-(vec3 a,vec3 b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
float length(vec3 a){return std::sqrt(a.x*a.x+a.y*a.y+a.z*a.z);}
}
std::vector<std::string_view> storyRows;
namespace spdlog {
template<class... A> void info(std::string_view format, A...) {
    if (format.starts_with("STM npc trace: story")) storyRows.push_back(format);
}
}
struct BSFixedString { const char* text; BSFixedString(const char* t):text(t){} const char* AsAscii()const{return text;} };
struct Joint { glm::vec3 worldPosition; };
struct Skeleton { Joint hips{{0,0,0}}, head{{0,0,45}}; bool present=true;
 Joint* GetByName(const BSFixedString& s){ return !present ? nullptr : (strstr(s.text,"Head") ? &head : &hips); } };
struct Role { ReplicaPose Pose; bool player=false,remote=true;bool IsRemote(){return remote;}bool IsPlayer(){return player;} };
struct Actor {
 struct Graph { bool ready=true,bleeding=false;bool IsReady(){return ready;}
 bool GetVariableBool(BSFixedString*,bool* result){*result=bleeding;return true;} } animationGraphHolder;
 unsigned formID=123;Skeleton root;Role role;
 Actor* baseForm{}; bool isActor=true;
 struct {unsigned flags1{};bool bleed=false;bool IsBleedingOut(){return bleed;}} actorState;
 bool loaded=true,disabled=false,dead=false,fighting=false,rag=false,rebuildWorks=true;
 int rebuilds{},getups{},stand{},stops{},revives{},ragFixes{};
 Actor* target{};
 Skeleton* GetNiNode(){return loaded?&root:nullptr;} Role* GetExtension(){return &role;}
 bool IsInRagdollState(){return rag;}bool IsDisabled(){return disabled;}bool IsDead(){return dead;}
 Actor* GetCombatTarget(){return target;}bool IsInCombat(){return fighting;}
 void RestoreRemoteLife(){++revives;dead=false;}
 void StopCombat(){++stops;fighting=false;target=nullptr;}
 void RefreshReplicaModel(){++rebuilds;if(rebuildWorks){root.head.worldPosition={0,0,45};rag=false;actorState.flags1=0;}}
 void PotentiallyFixRagdollState(){++ragFixes;}void InitiateGetUpPackage(){++getups;}
 bool SendAnimationEvent(const BSFixedString*){++stand;animationGraphHolder.bleeding=false;return true;}
};
struct PlayerCharacter : Actor {static Actor* Get(){static PlayerCharacter player;return &player;}};
Actor* nativeOpponent{};
using TESObjectREFR=Actor;
struct TESQuest {
 unsigned formID=12, currentInstanceID=2;
 struct Aliases {
  void* entries[4]{};
  void** data=entries;
  unsigned length{},capacity=4;
  auto begin()const{return data;}auto end()const{return data+length;}
 } aliases;
 std::map<unsigned,Actor*> references;
 bool IsStopped(){return !nativeOpponent;}
 Actor* GetAliasedRef(unsigned id){auto it=references.find(id);return it!=references.end()?it->second:id==7?nativeOpponent:nullptr;}
};
struct TESForm { static TESQuest* GetById(unsigned){static TESQuest quest;return &quest;} };
template<class T>T* Cast(TESQuest* quest){return quest;}
template<class T>T* Cast(Actor* ref){return ref&&ref->isActor?ref:nullptr;}
struct NativeQuestAlias {
 BSFixedString Name;
 TESQuest* Owner;
 unsigned Id;
 uint16_t FillType{};
 const char* Type="Ref";
 BSFixedString QType()const{return Type;}
};
struct QuestService {static TESObjectREFR* FindNamedReferenceAlias(TESQuest&,const char*) noexcept;};
#define _stricmp strcasecmp
struct PlayerComponent{unsigned Id;};struct FormIdComponent{unsigned Id;};
struct World{uint64_t GetTick(){return 10000;} struct View:std::vector<int>{template<class T>T get(int)const{return {99};}};
 template<class...T>View view(){return {};}};
"""
checks = r"""
int main(){
 TESQuest story;
 Actor trigger, spawned;trigger.formID=0x1000;trigger.isActor=false;spawned.formID=0xFF001002;
 struct EventAlias { NativeQuestAlias Definition; uint32_t Event, Slot; };
 EventAlias event{{"Trigger",&story,10,3},3,7}, otherEvent{{"Other",&story,11,3},4,7};
 NativeQuestAlias created{"Spawn",&story,12,4};
 story.references={{10,&trigger},{11,&trigger},{12,&spawned}};
 story.aliases.entries[0]=&event.Definition;story.aliases.entries[1]=&otherEvent.Definition;
 story.aliases.entries[2]=&created;story.aliases.length=3;
 TraceScriptEventQuest(story,5);
 assert(storyRows.size()==2 && storyRows[0].starts_with("STM npc trace: story quest") &&
        storyRows[1].starts_with("STM npc trace: story actor"));
 storyRows.clear();event.Definition.Type="Loc";
 TraceScriptEventQuest(story,5);assert(storyRows.empty());
 event.Definition.Type="Ref";story.references.erase(10);
 TraceScriptEventQuest(story,5);assert(storyRows.empty());
 story.references[10]=&trigger;story.aliases.length=5;
 TraceScriptEventQuest(story,5);assert(storyRows.empty());

 World world;auto start=Clock::now();auto state=[&]{PeaceSnapshot s{};s.encounter=true;s.expires=start+15s;return s;};
 auto frame=[&](Actor& npc, PeaceSnapshot& s,int elapsed){return VerifyStanding(world,&npc,s,start+std::chrono::milliseconds(elapsed));};
 Actor challenger;auto native=state();nativeOpponent=&challenger;challenger.animationGraphHolder.bleeding=true;
 auto* quest=TESForm::GetById(0x47AE6);
 NativeQuestAlias playerAlias{"Player",quest,0},opponentAlias{"opponent",quest,7};
 quest->aliases.entries[0]=&playerAlias;quest->aliases.entries[1]=&opponentAlias;quest->aliases.length=2;
 assert(frame(challenger,native,0)&&challenger.animationGraphHolder.bleeding);
 assert(!challenger.revives&&!challenger.stand&&!challenger.getups&&!challenger.stops);
 nativeOpponent=nullptr;
 // A living biped is lying flat even though the engine reports normal knock, life and ragdoll flags.
 Actor model;auto s=state();model.root.head.worldPosition={40,0,2};
 bool complete=false;for(int ms=0;ms<=6000;ms+=100)if(frame(model,s,ms)){complete=true;break;}
 assert(complete && model.rebuilds==1 && !model.revives && model.stand>0);
 // A game-supplied get-up animation can finish on its own before any fallback is needed.
 Actor recovery;auto t=state();recovery.rag=true;recovery.actorState.flags1=6u<<25;
 assert(!frame(recovery,t,0));assert(!frame(recovery,t,1200));assert(recovery.getups==0);
 recovery.rag=false;recovery.actorState.flags1=0;assert(!frame(recovery,t,1800));assert(frame(recovery,t,2800));
 assert(!recovery.rebuilds);
 Actor late;auto u=state();late.loaded=false;late.dead=true;assert(!frame(late,u,0));
 late.loaded=true;late.rag=true;assert(!frame(late,u,900));assert(late.revives==1 && late.ragFixes==1 && late.getups==1);
 late.dead=true;assert(frame(late,u,1100));assert(late.revives==1);
 Actor knee;auto b=state();knee.animationGraphHolder.bleeding=true;knee.animationGraphHolder.ready=false;
 assert(!frame(knee,b,0) && !knee.stand);knee.animationGraphHolder.ready=true;
 assert(!frame(knee,b,200) && knee.stand==1 && !knee.animationGraphHolder.bleeding);
 assert(frame(knee,b,1400) && !knee.rebuilds);
 Actor chair;auto v=state();chair.actorState.flags1=3u<<14;chair.root.head.worldPosition={30,0,1};
 assert(frame(chair,v,0) && !chair.stand && !chair.rebuilds);
 Actor other,adversary;auto p=state();other.target=&adversary;other.fighting=true;assert(frame(other,p,0)&&!other.stops);
 Actor permanent;auto q=state();permanent.rebuildWorks=false;permanent.rag=true;
 for(int ms=0;ms<15000;ms+=100)assert(!frame(permanent,q,ms));
 assert(frame(permanent,q,15000) && permanent.rebuilds==1);
 Actor alone;auto r=state();r.encounter=false;alone.role.remote=false;assert(frame(alone,r,0));
 auto k=state();alone.role.remote=true;alone.target=PlayerCharacter::Get();alone.fighting=true;
 assert(!frame(alone,k,0) && alone.stops==0);alone.fighting=true;alone.target=&adversary;
 assert(frame(alone,k,200) && alone.stops==0);
}
"""
quest_fixture = r"""
using GameId=unsigned;
struct DialogueAnchor {unsigned Choice{},TopicInfo{},TopicQuest{},TargetForm{};};
struct Party {
CONVERSATION
unsigned LeaderPlayerId=1;
std::map<unsigned,Conversation> Talks,Brawls;
} data;
struct Player {unsigned id=1;unsigned GetId(){return id;}} owner;
struct RequestQuestUpdate {enum {StageUpdate,Started,Stopped};unsigned Id{}, Status{};bool JournalObjective{},CompletedRunOnce{},BindInstance{true};unsigned Stage{};};
struct Notice {unsigned ClientQuestType{},Subject{},Encounter{};};
bool bEnableMiscQuestSync=false;
namespace CampaignReplication {struct Link {enum class Mode{Disabled,Failed,Ready};};}
namespace CampaignAccess {
 auto mode=CampaignReplication::Link::Mode::Ready;
 struct Link {auto State(){return mode;}};
 Link Authority(){return {};}
}

void route(Party* pParty, Player* pPlayer, RequestQuestUpdate message, Notice& notify, int& sent,bool knownSharedQuest=false,bool knownRepeatStart=false){
 const Party::Conversation* participants=nullptr;
 std::string targets;
 const auto rejected=[](const char*) {};
FILTER
 ++sent;
}
int main(){
 auto& talk=data.Talks[1];talk.Expires=Clock::now()+10s;
 talk.Anchor={1,91,100,81};talk.ChoiceListeners={2};talk.ChoiceExpires=talk.Expires;talk.Encounter=11;
 auto sends=[&](unsigned id,unsigned status,bool inJournal,unsigned& encounter,unsigned type=6){Notice n{type};int sent=0;
 route(&data,&owner,{id,status,inJournal},n,sent);encounter=n.Encounter;return sent;};unsigned e{};
 assert(sends(100,0,true,e)==1 && e==11);
 assert(!sends(200,0,true,e)&&!sends(201,1,true,e)&&!sends(202,2,true,e));
 talk.ChoiceListeners.clear();assert(!sends(100,0,true,e));
 data.Brawls[1]=talk;data.Talks.clear();assert(!sends(200,0,true,e));
 data.Brawls.clear();assert(sends(200,0,true,e)==1 && !e);assert(!sends(200,0,false,e));
 assert(sends(200,1,true,e)&&!sends(200,2,true,e));
 owner.id=2;
 auto guest=[&](unsigned status,bool inJournal,bool known,bool completed=false){Notice n{6};int sent=0;route(&data,&owner,{200,status,inJournal,completed},n,sent,known);return sent;};
 assert(guest(0,true,false));assert(guest(0,true,true));assert(!guest(0,false,true));
 assert(guest(1,true,true)&&guest(2,true,true));
 assert(guest(2,false,true,true)&&!guest(2,false,false,true));
 Notice repeat{6};int repeated=0;route(&data,&owner,{200,1,false,false},repeat,repeated,false,true);
 assert(repeated==1);
 data.Brawls[2]=talk;assert(!guest(0,true,true));
 data.Brawls.clear();data.Talks[2]=talk; // Speaker's generic dialogue quest is unrelated.
 auto oneShot=[&](unsigned status,unsigned stage,bool objective,bool known,unsigned type=6){
    Notice n{type};int sent=0;route(&data,&owner,{300,status,objective,false,false,stage},n,sent,known);
    assert(!n.Encounter);return sent;
 };
 assert(!oneShot(1,0,false,false)&&!oneShot(0,10,false,false));
 assert(oneShot(1,0,true,false)); // observed native start, reissued after the first objective
 assert(oneShot(0,10,true,false)); // stage fragment displayed the objective
 assert(oneShot(0,200,false,true)&&oneShot(2,255,false,true)); // turn-in removed the objective
 assert(!oneShot(0,10,true,false,0)); // hidden framework quest
 // Identical native objective acceptance when disk history is unavailable.
 CampaignAccess::mode=CampaignReplication::Link::Mode::Failed;
 assert(oneShot(1,0,true,false)&&oneShot(0,10,true,false));
 assert(oneShot(0,200,false,true)&&oneShot(2,255,false,true));
 assert(!oneShot(0,10,true,false,0)&&!oneShot(0,10,false,false));
 CampaignAccess::mode=CampaignReplication::Link::Mode::Disabled;
 assert(!oneShot(1,0,true,false)&&!oneShot(0,200,false,true));

}
"""
with tempfile.TemporaryDirectory() as tmp:
    for name, source in [('actor',fixture+story_trace+named_alias+reconcile+checks),
                         ('scope',fixture+quest_fixture.replace('CONVERSATION',conversation).replace('FILTER',scope))]:
        exe=Path(tmp,name)
        subprocess.run(['g++','-std=c++20','-I',str(root/'client'),'-x','c++','-','-o',str(exe)],input=source,text=True,check=True)
        subprocess.run([str(exe)],check=True)
print('PASS prone living replica, native get-up, unloaded model, true subsequent death, seating, combat and rebuild limit')
print('PASS witnessed topic, unrelated stages, fight gap, background start/stop and independent journal progress')

movement = (root / "server/Services/CharacterService.cpp").read_text()
entered = movement[movement.index("        const bool npcChangedArea ="):movement.index("            auto& relay = messages[pPlayer];")]
player_server = (root / "server/Services/PlayerService.cpp").read_text()
exterior_actors = player_server[player_server.index("static void SendExteriorActors"):
                               player_server.index("void PlayerService::HandleGridCellShift")]
entry_fixture = r"""
#include <SpatialEpoch.h>
#include <cassert>
#include <cstdlib>
#include <optional>
#include <type_traits>
#include <vector>
namespace spdlog { template<class... A> void debug(A...) {} }
struct Form {
 int Value{};
 bool operator==(const Form&) const = default;
 explicit operator bool() const { return Value != 0; }
 int LogFormat() const { return Value; }
};
struct Location {
 Form Cell{}, WorldSpaceId{};
 int CenterCoords{};
 bool IsInRange(const Location& other, bool dragon) const {
  return WorldSpaceId == other.WorldSpaceId &&
   (WorldSpaceId.Value ? std::abs(CenterCoords - other.CenterCoords) <= (dragon ? 10 : 2) : Cell == other.Cell);
 }
};
struct Character {
 bool Player{}, Dragon{};
 bool IsPlayer() const { return Player; }
 bool IsDragon() const { return Dragon; }
};
struct CharacterSpawnRequest { int Id{}; };
struct Player {
 Location Cell;
 int Received{};
 std::vector<int> Snapshots;
 const Location& GetCellComponent() const { return Cell; }
 int GetId() const { return 1; }
 void Send(const CharacterSpawnRequest& snapshot) { Snapshots.push_back(snapshot.Id); ++Received; }
};
using CellIdComponent = Location;
using CharacterComponent = Character;
struct OwnerComponent { Player* Owner{}; Player* GetOwner() const { return Owner; } };
struct World {
 Player* Players[5];
 int Serialized{};
 const auto& GetPlayerManager() const { return Players; }
 struct Actor { int Id; Location Cell; Character Type; OwnerComponent Owner; };
 std::vector<Actor> Actors;
 struct View {
    std::vector<Actor>& Actors;
    auto begin() const { return Actors.begin(); }
    auto end() const { return Actors.end(); }
    template<class T> const T& get(const Actor& actor) const {
        if constexpr (std::is_same_v<T, CellIdComponent>) return actor.Cell;
        else if constexpr (std::is_same_v<T, CharacterComponent>) return actor.Type;
        else return actor.Owner;
    }
 };
 template<class... T> View view() { return {Actors}; }
};
void Serialize(World& world, int id, CharacterSpawnRequest* snapshot) { ++world.Serialized; snapshot->Id = id; }
struct CharacterService {
    static void Serialize(World& world, const World::Actor& actor, CharacterSpawnRequest* snapshot) {
        ::Serialize(world, actor.Id, snapshot);
    }
};
EXTERIOR_ACTORS
void route(World& m_world, Player& sender, Location previousLocation, Location cellIdComponent,
           SpatialEpoch::Order order, Character characterComponent = {}) {
 const struct { Player* pPlayer; } acMessage{&sender};
 [[maybe_unused]] const struct { int OwnershipEpoch; } owner{3};
 [[maybe_unused]] const int id = 42;
 const int entity = id;
ROUTING
 }
}
int main() {
 using SpatialEpoch::Order;
 Player sender{{{10},{1},6}}, entering{{{10},{1},6}}, otherEntering{{{11},{1},7}},
        alreadyVisible{{{9},{1},5}}, wrongWorld{{{10},{2},6}};
 World world{{&sender, &entering, &otherEntering, &alreadyVisible, &wrongWorld}};
 const Location before{{9},{1},3}, after{{10},{1},6};
 route(world, sender, before, after, Order::Historical);
 route(world, sender, before, after, Order::Newest, {true,false});
 route(world, sender, after, after, Order::Newest);
 assert(world.Serialized == 0);
 route(world, sender, before, after, Order::Newest);
 assert(world.Serialized == 1 && entering.Received == 1 && otherEntering.Received == 1);
 assert(entering.Snapshots == std::vector<int>{42} && otherEntering.Snapshots == std::vector<int>{42});
 assert(sender.Received == 0 && alreadyVisible.Received == 0 && wrongWorld.Received == 0);
 route(world, sender, before, after, Order::Newest, {false,true});
 assert(world.Serialized == 1);

 // The player crosses a CELL boundary without shifting the loaded grid.
 world.Actors = {{1, {{10}, {1}, 8}, {}, {&sender}},
                 {2, {{9}, {1}, 5}, {}, {&sender}},
                 {3, {{10}, {2}, 8}, {}, {&sender}},
                 {4, {{10}, {1}, 8}, {}, {}},
                 {5, {{10}, {1}, 8}, {}, {&entering}},
                 {6, {{10}, {1}, 16}, {false,true}, {&sender}},
                 {7, {{10}, {}, 8}, {}, {&sender}}};
 const Location nearby{{9},{1},5};
 entering.Snapshots.clear();
 SendExteriorActors(world, entering, &nearby);
 assert((entering.Snapshots == std::vector<int>{1,6}));
 SendExteriorActors(world, entering, &entering.Cell);
 assert(entering.Snapshots.size() == 2);
 entering.Snapshots.clear();
 SendExteriorActors(world, entering);
 assert((entering.Snapshots == std::vector<int>{1,2,6}));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp, "movement-entry")
    subprocess.run(["g++", "-std=c++20", "-I", str(root / "common"), "-x", "c++", "-", "-o", str(exe)],
                   input=entry_fixture.replace("ROUTING", entered).replace("EXTERIOR_ACTORS", exterior_actors), text=True, check=True)
    subprocess.run([str(exe)], check=True)
print("PASS full snapshot for newly visible NPC, stable peers, player movements and stale samples")
print("PASS exterior entry snapshot for standing actors, already visible actors and other worlds")

character = (root / "client/Services/Generic/CharacterService.cpp").read_text()
header = (root / "client/Services/CharacterService.h").read_text()
cancel_disable = character[character.index("void ReleaseLeveledDisable("):character.index("\n}\n\nCharacterService::CharacterService")]
conform = character[character.index("void CharacterService::RememberPlacedSimulation("):character.index("void CharacterService::RunLocalUpdates(")]
pending = header[header.index("    struct PendingLeveledConform"):header.index("    struct PlacedSimulation")]
conform_fixture = r"""
#include <cassert>
#include <cstdint>
#include <map>
#include <optional>
namespace entt { using entity = unsigned; }
template<class K, class V> using Map = std::map<K,V>;
namespace spdlog {
template<class... A> void info(A...) {}
template<class... A> void warn(A...) {}
template<class... A> void debug(A...) {}
}
struct GameId { unsigned ModId{}, BaseId{}; bool operator==(const GameId&) const = default; };
struct ActorExtension {
    enum class ReconciliationStage { None, WaitingForDisable, WaitingFor3D };
    ReconciliationStage Reconciliation{};
    unsigned GraphDescriptorHash{1};
};
struct TESForm {
    unsigned formID{};
    bool temporary{};
    static TESForm* GetById(unsigned id);
    bool IsTemporary() const { return temporary; }
};
struct TESNPC : TESForm {} original{{100,false}}, chosen{{101,false}}, other{{102,false}}, resolved{{200,true}};
template<class T> T* Cast(TESForm* form) { return static_cast<T*>(form); }
struct Cell { bool attached{true}; bool IsAttached() const { return attached; } };
struct Actor : TESForm {
    ActorExtension extension;
    Cell cell;
    TESForm* baseForm{&original};
    TESNPC* pick{};
    bool deleted{}, disabled{}, have3D{true}, loadedState{true};
    unsigned disables{}, enables{}, applied{};
    Actor() { formID = 9; }
    ActorExtension* GetExtension() { return &extension; }
    Cell* GetParentCellEx() { return &cell; }
    TESNPC* GetLeveledPick() { return pick; }
    bool IsDeleted() const { return deleted; }
    bool IsDisabled() const { return disabled; }
    const Actor* GetNiNode() const { return have3D ? this : nullptr; }
    void DisableImpl() { ++disables; }
    void EnableImpl() { ++enables; disabled = false; }
};
Actor actor, replacement;
Actor* reference = &actor;
TESForm* TESForm::GetById(unsigned id) {
    if (id == 9) return reference;
    if (id == 101) return &chosen;
    if (id == 102) return &other;
    return nullptr;
}
namespace LeveledNpcSystem {
TESNPC* GetOriginalBase(Actor*) { return &original; }
bool IsLeveledNpcBase(TESNPC*) { return true; }
bool ApplyPick(Actor* a, TESNPC* pick) { ++a->applied; a->pick = pick; a->baseForm = &resolved; return true; }
}
struct BSFixedString { explicit BSFixedString(const char*) {} };
struct UI { static UI* Get() { return nullptr; } bool GetMenuOpen(const BSFixedString&) { return false; } };
struct FormIdComponent {};
struct RemoteComponent {};
struct WaitingFor3D {};
struct World {
    unsigned serverId{42}, epoch{3};
    bool loading{}, bound{true};
    bool IsLoadingSave() const { return loading; }
    bool valid(entt::entity e) const { return bound && e == 7; }
    template<class... T> bool all_of(entt::entity) { return sizeof...(T) == 2; }
    struct Mods { unsigned GetGameId(GameId id) { return id.BaseId; } } mods;
    Mods& GetModSystem() { return mods; }
    static World& Get() { static World world; return world; }
};
namespace Utils { std::optional<unsigned> GetServerId(entt::entity) { return World::Get().serverId; } }
namespace OwnershipSystem { unsigned GetOwnershipEpoch(World& world, entt::entity) { return world.epoch; } }
template<class Value> struct SimulationMap {
    std::map<unsigned, Value> data;
    struct Iterator {
        typename std::map<unsigned, Value>::iterator current;
        const auto* operator->() const { return &*current; }
        Value& value() { return current->second; }
        bool operator==(const Iterator&) const = default;
    };
    Iterator find(unsigned id) { return {data.find(id)}; }
    Iterator end() { return {data.end()}; }
    Value& operator[](unsigned id) { return data[id]; }
};
struct CharacterService {
    World& m_world = World::Get();
    unsigned claims{};
    void ApplyLeveledNpcPick(entt::entity, Actor*, const GameId&) const noexcept;
    void CancelLeveledConform(uint32_t) const noexcept;
    void ProcessLeveledConforms() noexcept;
    void RememberPlacedSimulation(const Actor&, const GameId&, uint32_t, uint32_t) noexcept;
    void ObserveNativeReset(uint32_t) noexcept;
    struct PlacedSimulation { uint32_t ServerId{}, OwnershipEpoch{}; bool NativeReset{}; };
    SimulationMap<PlacedSimulation> m_placedSimulations;
    void ProcessNewEntity(entt::entity) { ++claims; }
PENDING
};
""".replace("PENDING", pending)
conform_cases = r"""
int main() {
    CharacterService service;
    service.ObserveNativeReset(9);
    assert(service.m_placedSimulations.data.empty());
    service.RememberPlacedSimulation(actor, {0,101}, 42, 3);
    service.ObserveNativeReset(9);
    assert(service.m_placedSimulations[9].NativeReset);
    service.RememberPlacedSimulation(actor, {0,101}, 42, 4);
    assert(!service.m_placedSimulations[9].NativeReset && service.m_placedSimulations[9].OwnershipEpoch == 4);
    auto& world = World::Get();
    auto queue = [&](unsigned pick = 101) { service.ApplyLeveledNpcPick(7, reference, {0,pick}); };
    auto frame = [&] { service.ProcessLeveledConforms(); };
    queue(); frame();
    assert(actor.disables == 1 && actor.applied == 0);
    actor.disabled = true; actor.have3D = false;
    ++world.epoch; queue(); frame(); // handoff during the controlled disable
    assert(actor.applied == 1 && actor.disables == 1 && actor.enables == 1 && actor.pick == &chosen);
    actor.have3D = true; frame();
    assert(service.claims == 1 && service.m_pendingLeveledConforms.empty());

    queue(102); frame();
    actor.disabled = true; actor.have3D = false; actor.cell.attached = false;
    frame(); // unloading while our disable is pending balances it without touching the old base
    assert(actor.applied == 1 && actor.enables == 2 && service.m_pendingLeveledConforms.empty());
    actor.cell.attached = true; actor.have3D = true;
    queue(102); frame();
    ++world.serverId; frame(); // the same local form has been assigned to a different server entity
    assert(actor.applied == 1 && actor.enables == 3 && service.m_pendingLeveledConforms.empty());

    actor.disabled = true;
    queue(102); frame(); service.CancelLeveledConform(9);
    assert(actor.disabled && actor.enables == 3); // the game disabled it, so STM must not enable it
    actor.disabled = false;
    queue(102); frame(); reference = &replacement; replacement.disabled = true;
    frame();
    assert(replacement.disabled && !replacement.enables && !replacement.applied);
    assert(service.m_pendingLeveledConforms.empty());
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp, "leveled-conform")
    subprocess.run(["g++", "-std=c++20", "-x", "c++", "-", "-o", str(exe)],
                   input=conform_fixture + cancel_disable + conform + conform_cases, text=True, check=True)
    subprocess.run([str(exe)], check=True)
print("PASS leveled actor rebuild across handoff, detach, stale server binding and native disable")
print("PASS native reset flags only the known placed actor and uses the writable iterator value")

replica_world = (root / "client/Services/Generic/CharacterService.cpp").read_text()
replica_world = replica_world[replica_world.index("bool MatchesReplicaWorld("):
                              replica_world.index("Actor* ReadyPlacedReplica(")]
location_fixture = r"""
#include <cassert>
#include <cstdint>
namespace glm { struct vec3 { float x{},y{}; }; }
struct GameId { unsigned ModId{},BaseId{}; explicit operator bool() const { return BaseId!=0; } };
struct TESObjectCELL;
struct TESForm { static TESObjectCELL* GetById(unsigned); unsigned formID{}; };
struct TESWorldSpace : TESForm {};
struct TESObjectCELL : TESForm {
    TESWorldSpace* worldspace{};
    bool attached=true;
    bool IsAttached() const { return attached; }
};
TESWorldSpace outside{{31}}, unrelated{{32}};
TESObjectCELL exterior{{71}, &outside}, other{{72}, &unrelated}, interior{{81},nullptr};
TESObjectCELL* current=&exterior;
TESObjectCELL* proposed=&exterior;
TESObjectCELL* TESForm::GetById(unsigned id) {
    return id==71?&exterior:id==72?&other:id==81?&interior:nullptr;
}
template<class T>T* Cast(TESObjectCELL* p){return p;}
TESObjectCELL* CurrentActorCell(){return current;}
struct World {
    struct Mods {
        unsigned GetGameId(const GameId& id) { return id.ModId==0 ? id.BaseId : 0; }
        bool GetServerModId(unsigned id, GameId& key) { key={0,id}; return true; }
    } mods;
    Mods& GetModSystem(){return mods;}
};
namespace HomeInstance { bool ProjectionForm(unsigned){return false;} bool PrivateCell(unsigned){return false;} }
namespace HomeScope { bool Private(unsigned){return false;} bool Compatible(GameId,GameId){return true;} }
struct GridCellCoords {
    int X{},Y{};
    static GridCellCoords CalculateGridCellCoords(float x,float y){return {int(x),int(y)};}
};
struct ModManager {
    unsigned reads{};
    static ModManager* Get(){static ModManager manager;return &manager;}
    TESObjectCELL* GetCellFromCoordinates(int x,int y,TESWorldSpace* space,bool create) {
        assert(x==3&&y==4&&space==&outside&&!create);
        ++reads;return proposed;
    }
};
"""
location_cases = r"""
int main(){
    World world;
    const glm::vec3 pose{3,4};
    assert(ReplicaCell(world,{0,71},{0,31},pose)==&exterior);
    assert(!ReplicaCell(world,{0,71},{0,32},pose));
    assert(!ReplicaCell(world,{0,72},{0,31},pose));
    assert(!ReplicaCell(world,{}, {0,32},pose));
    assert(!ReplicaCell(world,{}, {},pose));
    assert(!ReplicaCell(world,{}, {1,31},pose));
    assert(ModManager::Get()->reads==0);
    assert(ReplicaCell(world,{}, {0,31},pose)==&exterior);
    proposed=&other;
    assert(!ReplicaCell(world,{}, {0,31},pose)); // identical coordinates, wrong world
    exterior.attached=false;
    const auto reads=ModManager::Get()->reads;
    assert(!ReplicaCell(world,{0,71},{0,31},pose)&&ModManager::Get()->reads==reads);
    assert(!AcceptHomeSpawn(world,{0,71},{0,32}));
    current=&interior;
    assert(ReplicaCell(world,{0,81},{},pose)==&interior);
    assert(!ReplicaCell(world,{0,81},{0,31},pose));
    assert(!AcceptHomeSpawn(world,{0,71},{0,31}));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp, "replica-world")
    subprocess.run(["g++", "-std=c++20", "-x", "c++", "-", "-o", str(exe)],
                   input=location_fixture + replica_world + location_cases, text=True, check=True)
    subprocess.run([str(exe)], check=True)
wire = (root / "encoding/Messages/CharacterSpawnRequest.cpp").read_text()
assert "WorldSpaceId.Serialize(aWriter);" in wire and "WorldSpaceId.Deserialize(aReader);" in wire
assert "apSpawnRequest->WorldSpaceId = pCellIdComponent->WorldSpaceId;" in (root / "server/Services/CharacterService.cpp").read_text()
print("PASS NPC snapshot and movement recovery use the confirmed world, including a temporary exterior cell")

handoff = (root / "client/Services/Generic/CharacterService.cpp").read_text()
spawn_authority = handoff[handoff.index("static void SetSpawnAuthority("):
                         handoff.index("void CharacterService::OnOwnershipTransfer(")]
queue_grant = handoff[handoff.index("bool CharacterService::DeferOwnershipGrant("):
                      handoff.index("void CharacterService::AdoptOwnership(")]
finish_grants = handoff[handoff.index("void CharacterService::RunPendingOwnershipGrants("):
                        handoff.index("void CharacterService::OnRemoveCharacter(")]
server_handoff = (root / "server/Services/CharacterService.cpp").read_text()
server_handoff = server_handoff[server_handoff.index("bool CharacterService::TransferOwnership("):
                               server_handoff.index("void CharacterService::RememberLeveledSimulator(")]
assert server_handoff.index("apPlayer->Send(snapshot);") < server_handoff.index("ownerComponent.SetOwner(apPlayer);")
assert "DeferOwnershipGrant(acMessage, &waiting)" in handoff
assert "SetSpawnAuthority(waiting, acMessage);" in handoff
assert "DeferOwnershipGrant(acMessage, pWaitingFor3D ? &pWaitingFor3D->SpawnRequest : nullptr)" in handoff
assert "finalPosition.Position = movement->Position;" in server_handoff
grant_fixture = r"""
#include <cassert>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <type_traits>
#include <utility>
#include <vector>
using GameId=uint32_t;
namespace glm {
struct vec3 { float x{}; };
float distance(const vec3& a,const vec3& b){return a.x>b.x?a.x-b.x:b.x-a.x;}
}
namespace entt { using entity=unsigned; }
struct NotifyOwnershipTransfer {
 uint32_t ServerId{},OwnershipEpoch{},LeveledNpcPickId{},FactionsContent{};
 struct { unsigned InitialActorValues{},InitialInventory{};bool IsDead{},IsWeaponDrawn{}; } CurrentActorData;
 struct HandoffLocation { GameId CellId{},WorldSpaceId{};glm::vec3 Position; };
 std::optional<HandoffLocation> FinalPosition;
};
struct CharacterSpawnRequest {
 GameId CellId=8,WorldSpaceId=10;
 glm::vec3 Position;
 uint32_t OwnershipEpoch{},LeveledNpcPickId{},InitialActorValues{},InventoryContent{},FactionsContent{};
 bool IsPlayer{},IsPlayerSummon{},IsDead{},IsWeaponDrawn{};
};
struct RemoteComponent { uint32_t OwnershipEpoch{},CachedRefId{30}; };
struct FormIdComponent { uint32_t Id=30; };
struct WaitingFor3D {};
namespace spdlog { template<class... T> void info(T...){} }
namespace NpcTrace {
void Snapshot(const CharacterSpawnRequest&,uint32_t,const char*,const char*){}
void Record(uint32_t,uint32_t,uint32_t,const char*,const char*){}
}
struct Cell {};
Cell attached;
struct Actor {
 bool ready=false;
 Cell* cell=&attached;
 glm::vec3 position{};
 unsigned moves{};
 Cell* GetParentCellEx(){return cell;}
 void* GetNiNode(){return ready?this:nullptr;}
 void MoveTo(Cell* target,const glm::vec3& next){assert(target==&attached);position=next;++moves;}
} npc;
struct TESForm{static Actor* GetById(uint32_t form){return form==30?&npc:nullptr;}};
template<class T>T* Cast(Actor* actor){return static_cast<T*>(actor);}
struct World {
 bool known=false,waiting=false,visible=false,inScope=true,matchingWorld=true;
 uint64_t tick{};
 RemoteComponent remote;
 FormIdComponent form;
 uint64_t GetTick(){return tick;}
 template<class T>T* try_get(entt::entity) {
   if constexpr(std::is_same_v<T,RemoteComponent>)return &remote;
   else return &form;
 }
 template<class T>bool all_of(entt::entity){return waiting;}
} world;
namespace Utils { std::optional<entt::entity> FindEntityByServerId(uint32_t id){
 return id==9&&world.known?std::optional<entt::entity>{1}:std::nullopt;
} }
bool AcceptHomeSpawn(World& world,GameId,GameId){return world.inScope;}
bool MatchesReplicaWorld(World& world,const Cell&,GameId){return world.matchingWorld;}
Cell* ReplicaCell(World& world,GameId,GameId,const glm::vec3&){return world.visible?&attached:nullptr;}
struct CharacterService {
 World& m_world=world;
 struct Transport { uint32_t GetLocalPlayerId() const { return 2; } } m_transport;
 struct PendingOwnershipGrant {
   NotifyOwnershipTransfer Message; GameId CellId,WorldSpaceId; glm::vec3 Position; uint64_t Expires;
 };
 std::map<uint32_t,PendingOwnershipGrant> m_pendingOwnershipGrants;
 std::set<uint32_t> m_pendingCellSpawns;
 std::vector<std::pair<uint32_t,uint32_t>> declined;
 std::vector<uint32_t> adopted;
 bool DeferOwnershipGrant(const NotifyOwnershipTransfer&,CharacterSpawnRequest*) noexcept;
 void RunPendingOwnershipGrants() noexcept;
 void DeclineOwnership(uint32_t id,uint32_t epoch){declined.emplace_back(id,epoch);}
 void AdoptOwnership(entt::entity entity,Actor& actor,const NotifyOwnershipTransfer& grant){
   assert(entity==1&&&actor==&npc);
   if(grant.FinalPosition)assert(actor.position.x==grant.FinalPosition->Position.x);
   adopted.push_back(grant.OwnershipEpoch);
 }
};
"""
grant_cases = r"""
int main(){
 CharacterService service;
 CharacterSpawnRequest spawn;
 NotifyOwnershipTransfer grant{9,41,11,22,{33,44,true,true}};
 spawn.OwnershipEpoch=40;spawn.IsPlayer=true;
 assert(!service.DeferOwnershipGrant(grant,&spawn));
 spawn.IsPlayer=false;spawn.IsPlayerSummon=true;
 assert(!service.DeferOwnershipGrant(grant,&spawn));
 spawn.IsPlayerSummon=false;service.m_pendingCellSpawns.insert(9);
 assert(service.DeferOwnershipGrant(grant,&spawn));
 assert(spawn.OwnershipEpoch==41&&spawn.IsDead&&spawn.IsWeaponDrawn&&spawn.InventoryContent==44&&
        spawn.InitialActorValues==33&&spawn.LeveledNpcPickId==11&&spawn.FactionsContent==22);
 service.RunPendingOwnershipGrants(); // full snapshot still waiting for its cell
 assert(service.adopted.empty()&&service.declined.empty());
 world.known=true;world.remote.OwnershipEpoch=41;world.waiting=true;
 world.visible=true;npc.ready=true;
 service.RunPendingOwnershipGrants(); // loading the 3D is not yet a completed setup
 assert(service.adopted.empty()&&service.declined.empty());
 world.waiting=false;
 service.RunPendingOwnershipGrants();service.RunPendingOwnershipGrants();
 assert(service.adopted==std::vector<uint32_t>{41});

 grant.OwnershipEpoch=42;assert(service.DeferOwnershipGrant(grant,&spawn));
 world.remote.OwnershipEpoch=43;
 service.RunPendingOwnershipGrants();
 assert(service.m_pendingOwnershipGrants.empty()&&service.declined.empty());
 assert(service.adopted==std::vector<uint32_t>{41});

 grant.OwnershipEpoch=44;world.remote.OwnershipEpoch=44;npc.ready=false;
 assert(service.DeferOwnershipGrant(grant,&spawn));
 world.tick=5000;
 service.RunPendingOwnershipGrants();
 assert(service.declined.size()==1&&service.declined.back().second==44);

 grant.OwnershipEpoch=45;world.remote.OwnershipEpoch=45;world.inScope=true;
 assert(service.DeferOwnershipGrant(grant,&spawn));
 world.inScope=false;npc.ready=true;
 service.RunPendingOwnershipGrants();
 assert(service.declined.size()==2&&service.declined.back().second==45);
 assert(service.m_pendingOwnershipGrants.empty()&&service.adopted==std::vector<uint32_t>{41});

 world.inScope=true;world.remote.OwnershipEpoch=46;world.visible=false;
 grant.OwnershipEpoch=46;
 assert(!service.DeferOwnershipGrant(grant,nullptr));
 grant.FinalPosition=NotifyOwnershipTransfer::HandoffLocation{15,10,{70}};
 assert(service.DeferOwnershipGrant(grant,nullptr)); // already known; no fresh spawn
 service.RunPendingOwnershipGrants();
 assert(npc.moves==0&&service.adopted.size()==1); // destination has not loaded
 world.visible=true;
 world.remote.CachedRefId=31;
 service.RunPendingOwnershipGrants();
 assert(npc.moves==0&&service.adopted.size()==1);
 world.remote.CachedRefId=30;
 service.RunPendingOwnershipGrants();service.RunPendingOwnershipGrants();
 assert((npc.moves==1&&service.adopted==std::vector<uint32_t>{41,46}));

 grant.OwnershipEpoch=47;world.remote.OwnershipEpoch=47;
 assert(service.DeferOwnershipGrant(grant,&spawn));
 assert(spawn.CellId==15&&spawn.WorldSpaceId==10&&spawn.Position.x==70);
 world.waiting=true;
 service.RunPendingOwnershipGrants();
 assert(service.adopted.size()==2);
 world.waiting=false;
 service.RunPendingOwnershipGrants();
 assert((npc.moves==1&&service.adopted==std::vector<uint32_t>{41,46,47}));

 grant.OwnershipEpoch=48;world.remote.OwnershipEpoch=48;
 grant.FinalPosition->Position.x=90;
 assert(service.DeferOwnershipGrant(grant,nullptr));
 world.inScope=false;
 service.RunPendingOwnershipGrants();
 assert(npc.moves==1&&service.adopted.size()==3&&service.declined.back().second==48);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp, "pending-owner")
    subprocess.run(["g++", "-std=c++20", "-x", "c++", "-", "-o", str(exe)],
                   input=grant_fixture + spawn_authority + queue_grant + finish_grants + grant_cases, text=True, check=True)
    subprocess.run([str(exe)], check=True)
print("PASS encounter ownership waits for the replica, applies one matching grant and declines expired or out-of-scope grants")
