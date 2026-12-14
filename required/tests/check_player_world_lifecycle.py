"""Exercise actual player observation functions and beast appearance consumer."""
from pathlib import Path
import subprocess, sys, tempfile
root=Path(sys.argv[1])/"Code/client"
player=(root/"Services/Generic/PlayerService.cpp").read_text()
character=(root/"Services/Generic/CharacterService.cpp").read_text()
header=(root/"Services/PlayerService.h").read_text()
def function(src,name):
    start=src.index(name)
    i=src.index("{",start);depth=1;j=i+1
    while depth:
        depth+=(src[j]=="{")-(src[j]=="}");j+=1
    return src[start:j]
for name in ["OnConnected","OnDisconnected"]:
    assert "ResetPlayerObservations();" in function(player,"void PlayerService::"+name+"(")
state=header[header.index("    std::optional<uint16_t> m_reportedLevel;"):header.index("    uint32_t m_cachedMainSpellId")]
methods=["ResetPlayerObservations","ReportLevel","RunLevelUpdates","RunBeastFormDetection","OnPlayerLevelEvent"]
fixture=r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>
#include <string>
using namespace std::chrono_literals;
struct FormIdComponent{uint32_t Id;};
struct LocalComponent{};
struct BeastFormChangeEvent{};
struct PlayerLevelEvent{};
struct PlayerLevelRequest{uint16_t NewLevel{};};
struct RequestRespawn{uint32_t ActorId{},ChangeFlags{};std::string AppearanceBuffer;};
struct TESNPC{
    void Serialize(std::string* out){*out="appearance";}
    uint32_t GetChangeFlags(){return 5;}
};
struct Actor{TESNPC* baseForm{};};
struct Race{uint32_t formID{};};
struct PlayerCharacter:Actor{
    static inline PlayerCharacter* current{};
    Race* race{};uint16_t level{};
    static PlayerCharacter* Get(){return current;}
    uint16_t GetLevel(){return level;}
};
template<class T>T* Cast(TESNPC* p){return p;}
struct View{
    std::vector<unsigned> entities;
    auto begin()const{return entities.begin();}
    auto end()const{return entities.end();}
    template<class T>T get(unsigned e)const{return {e};}
};
struct World{
    bool loading{},assigned{};int beast{};
    bool IsLoadingSave()const{return loading;}
    template<class... T>View view()const{return View{assigned?std::vector<unsigned>{0x14}:std::vector<unsigned>{0x20}};}
    World& GetDispatcher(){return *this;}
    void trigger(BeastFormChangeEvent){++beast;}
};
struct Transport{
    bool online{},sendOk=true;
    std::vector<uint16_t> levels;std::vector<RequestRespawn> respawns;
    bool IsConnected()const{return online;}
    bool IsOnline()const{return online;}
    bool Send(PlayerLevelRequest p){if(!sendOk)return false;levels.push_back(p.NewLevel);return true;}
    bool Send(RequestRespawn p){if(!sendOk)return false;respawns.push_back(p);return true;}
};
namespace Utils{
    std::optional<uint32_t> id;
    Actor* actor{};
    std::optional<uint32_t> GetServerId(unsigned){return id;}
    template<class T>T* GetByServerId(uint32_t){return actor;}
}
namespace spdlog{template<class...T>void error(const char*,T...){}template<class...T>void warn(const char*,T...){}}
struct PlayerService{
    World& m_world;Transport& m_transport;
""" + state + r"""
    void ResetPlayerObservations() noexcept;
    void ReportLevel() noexcept;
    void RunLevelUpdates() noexcept;
    void RunBeastFormDetection() noexcept;
    void OnPlayerLevelEvent(const PlayerLevelEvent&) noexcept;
};
struct CharacterService{
    World& m_world;Transport& m_transport;
    void OnBeastFormChange(const BeastFormChangeEvent&)const noexcept;
};
"""
# MSVC's __FUNCTION__ string concatenation is not supported by g++.
fixture+="\n".join(function(player,"void PlayerService::"+name+"(") for name in methods)
fixture+=function(character,"void CharacterService::OnBeastFormChange(").replace('__FUNCTION__ "',' "OnBeastFormChange')
fixture+=r"""
int main(){
    World w;Transport t;PlayerService p{w,t};CharacterService c{w,t};
    PlayerCharacter local;Race race{0xCDD84};TESNPC base;
    local.race=&race;local.baseForm=&base;local.level=12;
    PlayerCharacter::current=&local;
    p.RunLevelUpdates();p.RunBeastFormDetection();assert(t.levels.empty()&&!w.beast);
    t.online=true;t.sendOk=false;p.RunLevelUpdates();assert(t.levels.empty()&&!p.m_reportedLevel);
    t.sendOk=true;p.m_levelPoll={};p.RunLevelUpdates();assert(t.levels.size()==1&&t.levels.back()==12);
    p.OnPlayerLevelEvent({});assert(t.levels.size()==1);
    local.level=13;p.OnPlayerLevelEvent({});assert(t.levels.back()==13&&t.levels.size()==2);
    // Same value must be sent to a new or rebound session.
    p.ResetPlayerObservations();p.RunLevelUpdates();assert(t.levels.size()==3&&t.levels.back()==13);
    local.level=5;p.m_levelPoll={};p.RunLevelUpdates();assert(t.levels.back()==5);
    PlayerCharacter::current=nullptr;p.OnPlayerLevelEvent({});p.RunBeastFormDetection();assert(!w.beast);
    PlayerCharacter::current=&local;p.m_racePoll={};
    p.RunBeastFormDetection();assert(!w.beast&&!p.m_lastRaceFormId);
    c.OnBeastFormChange({});assert(t.respawns.empty());
    w.assigned=true;p.m_racePoll={};p.RunBeastFormDetection();assert(w.beast==1);
    p.m_racePoll={};p.RunBeastFormDetection();assert(w.beast==1);
    c.OnBeastFormChange({});assert(t.respawns.empty());
    Utils::id=9;Utils::actor=&local;c.OnBeastFormChange({});
    assert(t.respawns.size()==1&&t.respawns.back().ActorId==9&&t.respawns.back().ChangeFlags==5);
    p.ResetPlayerObservations();p.RunBeastFormDetection();assert(w.beast==2);
    w.loading=true;p.ResetPlayerObservations();p.RunLevelUpdates();p.RunBeastFormDetection();c.OnBeastFormChange({});
    assert(t.respawns.size()==1&&w.beast==2&&!p.m_reportedLevel);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"player.cpp";src.write_text(fixture)
    exe=Path(d)/"player"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-Wno-missing-field-initializers","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS player observation lifecycle: offline, unassigned, reconnect, failed send, same-level reload, beast appearance")


# Read the actual assignment route and discovery visitor; isolate only the
# native fields needed to run their production null-handling code.
assignment=function(character,"CharacterService::AssignmentAttempt CharacterService::RequestServerAssignment(")
discovery=(root/"Services/Generic/DiscoveryService.cpp").read_text()
visitor=discovery[discovery.index("    const auto visitor = [this]"):discovery.index("    ProcessLists* const pProcessLists")]
assert visitor.index("if (!apReference->GetParentCellEx()) return;")<visitor.index("m_forms.insert(formId)")
assert "pActor->parentCell->formID" not in assignment
assert "objective.instance?objective.instance->quest:nullptr" in assignment
assert assignment.count("pActor->GetCommandingActor()")==1
tint=assignment[assignment.index("        entries.reserve(tints.length);"):assignment.index("\n    }\n\n    if (isPlayer)",assignment.index("        entries.reserve(tints.length);"))]
code=r"""
#include <cassert>
#include <cstdint>
#include <string>
#include <vector>
struct Name {std::string AsAscii()const{return "texture";}};
struct Texture {Name name;};
struct Tint {float alpha;uint32_t color,type;Texture* texture;};
struct Tints {
    std::vector<Tint*> items;
    size_t length;
    Tint* operator[](size_t i)const{return items[i];}
};
struct Entry {float Alpha{};uint32_t Color{},Type{};std::string Name;};
void collect(std::vector<Entry>& entries,const Tints& tints){
""" + tint + r"""
}
int main(){
    Texture tex;Tint a{0.25f,10,2,&tex},b{0.5f,20,3,nullptr};
    Tints t{{nullptr,&a,nullptr,&b},4};
    std::vector<Entry> entries;
    collect(entries,t);
    assert(entries.size()==2&&entries[0].Alpha==0.25f&&entries[0].Color==10&&entries[0].Type==2&&entries[0].Name=="texture");
    assert(entries[1].Alpha==0.5f&&entries[1].Color==20&&entries[1].Type==3&&entries[1].Name.empty());
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"tint.cpp";src.write_text(code)
    exe=Path(d)/"tint"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS native tint serialization skips null entries; structural checks discovery/assignment")


# Production deferred-assignment drain with modeled ECS/request results.
ch=(root/"Services/CharacterService.h").read_text()
enum=ch[ch.index("    enum class AssignmentAttempt"):ch.index("\n",ch.index("    enum class AssignmentAttempt"))]
assert "if (!cell) return AssignmentAttempt::Deferred;" in assignment
assert "if (!pActor||!pActor->baseForm||!pActor->GetExtension())\n        return AssignmentAttempt::Deferred;" in assignment
assert "if (initial) CacheSystem::Setup(m_world,aEntity,pActor);" in assignment
assert "return AssignmentAttempt::Sent;" in assignment
assert assignment.rstrip().endswith("return AssignmentAttempt::Deferred;\n}")
assert "m_deferredAssignments.clear();" in function(character,"void CharacterService::OnDisconnected(")
assert "m_deferredAssignments.erase(cId);" in function(character,"void CharacterService::OnActorRemoved(")
assert "ForgetUnresolvedActor(acEvent.FormId)" in function(character,"void CharacterService::OnActorAdded(")
assert "m_deferredAssignments.insert(cEntity);" in function(character,"void CharacterService::OnAssignCharacter(")
assert "cIsFullSnapshot&&!m_deferredAssignments.empty()" in function(character,"void CharacterService::RunLocalUpdates(")
code=r"""
#include <cassert>
#include <cstdint>
#include <map>
#include <set>
#include <type_traits>
namespace entt{using entity=unsigned;}
struct FormIdComponent{};
struct RemoteComponent{};
struct LocalComponent{};
struct WaitingForAssignmentComponent{};
struct World{
    struct State{bool valid=true,form=true,remote=false,local=false,waiting=false;};
    std::map<entt::entity,State> entities;
    bool reset{};
    bool IsWorldResetPending(){return reset;}
    bool valid(entt::entity e){return entities.contains(e)&&entities.at(e).valid;}
    template<class T>bool has(entt::entity e){
        const auto& s=entities.at(e);
        if constexpr(std::is_same_v<T,FormIdComponent>)return s.form;
        if constexpr(std::is_same_v<T,RemoteComponent>)return s.remote;
        if constexpr(std::is_same_v<T,LocalComponent>)return s.local;
        if constexpr(std::is_same_v<T,WaitingForAssignmentComponent>)return s.waiting;
        return false;
    }
    template<class... T>bool all_of(entt::entity e){return (has<T>(e)&&...);}
    template<class... T>bool any_of(entt::entity e){return (has<T>(e)||...);}
};
struct Transport{bool online=true;bool IsOnline(){return online;}};
struct CharacterService{
    World& m_world;Transport& m_transport;
""" + enum + r"""
    mutable std::set<entt::entity> m_deferredAssignments;
    mutable std::map<entt::entity,AssignmentAttempt> results;
    mutable unsigned calls{};
    AssignmentAttempt RequestServerAssignment(entt::entity e,bool initial)const{
        assert(initial);++calls;
        const auto r=results.at(e);
        if(r==AssignmentAttempt::Sent)m_world.entities.at(e).waiting=true;
        return r;
    }
    void RunDeferredAssignments()const noexcept;
};
"""
code+=function(character,"void CharacterService::RunDeferredAssignments(")
code+=r"""
int main(){
    using A=CharacterService::AssignmentAttempt;
    World w;Transport t;CharacterService c{w,t};
    for(unsigned e=1;e<=7;++e)w.entities[e]={};
    w.entities[2].valid=false;
    w.entities[3].form=false;
    w.entities[4].remote=true;
    w.entities[5].local=true;
    w.entities[6].waiting=true;
    c.m_deferredAssignments={1,2,3,4,5,6,7,8};
    c.results={{1,A::Deferred},{7,A::Ignored}};
    t.online=false;c.RunDeferredAssignments();assert(c.calls==0&&c.m_deferredAssignments.size()==8);
    t.online=true;w.reset=true;c.RunDeferredAssignments();assert(c.calls==0);
    w.reset=false;c.RunDeferredAssignments();assert(c.calls==2&&c.m_deferredAssignments==std::set<entt::entity>{1});
    c.results[1]=A::Sent;c.RunDeferredAssignments();assert(c.calls==3&&c.m_deferredAssignments.empty()&&w.entities[1].waiting);
    c.RunDeferredAssignments();assert(c.calls==3);
    c.m_deferredAssignments.insert(1);c.RunDeferredAssignments();assert(c.calls==3&&c.m_deferredAssignments.empty());
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"assignment.cpp";src.write_text(code)
    exe=Path(d)/"assignment"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-Wno-missing-field-initializers","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS deferred assignment drain: transient recovery, invalid/removed entity, already assigned, terminal failure, offline/reset")


# Exercise production cell discovery against transient native lookup failures.
# The same mapped player cell must reach both events; retry uses the normal scan.
code=r"""
#include <cassert>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>
#include <cstdlib>
struct GameId {uint32_t BaseId{},ModId{};};
struct GridCellCoords {
    static constexpr int m_gridsToLoad=5;
    int X{},Y{};
    bool operator==(const GridCellCoords&)const=default;
    void Reset(){X=Y=std::numeric_limits<int>::max();}
    static bool IsCellInGridCell(GridCellCoords a,GridCellCoords b,bool){
        return std::abs(a.X-b.X)<=2&&std::abs(a.Y-b.Y)<=2;
    }
};
struct TESWorldSpace {uint32_t formID;};
struct TESObjectCELL {uint32_t formID;};
struct TES {
    static inline TES* instance{};
    int currentGridX{},currentGridY{},centerGridX{},centerGridY{};
    static const TES* Get(){return instance;}
};
struct PlayerCharacter {
    static inline PlayerCharacter* instance{};
    TESWorldSpace* space{}; TESObjectCELL* cell{};
    static const PlayerCharacter* Get(){return instance;}
    TESWorldSpace* GetWorldSpace()const{return space;}
    TESObjectCELL* GetParentCellEx()const{return cell;}
};
struct ModManager {
    static inline ModManager* instance{};
    TESObjectCELL* fallback{};
    static ModManager* Get(){return instance;}
    TESObjectCELL* GetCellFromCoordinates(int,int,TESWorldSpace*,bool){return fallback;}
};
struct CellChangeEvent{GameId CellId{},WorldSpaceId{};GridCellCoords CurrentCoords{};};
struct GridCellChangeEvent{uint32_t WorldSpaceId{};GameId PlayerCell{};std::vector<GameId> Cells;GridCellCoords CenterCoords{};};
struct Dispatcher{
    std::vector<CellChangeEvent> cells;
    std::vector<GridCellChangeEvent> grids;
    void trigger(CellChangeEvent e){cells.push_back(e);}
    void trigger(GridCellChangeEvent e){grids.push_back(e);}
};
struct ModSystem{
    uint32_t unavailable{};
    bool GetServerModId(uint32_t form,GameId& id){
        if(form==unavailable)return false;
        id={form,1};return true;
    }
};
struct World{ModSystem mods;ModSystem& GetModSystem(){return mods;}};
namespace spdlog {template<class...T>void error(const char*,T...){} template<class...T>void warn(const char*,T...){}}
namespace fmt {template<class...T>std::string format(const char*,T...){return {};}}
namespace RuntimeDiagnostics {template<class F>void RecordLazy(const char*,F f){f();}}
struct DiscoveryService{
    World& m_world;Dispatcher& m_dispatcher;
    GridCellCoords m_centerGrid{},m_currentGrid{};
    uint32_t m_worldSpaceId{},m_interiorCellId{};
    void ResetCachedCellData() noexcept;
    void VisitExteriorCell(bool) noexcept;
    void VisitInteriorCell(bool) noexcept;
    void DetectGridCellChange(TESWorldSpace*,bool,const GameId&,const GridCellCoords&) noexcept;
};
"""
for name in ["VisitExteriorCell","VisitInteriorCell","DetectGridCellChange","ResetCachedCellData"]:
    code+=function(discovery,"void DiscoveryService::"+name+"(")
code+=r"""
int main(){
    World w;Dispatcher d;DiscoveryService s{w,d};
    s.ResetCachedCellData();
    TES tes;TESWorldSpace a{1},b{2};TESObjectCELL cell{100},other{101};
    PlayerCharacter player;ModManager manager;
    TES::instance=&tes;ModManager::instance=&manager;
    s.VisitExteriorCell(true);s.VisitInteriorCell(true);
    PlayerCharacter::instance=&player;player.space=&a;
    s.VisitExteriorCell(true);
    assert(d.cells.empty()&&d.grids.empty()&&!s.m_worldSpaceId);
    TES::instance=nullptr;s.VisitExteriorCell(true);TES::instance=&tes;
    ModManager::instance=nullptr;s.VisitExteriorCell(true);ModManager::instance=&manager;
    manager.fallback=&cell;w.mods.unavailable=cell.formID;
    s.VisitExteriorCell(false);assert(d.cells.empty()&&d.grids.empty()&&!s.m_worldSpaceId);
    w.mods.unavailable=0;s.VisitExteriorCell(false);
    assert(d.cells.size()==1&&d.grids.size()==1&&s.m_worldSpaceId==a.formID);
    assert(d.cells.back().CellId.BaseId==100&&d.grids.back().PlayerCell.BaseId==100);
    s.VisitExteriorCell(false);assert(d.cells.size()==1&&d.grids.size()==1);
    // New world at identical coordinates: a failed lookup must not consume
    // the forced announcement, and both events must be retried on readiness.
    player.space=&b;manager.fallback=nullptr;
    s.VisitExteriorCell(false);assert(s.m_worldSpaceId==a.formID&&d.cells.size()==1);
    manager.fallback=&other;w.mods.unavailable=b.formID;
    s.VisitExteriorCell(false);assert(s.m_worldSpaceId==a.formID&&d.grids.size()==1);
    w.mods.unavailable=0;s.VisitExteriorCell(false);
    assert(s.m_worldSpaceId==b.formID&&d.cells.size()==2&&d.grids.size()==2);
    assert(d.cells.back().CellId.BaseId==101&&d.grids.back().PlayerCell.BaseId==101);
    // Center shift only does not manufacture another enter-cell message.
    ++tes.centerGridX;s.VisitExteriorCell(false);assert(d.cells.size()==2&&d.grids.size()==3);
    player.space=nullptr;player.cell=nullptr;s.VisitInteriorCell(true);
    assert(d.cells.size()==2);
    player.cell=&cell;s.VisitInteriorCell(false);
    assert(d.cells.size()==3&&s.m_interiorCellId==100&&!s.m_worldSpaceId);
    s.VisitInteriorCell(false);assert(d.cells.size()==3);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"cell.cpp";src.write_text(code)
    exe=Path(d)/"cell"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
connected=function(discovery,"void DiscoveryService::OnConnected(")
assert connected.index("ResetCachedCellData();")<connected.index("VisitCell(true);")
assert connected.index("m_interiorCellId = 0;")<connected.index("VisitCell(true);")
print("PASS cell discovery: missing native cell/world/mapping, same-coordinate world transition, retry and interior")


# Native actor lifetime and send acceptance in the actual 500ms weapon poll.
inventory=(root/"Services/Generic/InventoryService.cpp").read_text()
weapon=function(inventory,"void InventoryService::RunWeaponStateUpdates(")
code=r"""
#include <cassert>
#include <chrono>
#include <cstdint>
#include <vector>
#include <type_traits>
using namespace std::chrono_literals;
// Deterministic clock in the production body; no sleep or changed cadence.
struct TestClock{
 using time_point=std::chrono::steady_clock::time_point;
 static inline time_point time=time_point{}+1s;
 static time_point now(){return time;}
};
struct Actor{
 bool deleted{},loading{};
 struct State{bool drawn{};bool IsWeaponDrawn(){return drawn;}} actorState;
 bool IsDeleted(){return deleted;}bool IsStillLoading(){return loading;}
};
struct TESForm{static inline Actor* native{};static Actor* GetById(uint32_t){return native;}};
template<class T> T* Cast(Actor* a){return a;}
struct FormIdComponent{uint32_t Id=1;};
struct LocalComponent{uint32_t Id=17;bool IsWeaponDrawn{};};
struct DrawWeaponRequest{uint32_t Id{};bool IsWeaponDrawn{};};
struct Transport{
 bool online=true,ok=true;
 unsigned attempts{};
 std::vector<DrawWeaponRequest> sent;
 bool IsConnected(){return online;}
 bool Send(DrawWeaponRequest r){++attempts;if(!ok)return false;sent.push_back(r);return true;}
};
struct World{
 FormIdComponent form;
 LocalComponent local;
 struct View{
  World* world;
  std::vector<int> entities{0};
  auto begin(){return entities.begin();}auto end(){return entities.end();}
  template<class T>T& get(int){
   if constexpr(std::is_same_v<T,FormIdComponent>)return world->form;
   else return world->local;
  }
 };
 template<class... Ts>View view(){return View{this};}
};
struct InventoryService{World m_world;Transport m_transport;void RunWeaponStateUpdates() noexcept;};
""" + weapon.replace("std::chrono::steady_clock","TestClock") + r"""
int main(){
 InventoryService service;auto& state=service.m_world.local;auto& transport=service.m_transport;
 auto tick=[&]{TestClock::time+=500ms;service.RunWeaponStateUpdates();};
 tick();assert(!state.IsWeaponDrawn&&transport.attempts==0);
 Actor actor;actor.actorState.drawn=true;TESForm::native=&actor;
 actor.deleted=true;tick();assert(!state.IsWeaponDrawn&&transport.attempts==0);
 actor.deleted=false;actor.loading=true;tick();assert(!state.IsWeaponDrawn&&transport.attempts==0);
 actor.loading=false;transport.online=false;tick();assert(transport.attempts==0);
 transport.online=true;transport.ok=false;tick();assert(!state.IsWeaponDrawn&&transport.attempts==1);
 service.RunWeaponStateUpdates();assert(transport.attempts==1);
 transport.ok=true;tick();assert(state.IsWeaponDrawn&&transport.sent.size()==1&&transport.sent[0].Id==17&&transport.sent[0].IsWeaponDrawn);
 tick();assert(transport.attempts==2);
 actor.actorState.drawn=false;tick();assert(!state.IsWeaponDrawn&&transport.sent.size()==2&&!transport.sent.back().IsWeaponDrawn);
 TESForm::native=nullptr;tick();assert(transport.attempts==3);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"weapon.cpp";src.write_text(code)
    exe=Path(d)/"weapon"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS weapon poll: missing/deleted/loading native actor, offline, failed-send retry, unchanged-state suppression and 500ms cadence")


# Production health display calculation and sender. Invalid native state
# is not a zero health sample; rebind/new recipients must get a fresh value.
overlay=(root/"Services/Generic/OverlayService.cpp").read_text()
health=function(overlay,"std::optional<float> CalculateHealthPercentage(")
poll=function(overlay,"void OverlayService::RunPlayerHealthUpdates(")
code=r"""
#include <cassert>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <optional>
#include <vector>
#include <cstdint>
#include <limits>
using namespace std::chrono_literals;
struct TestClock{
 using time_point=std::chrono::steady_clock::time_point;
 static inline time_point time=time_point{}+1s;
 static time_point now(){return time;}
};
enum class ActorValueInfo { kHealth };
struct Actor {
 bool deleted{},loading{};
 float base=100.f,health=50.f;
 struct {float temporaryModifier{};} healthModifiers;
 bool IsDeleted(){return deleted;}bool IsStillLoading(){return loading;}
 float GetActorPermanentValue(ActorValueInfo){return base;}
 float GetActorValue(ActorValueInfo){return health;}
};
struct PlayerCharacter:Actor{
 static inline PlayerCharacter* current{};
 static PlayerCharacter* Get(){return current;}
};
struct Party {
 bool inParty=true;
 std::vector<uint32_t> members{1,2};
 bool IsInParty()const{return inParty;}
 const auto& GetPartyMembers()const{return members;}
};
struct World {Party party;bool loading{};const Party& GetPartyService(){return party;}bool IsLoadingSave(){return loading;}};
struct RequestPlayerHealthUpdate {float Percentage{};};
struct Transport {
 bool online=true,ok=true;unsigned attempts{};
 std::vector<float> sent;
 bool IsConnected(){return online;}
 bool Send(RequestPlayerHealthUpdate p){++attempts;if(!ok)return false;sent.push_back(p.Percentage);return true;}
};
struct OverlayService {
 World m_world;Transport m_transport;
 std::optional<float> m_reportedHealth;
 std::vector<uint32_t> m_healthParty;
 void RunPlayerHealthUpdates() noexcept;
};
""" + health + poll.replace("std::chrono::steady_clock","TestClock") + r"""
int main(){
 OverlayService s;auto& transport=s.m_transport;auto& party=s.m_world.party;
 auto tick=[&]{TestClock::time+=500ms;s.RunPlayerHealthUpdates();};
 assert(!CalculateHealthPercentage(nullptr));tick();assert(!transport.attempts);
 PlayerCharacter player;PlayerCharacter::current=&player;
 assert(CalculateHealthPercentage(&player)==50.f);
 player.healthModifiers.temporaryModifier=-100.f;tick();assert(!transport.attempts);
 player.healthModifiers.temporaryModifier=-110.f;assert(!CalculateHealthPercentage(&player));
 player.healthModifiers.temporaryModifier=0.f;
 player.health=std::numeric_limits<float>::quiet_NaN();assert(!CalculateHealthPercentage(&player));
 player.health=std::numeric_limits<float>::infinity();assert(!CalculateHealthPercentage(&player));
 player.health=150.f;assert(CalculateHealthPercentage(&player)==100.f);
 player.health=-10.f;assert(CalculateHealthPercentage(&player)==0.f);
 player.health=50.f;player.loading=true;tick();assert(!transport.attempts);
 player.loading=false;player.deleted=true;tick();assert(!transport.attempts);
 player.deleted=false;transport.ok=false;tick();assert(transport.attempts==1&&!s.m_reportedHealth);
 transport.ok=true;tick();assert(s.m_reportedHealth==50.f&&transport.sent.size()==1);
 tick();assert(transport.attempts==2);
 party.members={1,3};tick();assert(transport.sent.size()==2&&s.m_healthParty==party.members);
 party.members={1};tick();assert(!s.m_reportedHealth);
 party.members={1,3};tick();assert(transport.sent.size()==3);
 transport.online=false;tick();assert(!s.m_reportedHealth);
 transport.online=true;tick();assert(transport.sent.size()==4);
 s.m_world.loading=true;tick();assert(!s.m_reportedHealth);
 s.m_world.loading=false;tick();assert(transport.sent.size()==5);
 player.health=0.f;tick();assert(transport.sent.back()==0.f&&transport.sent.size()==6);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"health.cpp";src.write_text(code)
    exe=Path(d)/"health"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
for sig in ("OnDisconnectedEvent","OnPartyJoinedEvent","OnPartyLeftEvent"):
    reset=function(overlay,"void OverlayService::"+sig+"(")
    assert "m_reportedHealth.reset();" in reset and "m_healthParty.clear();" in reset
loaded=function(overlay,"void OverlayService::OnWaitingFor3DRemoved(")
assert "if (percentage) pArguments->SetDouble" in loaded and 'ExecuteAsync("setPlayer3dLoaded"' in loaded
received=function(overlay,"void OverlayService::OnNotifyPlayerHealthUpdate(")
assert "std::isfinite(acMessage.Percentage)" in received and "std::clamp" in received
relay=(root.parent/"server/Services/OverlayService.cpp").read_text()
relay=function(relay,"void OverlayService::OnPlayerHealthUpdate(")
assert relay.index("std::isfinite") < relay.index("SendToParty")
assert "std::clamp" in relay
ui=(root.parent/"skyrim_ui/src/app/services/client.service.ts").read_text()
assert "onSetPlayer3dLoaded(playerId: number, health?: number)" in ui
print("PASS health HUD: invalid native data, finite display range, failed send, same-value new recipients and rebind; structural UI/relay checks")


# QA-01 E: transfer the complete existing deferred spawn snapshot, retaining
# identity/appearance and dropping only the previous owner's action chain.
handoff=function(character,"static void ApplyHandoffToSpawn(")
code=r"""
#include <cassert>
#include <cstdint>
#include <optional>
#include <vector>
struct CharacterSpawnRequest{
 uint32_t ServerId{},FormId{},BaseId{},OwnershipEpoch{},FactionsContent{},InitialActorValues{},
 InventoryContent{},LeveledNpcPickId{},LeveledGeneration{},CellId{},WorldSpaceId{},Position{};
 bool IsDead{},IsWeaponDrawn{};
 std::vector<int> ActionsToReplay;
};
struct NotifyOwnershipTransfer{
 uint32_t OwnershipEpoch{},FactionsContent{},LeveledNpcPickId{},LeveledGeneration{};
 struct {uint32_t InitialActorValues{},InitialInventory{};bool IsDead{},IsWeaponDrawn{};} CurrentActorData;
 struct Location {uint32_t CellId{},WorldSpaceId{},Position{};};
 std::optional<Location> FinalPosition;
};
""" + handoff + r"""
int main(){
 CharacterSpawnRequest spawn;
 spawn.ServerId=1;spawn.FormId=2;spawn.BaseId=3;spawn.OwnershipEpoch=4;
 spawn.CellId=5;spawn.WorldSpaceId=6;spawn.Position=7;spawn.ActionsToReplay={8,9};
 NotifyOwnershipTransfer grant;
 grant.OwnershipEpoch=5;grant.FactionsContent=10;grant.CurrentActorData={11,12,true,true};
 grant.LeveledNpcPickId=13;grant.LeveledGeneration=14;
 grant.FinalPosition=NotifyOwnershipTransfer::Location{15,16,17};
 ApplyHandoffToSpawn(spawn,grant);
 assert(spawn.ServerId==1&&spawn.FormId==2&&spawn.BaseId==3);
 assert(spawn.OwnershipEpoch==5&&spawn.FactionsContent==10&&spawn.InitialActorValues==11&&spawn.InventoryContent==12);
 assert(spawn.IsDead&&spawn.IsWeaponDrawn&&spawn.LeveledNpcPickId==13&&spawn.LeveledGeneration==14);
 assert(spawn.CellId==15&&spawn.WorldSpaceId==16&&spawn.Position==17&&spawn.ActionsToReplay.empty());
 grant.OwnershipEpoch=6;grant.CurrentActorData={18,19,false,false};grant.FinalPosition.reset();
 spawn.ActionsToReplay={20};ApplyHandoffToSpawn(spawn,grant);
 assert(spawn.OwnershipEpoch==6&&!spawn.IsDead&&!spawn.IsWeaponDrawn&&spawn.InventoryContent==19);
 assert(spawn.CellId==15&&spawn.WorldSpaceId==16&&spawn.Position==17&&spawn.ActionsToReplay.empty());
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"handoff.cpp";src.write_text(code)
    exe=Path(d)/"handoff"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
spawn=function(character,"void CharacterService::OnCharacterSpawn(")
assert spawn.index("acMessage.OwnershipEpoch<remote->OwnershipEpoch") < spawn.index("ReplicaCell(")
assert spawn.index("acMessage.OwnershipEpoch<pending->second.Request.OwnershipEpoch") < spawn.index("m_pendingCellSpawns.erase(")
assert spawn.index("acMessage.OwnershipEpoch<grant->second.Message.OwnershipEpoch") < spawn.index("ReplicaCell(")
assert "acMessage.OwnershipEpoch>grant->second.Message.OwnershipEpoch) m_pendingOwnershipGrants.erase(grant)" in spawn
transfer=function(character,"void CharacterService::OnOwnershipTransfer(")
assert transfer.index("acMessage.OwnershipEpoch<pending->second.Request.OwnershipEpoch") < transfer.index("m_pendingOwnershipGrants.erase(")
assert transfer.index("ApplyHandoffToSpawn(pending->second.Request,acMessage)") < transfer.index("const bool isLocalOwner")
assert transfer.count("ApplyHandoffToSpawn(waiting->SpawnRequest,acMessage)")==2
assert "awaiting3D&&acMessage.FinalPosition" in transfer
print("PASS deferred NPC handoff snapshot; structural stale-epoch admission gates")


# QA-01 E: actual absolute actor value and death-state publishers. The cache
# represents the last accepted transmission, not a failed send or assignment-
# time native sample. Native APIs/transport are modeled, not Skyrim runtime.
actor_values=(root/"Services/Generic/ActorValueService.cpp").read_text()
baseline=function(character,"void RememberServerActorValues(")
broadcast=function(actor_values,"void ActorValueService::BroadcastActorValues(")
death=function(actor_values,"void ActorValueService::RunDeathStateUpdates(")
code=r"""
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <type_traits>
#include <vector>
using namespace std::chrono_literals;
struct TestClock{
 using time_point=std::chrono::steady_clock::time_point;
 static inline time_point time=time_point{}+1s;
 static time_point now(){return time;}
};
struct ActorValueInfo {enum {kHealth=0,kDragonSouls=1,kActorValueCount=3};};
struct ActorValues{
 std::map<uint32_t,float> ActorValuesList,ActorMaxValuesList;
};
struct ActorValuesComponent{ActorValues CurrentActorValues;};
struct FormIdComponent{uint32_t Id=10;};
struct LocalComponent{uint32_t Id=17,OwnershipEpoch=4;bool IsDead{};};
struct Extension{
 bool player{},remote{};
 bool IsPlayer(){return player;}bool IsRemote(){return remote;}
};
struct Cell{bool IsAttached(){return true;}};
struct Changes{bool entries=true;};
struct Actor{
 uint32_t formID=10;bool dead{},deleted{},loading{},temporary{},commanded{};
 float v[3]{100,1,20},maxv[3]{100,1,20};
 Extension extension;Cell cell;Changes changes;
 Extension* GetExtension(){return &extension;}
 bool IsDeleted(){return deleted;}bool IsStillLoading(){return loading;}
 bool IsDead(){return dead;}bool IsTemporary(){return temporary;}
 bool IsCommandedActor(){return commanded;}
 Cell* GetParentCellEx(){return &cell;}Changes* GetContainerChanges(){return &changes;}
 int GetActorInventory(){return 42;}
 float GetActorValue(int i){return v[i];}
 float GetActorPermanentValue(int i){return maxv[i];}
};
struct TESForm{static inline Actor* native{};static Actor* GetById(uint32_t){return native;}};
template<class T>T* Cast(Actor* a){return a;}
struct RequestActorValueChanges{uint32_t Id{},OwnershipEpoch{};std::map<uint32_t,float> Values;};
struct RequestActorMaxValueChanges:RequestActorValueChanges{};
struct RequestDeathStateChange{uint32_t Id{},OwnershipEpoch{};bool IsDead{};};
struct RequestInventorySnapshot{uint32_t ServerId{},OwnershipEpoch{};bool HasNativeInventory{};int CurrentInventory{};};
struct Transport{
 bool online=true,valuesOK=true,maxOK=true,deathOK=true;
 unsigned valueAttempts{},maxAttempts{},deathAttempts{},stocks{};
 std::vector<RequestActorValueChanges> sent;
 std::vector<RequestActorMaxValueChanges> sentMax;
 std::vector<RequestDeathStateChange> sentDeath;
 bool IsConnected(){return online;}
 bool Send(RequestActorValueChanges r){++valueAttempts;if(!valuesOK)return false;sent.push_back(r);return true;}
 bool Send(RequestActorMaxValueChanges r){++maxAttempts;if(!maxOK)return false;sentMax.push_back(r);return true;}
 bool Send(RequestDeathStateChange r){++deathAttempts;if(!deathOK)return false;sentDeath.push_back(r);return true;}
 bool Send(RequestInventorySnapshot r){assert(r.ServerId==17&&r.OwnershipEpoch==4&&r.HasNativeInventory&&r.CurrentInventory==42);++stocks;return true;}
};
namespace spdlog{template<class... Ts>void info(const char*,Ts...){}}
namespace PendingInventorySave{
 static bool pending{};static unsigned erased{};
 bool Has(uint32_t){return pending;}
 void Erase(uint32_t){pending=false;++erased;}
}
struct World{
 FormIdComponent form;LocalComponent local;ActorValuesComponent values;
 struct View{
  World* world;std::vector<int> entities{0};
  auto begin(){return entities.begin();}auto end(){return entities.end();}
  template<class T>T& get(int){
   if constexpr(std::is_same_v<T,FormIdComponent>)return world->form;
   else if constexpr(std::is_same_v<T,LocalComponent>)return world->local;
   else return world->values;
  }
 };
 template<class... Ts>View view(){return View{this};}
};
struct ActorValueService{World m_world;Transport m_transport;
 void BroadcastActorValues() noexcept;void RunDeathStateUpdates() noexcept;};
""" + baseline + broadcast + death.replace("std::chrono::steady_clock","TestClock") + r"""
int main(){
 ActorValueService s;auto& t=s.m_transport;auto& component=s.m_world.values;
 auto& cache=component.CurrentActorValues;
 auto& local=s.m_world.local;
 Actor actor;TESForm::native=&actor;
 cache.ActorValuesList={{0,100},{1,1},{2,20}};
 cache.ActorMaxValuesList=cache.ActorValuesList;
 // Server knew older values at assignment; other locally sampled values remain.
 ActorValues earlier;earlier.ActorValuesList={{0,80}};earlier.ActorMaxValuesList={{0,90}};
 RememberServerActorValues(component,earlier);
 assert(cache.ActorValuesList.at(0)==80&&cache.ActorValuesList.at(2)==20);
 actor.deleted=true;s.BroadcastActorValues();actor.deleted=false;
 actor.loading=true;s.BroadcastActorValues();actor.loading=false;
 actor.extension.remote=true;s.BroadcastActorValues();actor.extension.remote=false;
 assert(!t.valueAttempts&&!t.maxAttempts);
 t.valuesOK=false;s.BroadcastActorValues();
 assert(cache.ActorValuesList.at(0)==80&&cache.ActorMaxValuesList.at(0)==100);
 assert(t.valueAttempts==1&&t.maxAttempts==1);
 // Retry a fresh sample, not the previously rejected value.
 actor.v[0]=95;actor.maxv[0]=110;t.valuesOK=true;t.maxOK=false;
 s.BroadcastActorValues();
 assert(cache.ActorValuesList.at(0)==95&&cache.ActorMaxValuesList.at(0)==100);
 assert(t.sent.back().Values.at(0)==95&&t.sent.back().OwnershipEpoch==4);
 t.maxOK=true;s.BroadcastActorValues();
 assert(cache.ActorMaxValuesList.at(0)==110&&t.sentMax.back().Values.at(0)==110);
 unsigned a=t.valueAttempts,b=t.maxAttempts;
 actor.v[2]=std::numeric_limits<float>::quiet_NaN();
 actor.maxv[2]=std::numeric_limits<float>::infinity();
 actor.extension.player=true;actor.v[1]=5;actor.maxv[1]=5;
 s.BroadcastActorValues();assert(t.valueAttempts==a&&t.maxAttempts==b);
 actor.extension.player=false;actor.v[1]=1;actor.maxv[1]=1;
 auto tick=[&]{TestClock::time+=250ms;s.RunDeathStateUpdates();};
 actor.dead=true;actor.loading=true;tick();actor.loading=false;
 assert(t.deathAttempts==0&&!local.IsDead);
 t.deathOK=false;tick();assert(!local.IsDead&&t.deathAttempts==1&&!t.stocks);
 s.RunDeathStateUpdates();assert(t.deathAttempts==1);
 t.deathOK=true;tick();assert(local.IsDead&&t.sentDeath.back().IsDead&&t.stocks==1);
 tick();assert(t.deathAttempts==2&&t.stocks==1);
 actor.dead=false;PendingInventorySave::pending=true;t.deathOK=false;tick();
 assert(local.IsDead&&PendingInventorySave::erased==1&&!PendingInventorySave::pending);
 t.deathOK=true;tick();assert(!local.IsDead&&!t.sentDeath.back().IsDead&&t.stocks==1);
 TESForm::native=nullptr;tick();
 assert(t.deathAttempts==4);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"actor_values.cpp";src.write_text(code)
    exe=Path(d)/"actor_values"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
assert "RememberServerActorValues(*values,acMessage.AllActorValues)" in function(character,"void CharacterService::OnAssignCharacter(")
assert "RememberServerActorValues(*values,grant.CurrentActorData.InitialActorValues)" in function(character,"bool CharacterService::TryAdoptOwnership(")
assert "pWaitingFor3D->SpawnRequest=acMessage;" in function(character,"void CharacterService::OnCharacterSpawn(")
print("PASS actor values and life publication: assignment baseline, fresh retry, independent max/current acceptance, invalid samples, native readiness, death stock and resurrection evidence")


# QA-01 E: deferred replica life and max values, executing actual receive
# handlers and native-ready consumer. One latest epoch-scoped life sample,
# no retry of a native operation after it has actually been attempted.
remote_values=(root/"Services/Generic/ActorValueService.cpp").read_text()
pending_max=function(character,"void CharacterService::UpdatePendingActorMaxValues(")
pending_current=function(character,"void CharacterService::UpdatePendingActorValues(")
pending_death=function(character,"void CharacterService::UpdatePendingDeathState(")
apply_death=function(character,"void CharacterService::ApplyPendingReplicaDeath(")
receive_current=function(remote_values,"void ActorValueService::OnActorValueChanges(")
receive_max=function(remote_values,"void ActorValueService::OnActorMaxValueChanges(")
receive_death=function(remote_values,"void ActorValueService::OnDeathStateChange(")
code=r"""
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <type_traits>
#include <vector>
namespace entt{using entity=int;}
struct ActorValueInfo {enum{kHealth=0,kDragonSouls=1,kStamina=2,kMagicka=3,kActorValueCount=4};};
struct ActorValueOwner{enum class ForceMode{DAMAGE,PERMANENT};};
struct ActorExtension{
 enum class ReconciliationStage{None,WaitingForDisable,WaitingFor3D};
 ReconciliationStage Reconciliation=ReconciliationStage::None;
 bool remote=true,player{};
 bool IsRemote(){return remote;}bool IsPlayer(){return player;}
};
struct Actor{
 uint32_t formID=10;bool dead{},deleted{},disabled{},loading{},node=true,reject{};
 unsigned kills{},restores{},forces{},sets{};
 float current{},maximum{};
 ActorExtension ext;
 bool IsDeleted(){return deleted;}bool IsDisabled(){return disabled;}bool IsStillLoading(){return loading;}
 bool GetNiNode(){return node;}ActorExtension* GetExtension(){return &ext;}
 bool IsDead(){return dead;}
 void Kill(){++kills;if(!reject)dead=true;}
 void RestoreRemoteLife(){++restores;if(!reject)dead=false;}
 void ForceActorValue(ActorValueOwner::ForceMode mode,uint32_t,float val){++forces;if(mode==ActorValueOwner::ForceMode::DAMAGE)current=val;else maximum=val;}
 void SetActorValue(uint32_t,float){++sets;}
};
struct TESForm{static inline Actor* native{};static Actor* GetById(uint32_t){return native;}};
template<class T>T* Cast(Actor* a){return a;}
struct ActorValues{std::map<uint32_t,float> ActorValuesList,ActorMaxValuesList;};
struct CharacterSpawnRequest{
 uint32_t OwnershipEpoch=4;bool IsDead{},IsPlayer{};ActorValues InitialActorValues;
 std::vector<int> ActionsToReplay;
};
struct WaitingFor3D{CharacterSpawnRequest SpawnRequest;};
struct FormIdComponent{uint32_t Id=10;};
struct LocalComponent{};
struct RemoteComponent{
 uint32_t OwnershipEpoch=4;
 std::optional<float> LastHealth;
 struct DeferredDeath{uint32_t Epoch{};bool IsDead{};};
 std::optional<DeferredDeath> PendingDeath;
};
struct RemoteAnimationComponent{
 std::vector<int> TimePoints{1};unsigned ReplayCount=1;bool ResetAnimationGraphForReplay=true;
};
struct NotifyActorValueChanges{uint32_t Id=17,OwnershipEpoch=4;std::map<uint32_t,float> Values;};
struct NotifyActorMaxValueChanges:NotifyActorValueChanges{};
struct NotifyDeathStateChange{uint32_t Id=17,OwnershipEpoch=4;bool IsDead{};};
namespace Utils{static bool entity=true;std::optional<int> FindEntityByServerId(uint32_t id){if(entity&&id==17)return 0;return {};}}
namespace PendingInventorySave{static unsigned erased{};void Erase(uint32_t){++erased;}}
struct ObjectService{unsigned restored{};void RestorePendingCorpse(Actor*){++restored;}};
struct CharacterService;
struct World{
 bool waiting{},local{},remotePresent=true,formPresent=true;
 RemoteComponent remote;FormIdComponent form;WaitingFor3D wait;RemoteAnimationComponent animation;
 ObjectService objects;CharacterService* character{};
 template<class T>T* try_get(int){
  if constexpr(std::is_same_v<T,RemoteComponent>)return remotePresent?&remote:nullptr;
  else if constexpr(std::is_same_v<T,FormIdComponent>)return formPresent?&form:nullptr;
  else if constexpr(std::is_same_v<T,WaitingFor3D>)return waiting?&wait:nullptr;
  else return &animation;
 }
 template<class T>bool any_of(int){if constexpr(std::is_same_v<T,LocalComponent>)return local;else return waiting;}
 World& ctx(){return *this;}
 template<class T>T& at(){return objects;}
 CharacterService& GetCharacterService(){return *character;}
};
struct CharacterService{
 World& m_world;
 struct PendingCellSpawn{CharacterSpawnRequest Request;};
 std::map<uint32_t,PendingCellSpawn> m_pendingCellSpawns;
 std::map<uint32_t,int> m_pendingLeveledConforms;
 explicit CharacterService(World& w):m_world(w){w.character=this;}
 void UpdatePendingActorValues(const NotifyActorValueChanges&) noexcept;
 void UpdatePendingActorMaxValues(const NotifyActorMaxValueChanges&) noexcept;
 void UpdatePendingDeathState(const NotifyDeathStateChange&) noexcept;
 void ApplyPendingReplicaDeath(entt::entity,Actor*) noexcept;
};
struct ActorValueService{World& m_world;
 void OnActorValueChanges(const NotifyActorValueChanges&)const noexcept;
 void OnActorMaxValueChanges(const NotifyActorMaxValueChanges&)const noexcept;
 void OnDeathStateChange(const NotifyDeathStateChange&)const noexcept;
};
""" + pending_max + pending_current + pending_death + apply_death + receive_current + receive_max + receive_death + r"""
int main(){
 World world;CharacterService character(world);ActorValueService service{world};
 Actor actor;TESForm::native=&actor;
 NotifyActorMaxValueChanges maximum;maximum.Values={{0,120},{1,3},{99,8},{2,std::numeric_limits<float>::infinity()}};
 NotifyActorValueChanges current;current.Values={{0,50},{1,4},{99,9}};
 NotifyDeathStateChange life;life.IsDead=true;
 auto& deferred=character.m_pendingCellSpawns[17].Request;
 Utils::entity=false;
 service.OnActorMaxValueChanges(maximum);service.OnActorValueChanges(current);service.OnDeathStateChange(life);
 assert(deferred.InitialActorValues.ActorMaxValuesList.size()==1&&deferred.InitialActorValues.ActorMaxValuesList.at(0)==120);
 assert(deferred.InitialActorValues.ActorValuesList.size()==1&&deferred.InitialActorValues.ActorValuesList.at(0)==50&&deferred.IsDead);
 maximum.OwnershipEpoch=3;maximum.Values[0]=200;service.OnActorMaxValueChanges(maximum);
 assert(deferred.InitialActorValues.ActorMaxValuesList.at(0)==120);
 Utils::entity=true;character.m_pendingCellSpawns.clear();world.waiting=true;
 maximum.OwnershipEpoch=4;service.OnActorMaxValueChanges(maximum);service.OnActorValueChanges(current);service.OnDeathStateChange(life);
 assert(world.wait.SpawnRequest.InitialActorValues.ActorMaxValuesList.at(0)==200);
 assert(world.wait.SpawnRequest.InitialActorValues.ActorValuesList.at(0)==50&&world.wait.SpawnRequest.IsDead);
 assert(!actor.forces&&!actor.kills&&!world.remote.PendingDeath);
 world.waiting=false;maximum.OwnershipEpoch=5;service.OnActorMaxValueChanges(maximum);
 assert(world.remote.OwnershipEpoch==4&&!actor.forces);
 maximum.OwnershipEpoch=4;service.OnActorMaxValueChanges(maximum);
 assert(actor.forces==1&&actor.maximum==200);
 actor.node=false;service.OnDeathStateChange(life);
 assert(world.remote.PendingDeath&&world.remote.PendingDeath->IsDead&&!actor.kills);
 actor.node=true;actor.loading=true;character.ApplyPendingReplicaDeath(0,&actor);
 assert(world.remote.PendingDeath&&!actor.kills);
 actor.loading=false;character.m_pendingLeveledConforms[10]=1;character.ApplyPendingReplicaDeath(0,&actor);
 assert(world.remote.PendingDeath&&!actor.kills);
 character.m_pendingLeveledConforms.clear();character.ApplyPendingReplicaDeath(0,&actor);
 assert(actor.dead&&actor.kills==1&&world.objects.restored==1&&!world.remote.PendingDeath);
 character.ApplyPendingReplicaDeath(0,&actor);assert(actor.kills==1);
 actor.node=false;life.IsDead=false;service.OnDeathStateChange(life);
 actor.node=true;character.ApplyPendingReplicaDeath(0,&actor);
 assert(!actor.dead&&actor.restores==1&&PendingInventorySave::erased==1&&actor.current==50);
 actor.node=false;life.IsDead=true;service.OnDeathStateChange(life);
 life.IsDead=false;service.OnDeathStateChange(life);
 actor.node=true;character.ApplyPendingReplicaDeath(0,&actor);assert(actor.kills==1&&!world.remote.PendingDeath);
 actor.node=false;life.IsDead=true;service.OnDeathStateChange(life);
 world.remote.OwnershipEpoch=5;actor.node=true;character.ApplyPendingReplicaDeath(0,&actor);
 assert(actor.kills==1&&!world.remote.PendingDeath);
 life.OwnershipEpoch=5;actor.reject=true;service.OnDeathStateChange(life);
 assert(actor.kills==2&&!actor.dead&&!world.remote.PendingDeath);
 character.ApplyPendingReplicaDeath(0,&actor);assert(actor.kills==2);
 actor.reject=false;actor.ext.player=true;service.OnDeathStateChange(life);assert(actor.kills==2&&!world.remote.PendingDeath);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"replica_life.cpp";src.write_text(code)
    exe=Path(d)/"replica_life"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
assert "if (replica.PendingDeath)\n        {\n            ApplyPendingReplicaDeath(entity,pActor);" in function(character,"void CharacterService::RunRemoteUpdates(")
assert character.count("PendingDeath.reset();")>=5
print("PASS deferred replica life/max values: cell/3D readiness, exact epoch, invalid samples, latest transition, native rejection without repeated mutation")


# QA-01 E: real remote cast/interrupt handlers. A missing native actor or
# caster is not a valid native entry; stale equipped magic is not the event.
magic=(root/"Services/Generic/MagicService.cpp").read_text()
cast_ready=function(magic,"bool ReadyRemoteCaster(")
cast_spell=function(magic,"void MagicService::OnNotifySpellCast(")
interrupt=function(magic,"void MagicService::OnNotifyInterruptCast(")
code=r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iterator>
#include <optional>
#include <type_traits>
#include <vector>
namespace spdlog{template<class... Ts>void warn(const char*,Ts...){}template<class... Ts>void debug(const char*,Ts...){}template<class... Ts>void error(const char*,Ts...){}}
namespace MagicSystem{enum CastingSource{LEFT_HAND,RIGHT_HAND,VOICE,OTHER};}
struct TESForm{
 virtual ~TESForm()=default;
 uint32_t formID{};
 static inline TESForm* actor{},*spell{},*target{};
 static TESForm* GetById(uint32_t id){return id==10?actor:id==20?spell:id==30?target:nullptr;}
};
template<class T> T* Cast(const TESForm* a){return dynamic_cast<T*>(const_cast<TESForm*>(a));}
struct TESObjectREFR:TESForm{};
struct MagicItem:TESForm{bool summon{};bool HasSummonEffect(){return summon;}};
struct MagicCaster{
 unsigned casts{},interrupts{},dualWrites{};bool dual{};
 MagicItem* spell{};TESObjectREFR* target{};
 void SetDualCasting(bool value){++dualWrites;dual=value;}
 void CastSpellImmediate(MagicItem* item,bool,TESObjectREFR* ref,float,bool,float){++casts;spell=item;target=ref;}
 void InterruptCast(){++interrupts;}
};
struct ActorExtension{enum class ReconciliationStage{None,WaitingForDisable,WaitingFor3D};
 ReconciliationStage Reconciliation=ReconciliationStage::None;
 bool remote=true;bool IsRemote(){return remote;}
};
struct Actor:TESObjectREFR{
 bool deleted{},disabled{},loading{},node=true,dead{},extension=true;
 unsigned generates{};
 ActorExtension ext;
 MagicCaster* casters[4]{};
 MagicItem* magicItems[4]{};
 bool IsDeleted(){return deleted;}bool IsDisabled(){return disabled;}bool IsStillLoading(){return loading;}
 bool GetNiNode(){return node;}bool IsDead(){return dead;}
 ActorExtension* GetExtension(){return extension?&ext:nullptr;}
 void GenerateMagicCasters(){++generates;}
 MagicCaster* GetMagicCaster(MagicSystem::CastingSource source){return casters[source];}
};
struct FormIdComponent{uint32_t Id=10;};
struct RemoteComponent{uint32_t Id=1;};
struct LocalComponent{};
struct WaitingFor3D{};
struct GameId{uint32_t ModId{},BaseId{};};
struct NotifySpellCast{uint32_t CasterId=1,CastingSource=1,DesiredTarget=0;bool IsDualCasting=true;GameId SpellFormId{1,20};};
struct NotifyInterruptCast{uint32_t CasterId=1,CastingSource=1;};
struct ScopedSpellCastOverride{ScopedSpellCastOverride(){}~ScopedSpellCastOverride(){}};
namespace Utils{std::optional<uint32_t> GetServerId(int e){return e==0?1u:2u;}}
struct World{
 bool waiting{},local{};
 FormIdComponent forms[2]{{10},{30}};RemoteComponent remote;
 struct Mods{uint32_t GetGameId(GameId id){return id.BaseId;}} mods;
 Mods& GetModSystem(){return mods;}
 struct View{
  World* world;std::vector<int> entities;
  auto begin()const{return entities.begin();}auto end()const{return entities.end();}
  template<class T>T& get(int e)const{if constexpr(std::is_same_v<T,RemoteComponent>)return world->remote;else return world->forms[e];}
 };
 template<class... Ts>View view(){return View{this,sizeof...(Ts)==2?std::vector<int>{0}:std::vector<int>{0,1}};}
 template<class... Ts>bool any_of(int){return waiting||local;}
};
struct MagicService{World& m_world;
 void OnNotifySpellCast(const NotifySpellCast&) const noexcept;
 void OnNotifyInterruptCast(const NotifyInterruptCast&) const noexcept;};
""" + cast_ready + cast_spell + interrupt + r"""
int main(){
 World world;MagicService service{world};NotifySpellCast cast;NotifyInterruptCast stop;
 Actor actor;MagicCaster right,left;MagicItem actual,stale;
 TESObjectREFR target;TESForm::spell=&actual;TESForm::target=&target;
 auto both=[&]{service.OnNotifySpellCast(cast);service.OnNotifyInterruptCast(stop);};
 both();assert(!right.casts&&!right.interrupts);
 TESForm::actor=&actor;actor.casters[1]=&right;actor.magicItems[1]=&stale;
 cast.CastingSource=stop.CastingSource=4;both();assert(!actor.generates);
 cast.CastingSource=stop.CastingSource=1;
 actor.loading=true;both();actor.loading=false;
 actor.deleted=true;both();actor.deleted=false;
 actor.disabled=true;both();actor.disabled=false;
 actor.node=false;both();actor.node=true;
 actor.dead=true;both();actor.dead=false;
 actor.extension=false;both();actor.extension=true;
 actor.ext.remote=false;both();actor.ext.remote=true;
 actor.ext.Reconciliation=ActorExtension::ReconciliationStage::WaitingForDisable;both();
 actor.ext.Reconciliation=ActorExtension::ReconciliationStage::None;
 world.waiting=true;both();world.waiting=false;
 world.local=true;both();world.local=false;
 assert(!actor.generates&&!right.casts&&!right.interrupts);
 cast.DesiredTarget=2;both();
 assert(right.casts==1&&right.interrupts==1&&right.spell==&actual&&right.target==&target);
 actor.casters[0]=&left;both();assert(left.dualWrites==1&&left.dual&&right.casts==2);
 actual.summon=true;service.OnNotifySpellCast(cast);assert(right.casts==2&&left.dualWrites==1);
 actual.summon=false;cast.SpellFormId.BaseId=999;service.OnNotifySpellCast(cast);assert(right.casts==2);
 cast.SpellFormId.BaseId=20;actor.casters[1]=nullptr;both();assert(right.casts==2&&right.interrupts==2);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"remote_cast.cpp";src.write_text(code)
    exe=Path(d)/"remote_cast"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
assert "if (!pActor || pActor->IsDeleted()) return;" in function(magic,"void MagicService::OnNotifyAddTarget(")
assert "if (!data.pEffectItem) return;" in function(magic,"void MagicService::UpdateRevealOtherPlayersEffect(")
print("PASS remote magic: actual cast/interrupt entry, missing or rebuilding native actors, invalid source, missing left/source caster, transmitted spell identity and no remote summon")


# QA-01 E: native handoff snapshot must wait for the template rebuild.
# Execute the actual data and faction reconciliation methods, with native
# mutation counters; ensure no old-template writes while WaitingFor3D exists.
reconcile=function(character,"void CharacterService::ReconcileActorData(")
faction=function(character,"void CharacterService::ApplyFactionSnapshot(")
code=r"""
#include <cassert>
#include <cstdint>
#include <map>
#include <type_traits>
#include <vector>
namespace entt{using entity=int;}
namespace spdlog{template<class... Ts>void info(const char*,Ts...){}}
struct ActorValues{int health{};};
struct Inventory{std::vector<int> Entries;int CurrentMagicEquipment{};};
struct Factions{int rank{};};
struct ActorData{ActorValues InitialActorValues;Inventory InitialInventory;bool IsDead{},IsWeaponDrawn{};};
struct CharacterSpawnRequest{
 ActorValues InitialActorValues;Inventory InventoryContent;Factions FactionsContent;
 bool IsDead{},IsWeaponDrawn{},IsPlayer{};uint32_t OwnershipEpoch{};
};
struct WaitingFor3D{CharacterSpawnRequest SpawnRequest;std::vector<int> PendingEquipmentChanges,PendingDrops;};
struct CacheComponent{Factions FactionsContent;};
struct Extension{bool player{},remote=true;bool IsPlayer(){return player;}bool IsRemote(){return remote;}};
struct Actor{
 uint32_t formID=10;bool dead{},deleted{},temporary{},node=true;bool retire=false;
 unsigned values{},inventory{},kills{},restores{},factions{},draws{};
 Extension ext;ActorValues lastValues;Inventory stock;Factions lastFactions;
 struct State{bool drawn{};bool IsWeaponDrawn(){return drawn;}} actorState;
 bool IsDeleted(){return deleted;}bool IsTemporary(){return temporary;}bool IsDead(){return dead;}
 bool GetNiNode(){return node;}Extension* GetExtension(){return &ext;}
 void SetActorValues(ActorValues x){++values;lastValues=x;}
 Inventory GetActorInventory(){return stock;}
 void SetActorInventory(Inventory x){++inventory;stock=x;if(retire)deleted=true;}
 void Kill(){++kills;dead=true;}void RestoreRemoteLife(){++restores;dead=false;}
 void SetFactions(Factions x){++factions;lastFactions=x;}
 void SetWeaponDrawnEx(bool x){++draws;actorState.drawn=x;}
};
namespace PendingInventorySave{bool Has(uint32_t){return false;}}
struct ObjectService{unsigned corpse{};void RestorePendingCorpse(Actor*){++corpse;}
 void ApplySharedCorpseInventory(Actor*,const Inventory&){++corpse;}};
struct World{
 bool waiting=true;WaitingFor3D wait;CacheComponent cache;ObjectService objects;
 bool valid(int){return true;}bool IsWorldResetPending(){return false;}
 template<class T>T* try_get(int){if constexpr(std::is_same_v<T,WaitingFor3D>)return waiting?&wait:nullptr;else return &cache;}
 World& ctx(){return *this;}template<class T>T& at(){return objects;}
};
struct TESForm{static inline Actor* ref{};static Actor* GetById(unsigned){return ref;}};
struct DrawData{bool drawn{};};
struct CharacterService{
 World& m_world;std::map<uint32_t,DrawData> m_weaponDrawUpdates;
 void ReconcileActorData(entt::entity,Actor*,uint32_t,const ActorData&,bool,bool) noexcept;
 void ApplyFactionSnapshot(entt::entity,Actor*,const Factions&) const noexcept;
};
""" + reconcile + faction + r"""
int main(){
 World world;CharacterService service{world,{}};Actor actor;TESForm::ref=&actor;
 ActorData snapshot{{42},{{1,2},3},true,true};
 world.wait.PendingEquipmentChanges={99};
 service.ApplyFactionSnapshot(0,&actor,{4});
 service.ReconcileActorData(0,&actor,5,snapshot,true,false);
 const auto& queued=world.wait.SpawnRequest;
 assert(queued.InitialActorValues.health==42&&queued.InventoryContent.Entries==snapshot.InitialInventory.Entries);
 assert(queued.FactionsContent.rank==4&&queued.IsDead&&queued.IsWeaponDrawn&&queued.OwnershipEpoch==5);
 assert(world.wait.PendingEquipmentChanges.empty());
 assert(!actor.values&&!actor.inventory&&!actor.kills&&!actor.restores&&!actor.factions&&!actor.draws);
 assert(service.m_weaponDrawUpdates.empty()&&world.objects.corpse==0);
 // A newer handoff replaces the pending state without touching old native base.
 snapshot.InitialActorValues.health=70;snapshot.IsDead=false;snapshot.InitialInventory.Entries={8};
 service.ApplyFactionSnapshot(0,&actor,{6});
 service.ReconcileActorData(0,&actor,6,snapshot,true,false);
 assert(queued.OwnershipEpoch==6&&!queued.IsDead&&queued.InitialActorValues.health==70&&queued.FactionsContent.rank==6);
 assert(!actor.values&&!actor.inventory&&!actor.factions);
 // Ready non-waiting actor retains the ordinary native route.
 world.waiting=false;service.ApplyFactionSnapshot(0,&actor,{6});
 service.ReconcileActorData(0,&actor,6,snapshot,true,false);
 assert(actor.values==1&&actor.inventory==1&&actor.factions==1&&actor.stock.Entries==snapshot.InitialInventory.Entries);
 assert(world.cache.FactionsContent.rank==6&&service.m_weaponDrawUpdates.at(10).drawn);
 // Existing player waiting path retains immediate values.
 world.waiting=true;world.wait.SpawnRequest.IsPlayer=true;actor.ext.player=true;
 service.ReconcileActorData(0,&actor,7,snapshot,false,false);
 assert(actor.values==2);
 world.waiting=false;actor.retire=true;snapshot.IsDead=true;snapshot.InitialInventory.Entries={4};
 service.ReconcileActorData(0,&actor,8,snapshot,true,true);
 assert(actor.deleted&&!actor.kills&&!actor.draws);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"handoff_native_ready.cpp";src.write_text(code)
    exe=Path(d)/"handoff_native_ready"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
transfer=function(character,"void CharacterService::OnOwnershipTransfer(")
assert transfer.rindex("ApplyLeveledNpcPick(pActor,acMessage.LeveledNpcPickId)") < transfer.index("ReconcileActorData(cEntity")
assert transfer.index("m_world.emplace_or_replace<WaitingFor3D>(cEntity,spawn)") < transfer.index("ReconcileActorData(cEntity")
spawn=function(character,"void CharacterService::OnCharacterSpawn(")
assert spawn.index("m_pendingLeveledConforms.find(pActor->formID)") < spawn.index("InventoryService::ApplyRemoteInventory(m_world,*remoteItor")
assert spawn.rindex("ApplyLeveledNpcPick(pActor,acMessage.LeveledNpcPickId)") < spawn.index("if (!rebuilding) pActor->SetActorValues")
assert "if (!rebuilding && pActor->IsDead() != acMessage.IsDead)" in spawn
adopt=function(character,"bool CharacterService::TryAdoptOwnership(")
assert adopt.index("m_pendingLeveledConforms.count(actor->formID)") < adopt.index("if (!actor->IsTemporary() && grant.LeveledNpcPickId)")
print("PASS native handoff snapshot: deferred state and faction writes, newest replacement, ordinary ready route and existing player path")


# QA-01 E: real native projectile wrapper and hook. Failed native launch
# must neither dereference an invalid handle nor announce a phantom shot.
projectile=(root/"Games/Skyrim/Projectiles/Projectile.cpp").read_text()
launch=function(projectile,"BSPointerHandle<Projectile>* Projectile::Launch(")
hook=function(projectile,"BSPointerHandle<Projectile>* TP_MAKE_THISCALL(HookLaunch,")
hook=hook.replace("TP_MAKE_THISCALL(HookLaunch, BSPointerHandle<Projectile>, Projectile::LaunchData& arData)","HookLaunch(BSPointerHandle<Projectile>* apThis, Projectile::LaunchData& arData)")
code=r"""
#include <cassert>
#include <cstdint>
namespace spdlog{template<class... Ts>void error(const char*,Ts...){}}
struct TESForm{virtual ~TESForm()=default;uint32_t formID=1;};
struct TESObjectREFR:TESForm{
 static inline TESObjectREFR* resolved{};
 static TESObjectREFR* GetByHandle(uint32_t id){return id?resolved:nullptr;}
};
template<class T>T* Cast(TESForm* p){return dynamic_cast<T*>(p);}
template<class T>struct BSPointerHandle{struct{uint32_t iBits{};}handle;};
struct ActorExtension{bool remote{};bool IsRemote(){return remote;}};
struct Actor:TESObjectREFR{ActorExtension ext;bool hasExt=true;ActorExtension* GetExtension(){return hasExt?&ext:nullptr;}};
namespace MagicSystem{enum CastingType{CONCENTRATION};}
struct SpellItem:TESForm{int eCastingType=-1;};
struct Projectile:TESObjectREFR{
 struct LaunchData{
  int Origin{};TESForm* pProjectileBase{};TESObjectREFR* pShooter{};
  TESForm *pFromWeapon{},*pFromAmmo{},*pParentCell{},*pSpell{};
  float fZAngle{},fXAngle{},fYAngle{},fPower{},fScale{};
  int eCastingSource{},iArea{};
  bool bUnkBool1{},bAlwaysHit{},bNoDamageOutsideCombat{},bAutoAim{},bUnkBool2{},bDeferInitialization{},bForceConeOfFire{};
 };
 float fPower{};
 static BSPointerHandle<Projectile>* Launch(BSPointerHandle<Projectile>*,LaunchData&) noexcept;
};
struct ProjectileLaunchedEvent{
 int Origin{};uint32_t ProjectileBaseID{},ShooterID{},WeaponID{},AmmoID{},ParentCellID{},SpellID{};
 float ZAngle{},XAngle{},YAngle{},Power{},Scale{};int CastingSource{},Area{};
 bool UnkBool1{},AlwaysHit{},NoDamageOutsideCombat{},AutoAim{},UnkBool2{},DeferInitialization{},ForceConeOfFire{};
};
struct Runner{unsigned count{};ProjectileLaunchedEvent last;void Trigger(ProjectileLaunchedEvent event){++count;last=event;}};
struct World{Runner runner;static World& Get(){static World w;return w;}Runner& GetRunner(){return runner;}};
static BSPointerHandle<Projectile>* returned{};
static unsigned calls{};
static auto RealLaunch=[](BSPointerHandle<Projectile>*,Projectile::LaunchData&){++calls;return returned;};
namespace TiltedPhoques{template<class F,class... Args>auto ThisCall(F f,Args&&... args){return f(static_cast<Args&&>(args)...);}}
""" + launch + hook + r"""
int main(){
 Projectile projectile;TESObjectREFR unrelated;Actor actor;
 BSPointerHandle<Projectile> handle;
 Projectile::LaunchData data;data.pShooter=&actor;data.fPower=3;
 auto& runner=World::Get().runner;
 assert(!HookLaunch(&handle,data)&&!runner.count);
 returned=&handle;assert(HookLaunch(&handle,data)==&handle&&!runner.count);
 handle.handle.iBits=5;assert(HookLaunch(&handle,data)==&handle&&!runner.count);
 TESObjectREFR::resolved=&unrelated;assert(HookLaunch(&handle,data)==&handle&&!runner.count);
 TESObjectREFR::resolved=&projectile;projectile.fPower=8;
 assert(HookLaunch(&handle,data)==&handle&&runner.count==1&&runner.last.Power==8);
 actor.ext.remote=true;unsigned before=calls;
 assert(HookLaunch(&handle,data)==&handle&&handle.handle.iBits==0&&calls==before&&runner.count==1);
 actor.ext.remote=false;handle.handle.iBits=5;
 assert(Projectile::Launch(&handle,data)==&handle&&projectile.fPower==3);
 returned=nullptr;assert(!Projectile::Launch(&handle,data));
 returned=&handle;handle.handle.iBits=0;assert(!Projectile::Launch(&handle,data));
 handle.handle.iBits=5;TESObjectREFR::resolved=nullptr;assert(!Projectile::Launch(&handle,data));
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"projectile_native.cpp";src.write_text(code)
    exe=Path(d)/"projectile_native"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
combat=(root/"Services/Generic/CombatService.cpp").read_text()
receive=function(combat,"void CombatService::OnNotifyProjectileLaunch(")
assert receive.index("ReadyProjectileShooter(shooter)") < receive.index("Projectile::Launch(&result")
assert receive.index("!launchData.pProjectileBase") < receive.index("Projectile::Launch(&result")
assert receive.index("std::isfinite(acMessage.OriginX)") < receive.index("Projectile::Launch(&result")
assert "HealthChangeEvent(formId,0.f,true)" in function((root/"Games/Skyrim/Actor.cpp").read_text(),"void* TP_MAKE_THISCALL(HookRegenAttributes")
print("PASS projectile native failure: missing result/handle/object, valid launch power, suppressed remote replay; structural receiver readiness and owner regeneration checks")


# QA-01 E: real faction receive/send methods. Missing form does not
# end a batch; the existing spawn snapshot carries factions during 3D wait.
receive_factions=function(character,"void CharacterService::OnFactionsChanges(")
send_factions=function(character,"void CharacterService::RunFactionsUpdates(").replace("std::chrono::steady_clock::now()","Clock::now()")
apply_factions=function(character,"void CharacterService::ApplyFactionSnapshot(")
code=r"""
#include <cassert>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>
using namespace std::chrono_literals;
namespace entt{using entity=unsigned;}
struct Clock{static inline std::chrono::steady_clock::time_point tick{};static auto now(){return tick;}};
struct Factions{int rank{};bool operator==(const Factions&)const=default;};
struct ActorExtension{enum class ReconciliationStage{None,WaitingForDisable,WaitingFor3D};
 ReconciliationStage Reconciliation=ReconciliationStage::None;bool remote=true;bool IsRemote(){return remote;}};
struct Actor{
 uint32_t formID{};bool deleted{},disabled{},loading{},node=true;
 unsigned writes{};Factions factions;ActorExtension ext;
 bool IsDeleted()const{return deleted;}bool IsDisabled()const{return disabled;}bool IsStillLoading()const{return loading;}
 bool GetNiNode(){return node;}ActorExtension* GetExtension(){return &ext;}
 Factions GetFactions()const{return factions;}
 void SetFactions(Factions f){factions=f;++writes;}
};
struct TESForm{static inline std::map<uint32_t,Actor*> actors;static Actor* GetById(uint32_t id){auto it=actors.find(id);return it==actors.end()?nullptr:it->second;}};
template<class T>T* Cast(Actor* p){return p;}
template<class T>const T* Cast(const Actor* p){return p;}
struct RemoteComponent{unsigned FailedLeveledPick{};};
struct LocalComponent{uint32_t Id{};};
struct FormIdComponent{uint32_t Id{};};
struct CacheComponent{Factions FactionsContent;};
struct CharacterSpawnRequest{bool IsPlayer{};Factions FactionsContent;};
struct WaitingFor3D{CharacterSpawnRequest SpawnRequest;};
struct NotifyFactionsChanges{std::map<uint32_t,Factions> Changes;};
struct RequestFactionsChanges{std::map<uint32_t,Factions> Changes;};
struct Entry{bool local{},waiting{},remote=true,form=true,cache=true;RemoteComponent replica;FormIdComponent id;LocalComponent owned;CacheComponent cached;WaitingFor3D wait;};
namespace Utils{static std::map<uint32_t,unsigned> known;std::optional<unsigned> FindEntityByServerId(uint32_t id){auto it=known.find(id);if(it!=known.end())return it->second;return {};}}
struct World{
 std::map<unsigned,Entry> entries;
 bool valid(unsigned id){return entries.contains(id);}bool IsWorldResetPending(){return false;}
 template<class T>T* try_get(unsigned id){auto& e=entries.at(id);
  if constexpr(std::is_same_v<T,RemoteComponent>)return e.remote?&e.replica:nullptr;
  else if constexpr(std::is_same_v<T,FormIdComponent>)return e.form?&e.id:nullptr;
  else if constexpr(std::is_same_v<T,CacheComponent>)return e.cache?&e.cached:nullptr;
  else return e.waiting?&e.wait:nullptr;
 }
 template<class T>bool any_of(unsigned id){static_assert(std::is_same_v<T,LocalComponent>);return entries.at(id).local;}
 struct View{World* world;std::vector<unsigned> ids;auto begin()const{return ids.begin();}auto end()const{return ids.end();}
  template<class T>T& get(unsigned id){auto& e=world->entries.at(id);
   if constexpr(std::is_same_v<T,LocalComponent>)return e.owned;
   else if constexpr(std::is_same_v<T,CacheComponent>)return e.cached;
   else return e.id;
  }
 };
 template<class... Ts>View view(){View v{this,{}};for(auto& [id,e]:entries)if(e.local&&e.cache&&e.form)v.ids.push_back(id);return v;}
};
struct Transport{
 bool sendOk=true;std::vector<RequestFactionsChanges> attempts;
 bool Send(const RequestFactionsChanges& msg){attempts.push_back(msg);return sendOk;}
};
struct CharacterService{
 World& m_world;Transport& m_transport;
 struct PendingCellSpawn{CharacterSpawnRequest Request;};
 mutable std::map<uint32_t,PendingCellSpawn> m_pendingCellSpawns;
 std::map<uint32_t,int> m_pendingLeveledConforms;
 void OnFactionsChanges(const NotifyFactionsChanges&)const noexcept;
 void ApplyFactionSnapshot(entt::entity,Actor*,const Factions&)const noexcept;
 void RunFactionsUpdates()const noexcept;
};
""" + receive_factions + send_factions + apply_factions + r"""
int main(){
 World world;Transport transport;CharacterService service{world,transport,{},{}};
 Actor ready,building;ready.formID=12;building.formID=13;
 TESForm::actors={{12,&ready},{13,&building}};
 for(unsigned id=1;id<=4;++id){world.entries[id].id.Id=10+id;Utils::known[id]=id;}
 world.entries[3].waiting=true;world.entries[3].cache=false;
 building.ext.Reconciliation=ActorExtension::ReconciliationStage::WaitingForDisable;
 world.entries[4].local=true;world.entries[4].remote=false;
 service.m_pendingCellSpawns[5]={};
 NotifyFactionsChanges incoming{{{1,{1}},{2,{2}},{3,{3}},{4,{4}},{5,{5}}}};
 service.OnFactionsChanges(incoming);
 assert(ready.writes==1&&ready.factions.rank==2);
 assert(building.writes==0&&world.entries[3].wait.SpawnRequest.FactionsContent.rank==3);
 assert(world.entries[4].cached.FactionsContent.rank==0);
 assert(service.m_pendingCellSpawns[5].Request.FactionsContent.rank==5);
 world.entries.clear();TESForm::actors.clear();std::vector<Actor> actors(260);
 for(unsigned i=0;i<actors.size();++i){
  auto& e=world.entries[i];e.local=true;e.owned.Id=i+100;e.id.Id=i+1000;
  actors[i].factions.rank=7;TESForm::actors[e.id.Id]=&actors[i];
 }
 transport.sendOk=false;Clock::tick+=3s;service.RunFactionsUpdates();
 assert(transport.attempts.size()==2&&transport.attempts[0].Changes.size()==255&&transport.attempts[1].Changes.size()==5);
 for(auto& [id,e]:world.entries)assert(e.cached.FactionsContent.rank==0);
 transport.sendOk=true;Clock::tick+=3s;service.RunFactionsUpdates();
 assert(transport.attempts.size()==4);
 for(auto& [id,e]:world.entries)assert(e.cached.FactionsContent.rank==7);
 Clock::tick+=3s;service.RunFactionsUpdates();assert(transport.attempts.size()==4);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"factions.cpp";src.write_text(code)
    exe=Path(d)/"factions"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
animation=(root/"Systems/AnimationSystem.cpp").read_text()
replay=function(animation,"void AnimationSystem::Update(")
assert replay.index("if (!pAction)") < replay.index("apActor->actorState.flags1 =")
assert replay.index("if (!mediator) return;") < replay.index("mediator->ForceAction")
assert "aAnimationComponent.ResetAnimationGraphForReplay=false;" in replay
print("PASS factions: actual receive/send paths, pending conform, 255-entry batches, failed send and unchanged state; animation native guards")


# QA-01 E: real native damage and regeneration hook. Native cancellation
# or health clamping must not turn a prediction into a real remote delta.
actor_code=(root/"Games/Skyrim/Actor.cpp").read_text()
damage=function(actor_code,"bool TP_MAKE_THISCALL(HookDamageActor,").replace("TP_MAKE_THISCALL(HookDamageActor, Actor, float aDamage, Actor* apHitter, bool aKillMove)","HookDamageActor(Actor* apThis,float aDamage,Actor* apHitter,bool aKillMove)")
regen=function(actor_code,"void* TP_MAKE_THISCALL(HookRegenAttributes,").replace("TP_MAKE_THISCALL(HookRegenAttributes, Actor, int aId, float aRegenValue)","HookRegenAttributes(Actor* apThis,int aId,float aRegenValue)")
code=r"""
#include <cassert>
#include <cmath>
#include <cstdint>
#include <vector>
struct ActorExtension{bool player{},remote{};bool IsLocalPlayer()const{return player&&!remote;}bool IsRemotePlayer()const{return player&&remote;}bool IsLocal()const{return !remote;}bool IsRemote()const{return remote;}};
namespace ActorValueInfo{constexpr int kHealth=24;}
struct Actor{
 uint32_t formID=10;bool hasExt=true,essential{};float hp=100;
 ActorExtension ext;
 struct State{bool down{};bool IsBleedingOut(){return down;}} actorState;
 ActorExtension* GetExtension(){return hasExt?&ext:nullptr;}
 float GetActorValue(int){return hp;}bool IsEssential(){return essential;}
};
struct HitEvent{uint32_t a,b;};
struct HealthChangeEvent{uint32_t id;float delta;bool sample=false,keepAlive=false;};
struct Runner{std::vector<HealthChangeEvent> events;void Trigger(HitEvent){}void Trigger(HealthChangeEvent e){events.push_back(e);}};
struct World{struct Settings{bool PvpEnabled=false;}settings;Runner runner;
 static World& Get(){static World w;return w;}Runner& GetRunner(){return runner;}Settings& GetServerSettings(){return settings;}};
namespace GameplayFormulas{float CalculateRealDamage(Actor*,float d,bool){return d;}}
namespace CharacterService{bool brawl=false;bool IsNativeBrawlOpponent(uint32_t){return brawl;}}
static float actualDamage=0,actualRegen=0;
static unsigned damageCalls{},regenCalls{};
static bool nativeResult=true;
static auto RealDamageActor=[](Actor* a,float,Actor*,bool){++damageCalls;a->hp-=actualDamage;return nativeResult;};
static auto RealRegenAttributes=[](Actor* a,int,float)->void*{++regenCalls;a->hp+=actualRegen;return a;};
namespace TiltedPhoques{template<class F,class... Args>auto ThisCall(F f,Args&&... args){return f(static_cast<Args&&>(args)...);}}
""" + damage + regen + r"""
int main(){
 Actor victim,hitter;victim.ext.player=true;
 auto& events=World::Get().runner.events;
 actualDamage=0;assert(HookDamageActor(&victim,50,&hitter,false)&&events.empty());
 actualDamage=4;assert(HookDamageActor(&victim,50,&hitter,false));
 assert(events.size()==1&&events.back().delta==-4&&!events.back().sample);
 hitter.ext={true,true};auto count=damageCalls;
 assert(!HookDamageActor(&victim,50,&hitter,false)&&damageCalls==count);
 hitter.ext={true,false};victim.ext={false,true};victim.hp=100;
 actualDamage=0;HookDamageActor(&victim,50,&hitter,false);assert(events.size()==1);
 nativeResult=false;actualDamage=5;HookDamageActor(&victim,50,&hitter,false);
 assert(events.back().delta==-5&&events.size()==2&&!events.back().keepAlive);
 count=damageCalls;victim.actorState.down=true;
 HookDamageActor(&victim,7,&hitter,false);
 assert(events.back().delta==-7&&!events.back().keepAlive&&damageCalls==count);
 victim.actorState.down=false;CharacterService::brawl=true;
 HookDamageActor(&victim,200,&hitter,false);
 assert(events.back().keepAlive&&damageCalls==count);
 CharacterService::brawl=false;nativeResult=true;
 count=damageCalls;assert(!HookDamageActor(&victim,200,&hitter,false)&&damageCalls==count&&events.back().delta==-200);
 victim.ext.remote=false;actualDamage=8;HookDamageActor(&victim,50,&hitter,false);assert(events.back().sample&&events.back().delta==0);
 victim.ext.player=true;actualRegen=0;auto num=events.size();
 HookRegenAttributes(&victim,24,10);assert(events.size()==num);
 actualRegen=2;HookRegenAttributes(&victim,24,10);assert(events.back().delta==2&&!events.back().sample);
 victim.ext.player=false;HookRegenAttributes(&victim,24,10);assert(events.back().sample&&events.back().delta==0);
 victim.ext.remote=true;count=regenCalls;assert(!HookRegenAttributes(&victim,24,10)&&regenCalls==count);
 victim.hasExt=false;num=events.size();count=damageCalls;HookDamageActor(&victim,50,&hitter,false);assert(damageCalls==count+1&&events.size()==num);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"native_damage.cpp";src.write_text(code)
    exe=Path(d)/"native_damage"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
package=function(character,"void CharacterService::OnNotifyNewPackage(")
assert package.index("m_pendingLeveledConforms.count")<package.index("pActor->SetPackage")
assert package.index("GuardReaction::IsCrimeInterrupt")<package.index("pActor->SetPackage")
assert package.index("IsForeignFollower")<package.index("pActor->SetPackage")
mount=function(character,"void CharacterService::OnNotifyMount(")
assert mount.count("m_pendingLeveledConforms.count")==2
assert mount.index("pMount==pRider")<mount.index("pRider->InitiateMountPackage")
print("PASS native damage: actual HP change, cancelled hit, PvP suppression, owner sample, projected lethal remote hit, capped regeneration; package/mount admission")


# QA-01 E: the actual server priority normalization, including historical
# movement points, must agree with the ownership arbitration state.
server_character=(root.parent/"server/Services/CharacterService.cpp").read_text()
normalize=function(server_character,"void NormalizeNativePriorities(")+function(server_character,"void CopyNativePriorities(")
code=r"""
#include <cassert>
struct OwnerComponent{bool NativeBrawl{},NativeFollower{},NativeGuard{};};
struct Movement{bool NativeBrawl{},NativeFollower{},NativeGuard{};};
""" + normalize + r"""
int main(){
 OwnerComponent owner;Movement movement{false,true,true};
 // Model the real packet contract: incoming data is immutable; only
 // the already allocated outgoing entry is changed.
 auto relay=[&](const Movement& incoming,bool historical,bool living,bool placed,bool confirmed){
  NormalizeNativePriorities(owner,incoming,historical,living,placed,confirmed);
  Movement outgoing=incoming;CopyNativePriorities(owner,outgoing);return outgoing;
 };
 const Movement incoming{false,true,true};
 movement=relay(incoming,false,true,true,false);
 assert(incoming.NativeFollower&&incoming.NativeGuard);
 assert(!owner.NativeFollower&&!movement.NativeFollower&&owner.NativeGuard&&movement.NativeGuard);
 movement=relay(Movement{false,true,true},false,true,true,true);
 assert(owner.NativeFollower&&movement.NativeFollower&&!owner.NativeGuard&&!movement.NativeGuard);
 movement=relay(Movement{true,false,true},true,true,true,false);
 assert(!owner.NativeBrawl&&!movement.NativeBrawl&&movement.NativeFollower&&!movement.NativeGuard);
 movement=relay(Movement{true,true,true},false,false,true,true);
 assert(!owner.NativeBrawl&&!owner.NativeFollower&&!owner.NativeGuard);
 assert(!movement.NativeBrawl&&!movement.NativeFollower&&!movement.NativeGuard);
 movement=relay(Movement{false,false,true},false,true,false,false);
 assert(!owner.NativeGuard&&!movement.NativeGuard);
 movement=relay(Movement{true,false,false},false,true,true,false);
 assert(owner.NativeBrawl&&movement.NativeBrawl);
 movement=relay(Movement{},false,true,true,true);
 assert(!owner.NativeBrawl&&!movement.NativeBrawl);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"native_priority.cpp";src.write_text(code)
    exe=Path(d)/"native_priority"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
relay=function(server_character,"void CharacterService::OnReferencesMoveRequest(")
assert relay.index("NormalizeNativePriorities(owner,movement,historical")<relay.index("outgoing=movement;")<relay.index("CopyNativePriorities(owner,outgoing);")
assert "const Movement& movement" in normalize
server_death=function((root.parent/"server/Services/ActorValueService.cpp").read_text(),"void ActorValueService::OnDeathStateChange(")
assert "owner.NativeBrawl=owner.NativeFollower=owner.NativeGuard=false;" in server_death
print("PASS native priority: canonical relay, historical points, confirmed follower and living actor eligibility, death release")

# Isolate transport refusal from discovery and local OnCellChange consumers.
code=r"""
#include <cassert>
#include <chrono>
#include <optional>
#include <vector>
#include <cstdint>
using namespace std::chrono_literals;
using GameId=uint32_t;
struct CellChangeEvent{GameId CellId{},WorldSpaceId{};int CurrentCoords{};};
struct GridCellChangeEvent{GameId WorldSpaceId{},PlayerCell{};int CenterCoords{};std::vector<GameId> Cells;};
using ShiftGridCellRequest=GridCellChangeEvent;
using EnterExteriorCellRequest=CellChangeEvent;
struct EnterInteriorCellRequest{GameId CellId{};};
struct PlayerCharacter{
    static inline PlayerCharacter* current{};
    static PlayerCharacter* Get(){return current;}
    static inline bool god{};
    static void SetGodMode(bool v){god=v;}
    bool mode{};void SetPlayerRespawnMode(bool v){mode=v;}
    int difficulty{};void SetDifficulty(int v){difficulty=v;}
    unsigned formID=12;
    bool outside=true;bool GetWorldSpace()const{return outside;}
    const PlayerCharacter* GetParentCellEx()const{return this;}
    struct State{bool IsBleedingOut()const{return false;}} actorState;
    struct Position{float x=1,y=2,z=3;} position;
    struct Process{void KnockExplosion(PlayerCharacter*,Position*,float){}} *currentProcess{};
};
namespace Settings{int* setting{};int* GetDifficulty(){return setting;}}
struct Transport{
    bool online=true,gridOK=false,cellOK=false;
    bool IsOnline(){return online;}bool IsConnected(){return online;}
    std::vector<unsigned> sent;
    bool Send(const ShiftGridCellRequest& r){sent.push_back(100+r.PlayerCell);return gridOK;}
    bool Send(const EnterExteriorCellRequest& r){sent.push_back(200+r.CellId);return cellOK;}
    bool Send(const EnterInteriorCellRequest& r){sent.push_back(300+r.CellId);return cellOK;}
};
struct World{
    bool loading=false;bool IsLoadingSave(){return loading;}
    World& GetModSystem(){return *this;}
    bool GetServerModId(unsigned id,unsigned& mapped){mapped=id;return true;}
};
int fades=0;
void FadeOutGame(bool,bool,float,bool,float){++fades;}
struct PlayerService {
    World m_world;Transport m_transport;
    unsigned m_entryCell{};float m_entryX{},m_entryY{},m_entryZ{};
    int m_serverDifficulty=6,m_previousDifficulty=6;
    bool m_godmodeStart{},m_knockdownStart{},m_respawnTimerStarted{},m_isDeathSystemEnabled{};
    bool m_rescueActive{},m_rescueHeal{},m_rescueReturn{},m_returnNotified{},m_nativeBrawl{};
    std::optional<bool> m_pendingDeathMode;
    std::chrono::steady_clock::time_point m_peaceSince{},m_godmodeDeadline{},m_knockdownDeadline{};
    void ShowRescueReturn(bool visible){m_returnNotified=visible;}
    void OnGridCellChangeEvent(const GridCellChangeEvent&) noexcept;
    void OnCellChangeEvent(const CellChangeEvent&) noexcept;
    void RunDifficultyUpdates() noexcept;
    void ToggleDeathSystem(bool) noexcept;
    void RunPostDeathUpdates() noexcept;
""" + header[header.index('    bool SendCell('):header.index('    void ReportLevel(')] + "};\n"
for name in ['OnGridCellChangeEvent','OnCellChangeEvent','SendCell','RetryLocation','RunDifficultyUpdates','RunPostDeathUpdates','ToggleDeathSystem']:
    code+=function(player,('bool ' if name=='SendCell' else 'void ')+'PlayerService::'+name+'(')+'\n'
code+=r"""
int main(){
    PlayerService svc;auto& t=svc.m_transport;
    PlayerCharacter player;PlayerCharacter::current=&player;
    auto retry=[&]{svc.m_locationRetry={};svc.RetryLocation();};
    svc.OnGridCellChangeEvent({1,12,8,{12}});
    svc.OnCellChangeEvent({12,1,8});
    svc.RetryLocation();assert(t.sent==std::vector<unsigned>{112});
    player.formID=13;retry();assert(t.sent.size()==1);
    svc.OnCellChangeEvent({13,1,9});
    t.gridOK=true;retry();assert((t.sent==std::vector<unsigned>{112,113,213}));
    t.cellOK=true;svc.m_world.loading=true;retry();assert(t.sent.size()==3);
    svc.m_world.loading=false;retry();retry();assert(t.sent.size()==4&&t.sent.back()==213);
    t.gridOK=t.cellOK=false;
    svc.OnGridCellChangeEvent({1,13,9,{13}});svc.OnCellChangeEvent({13,1,9});
    player.outside=false;player.formID=14;svc.OnCellChangeEvent({14,0,0});
    player.position.x=9;t.cellOK=true;retry();retry();
    assert(!svc.m_pendingGrid&&!svc.m_pendingCell&&t.sent.size()==7&&t.sent.back()==314);
    assert(svc.m_entryX==1);
    svc.m_serverDifficulty=4;svc.RunDifficultyUpdates();assert(svc.m_previousDifficulty==6);
    int setting=2;Settings::setting=&setting;PlayerCharacter::current=nullptr;
    svc.RunDifficultyUpdates();svc.ToggleDeathSystem(true);
    assert(svc.m_pendingDeathMode&&!svc.m_isDeathSystemEnabled);
    PlayerCharacter::current=&player;svc.RunDifficultyUpdates();svc.ToggleDeathSystem(*svc.m_pendingDeathMode);
    assert(svc.m_previousDifficulty==2&&player.difficulty==4&&player.mode);
    svc.m_knockdownStart=true;PlayerCharacter::current=nullptr;svc.RunPostDeathUpdates();
    assert(svc.m_knockdownStart&&!PlayerCharacter::god);
    PlayerCharacter::current=&player;svc.RunPostDeathUpdates();assert(PlayerCharacter::god);
    svc.m_rescueActive=svc.m_returnNotified=true;
    svc.ToggleDeathSystem(false);assert(!PlayerCharacter::god&&!svc.m_godmodeStart&&!player.mode);
    assert(!svc.m_rescueActive&&!svc.m_returnNotified&&fades==1);
    svc.ToggleDeathSystem(true);svc.m_respawnTimerStarted=true;svc.ToggleDeathSystem(false);
    assert(fades==2&&!svc.m_respawnTimerStarted);
}
"""
disconnect=function(player,"void PlayerService::OnDisconnected(")
assert "m_pendingGrid.reset();" in disconnect and "m_pendingCell.reset();" in disconnect
assert "m_pendingDeathMode.reset();" in disconnect
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"player_retry.cpp";src.write_text(code)
    exe=Path(d)/"player_retry"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS grid and cell refusal, superseded locations, deferred difficulty, respawn and interrupted death mode")

# Native enable may retire the actor while canceling its pending pick.
finish=function(character,"void CharacterService::FinishLeveledConform(")
code=r"""
#include <cassert>
#include <map>
#include <cstdint>
#include <functional>
struct ActorExtension {
 enum class ReconciliationStage{None,WaitingForDisable,WaitingFor3D};
 ReconciliationStage Reconciliation=ReconciliationStage::WaitingForDisable;
};
struct Actor {
 static inline std::function<void()> callback;
 bool ext=true;ActorExtension extension;
 bool IsDeleted(){return false;}bool IsDisabled(){return false;}
 ActorExtension* GetExtension(){return ext?&extension:nullptr;}
 void EnableImpl(){callback();}
};
struct TESForm{static inline Actor* ref{};static Actor* GetById(unsigned){return ref;}};
template<class T>T* Cast(Actor* a){return a;}
struct CharacterService{
 struct Op{unsigned Pick;};
 mutable std::map<unsigned,Op> m_pendingLeveledConforms;
 mutable int completed{};
 void FinishLeveledConform(uint32_t,bool)const noexcept;
};
""" + finish[:finish.index('    for (auto entity:m_world.view<RemoteComponent,FormIdComponent>')] + r"""
    assert(pick==9);assert(actor==TESForm::ref);++completed;
}
int main(){
 CharacterService s;
 for(int mode=0;mode<3;++mode){
    auto* a=TESForm::ref=new Actor;
    s.m_pendingLeveledConforms[1]={9};
    a->ext=mode!=2;
    Actor::callback=[&]{
       assert(!s.m_pendingLeveledConforms.contains(1));
       assert(a->extension.Reconciliation==ActorExtension::ReconciliationStage::None);
       delete a;TESForm::ref=nullptr;
       s.FinishLeveledConform(1,true);
       if(mode==1)s.m_pendingLeveledConforms[1]={11};
    };
    s.FinishLeveledConform(1,true);
    if(mode==1)assert(s.m_pendingLeveledConforms.at(1).Pick==11);
    else assert(s.m_pendingLeveledConforms.empty());
    delete TESForm::ref;TESForm::ref=nullptr;
 }
 assert(s.completed==2);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"cancel.cpp";src.write_text(code)
    exe=Path(d)/"cancel"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=address,undefined","-no-pie",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS leveled cancellation: reentrant deletion, superseding operation and absent extension")

# Execute production handoff, assignment retry and release with a refusing queue.
srv=root.parent/"server"
server=(srv/"Services/CharacterService.cpp").read_text()
sh=(srv/"Services/CharacterService.h").read_text()
cc=(root/"Services/CharacterService.h").read_text()
assert "ForgetCharacterMessages(player.GetId())" in (srv/"GameServer.cpp").read_text()
assert "queued && transferToLeader" in function(server,"void CharacterService::OnAssignCharacterRequest(")
assert "m_pendingReleases.clear()" in function(character,"void CharacterService::OnDisconnected(")
assert "SendRelease(request)" in function(character,"void CharacterService::CancelServerAssignment(")
code=r"""
#include <cassert>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <type_traits>
#include <vector>
namespace entt{using entity=unsigned;}
namespace spdlog{template<class...T>void debug(T...){}template<class...T>void warn(T...){}}
namespace fmt{template<class...T>int format(T...){return 1;}}
namespace RuntimeDiagnostics{template<class F>void RecordLazy(const char*,F f){f();}}
using Inventory=int;
struct CharacterSpawnRequest{};
struct AssignCharacterResponse{
 unsigned ServerId{},Cookie{},OwnershipEpoch{};bool Owner{},RestoredCorpseInventory{},IsDead{};int CurrentInventory{};
};
struct NotifyOwnershipTransfer{
 unsigned ServerId{},OwnerPlayerId{},OwnershipEpoch{},CurrentActorData{},LeveledNpcPickId{},LeveledGeneration{},FactionsContent{};
 struct Location{int CellId,WorldSpaceId,Position;};std::optional<Location> FinalPosition;
};
struct Player{
 unsigned id;bool snapshotOK=true,grantOK=true,assignOK=true;
 unsigned grants{},snapshots{};AssignCharacterResponse received{};
 unsigned GetId(){return id;}bool GetCharacter(){return true;}int GetCellComponent(){return 0;}
 bool Send(CharacterSpawnRequest){++snapshots;return snapshotOK;}
 bool Send(const NotifyOwnershipTransfer& n){assert(n.ServerId==7);++grants;return grantOK;}
 bool Send(const AssignCharacterResponse& r){received=r;return assignOK;}
};
struct OwnerComponent{
 Player* owner{};unsigned OwnershipEpoch=4;bool NativeBrawl{},NativeFollower{},NativeGuard{};
 std::vector<int> InvalidOwners{2};
 Player* GetOwner()const{return owner;}void SetOwner(Player* p){owner=p;}
};
struct CharacterComponent{
 bool IsPlayer()const{return false;}bool IsPlayerSummon()const{return false;}bool IsDragon()const{return false;}
 struct{unsigned Id{};}LeveledNpcPickId;
 unsigned LeveledGeneration{},FactionsContent{};
};
struct CellIdComponent{int Cell=1,WorldSpaceId=0;bool IsInRange(int,bool)const{return false;}};
struct AnimationComponent{struct{int cleared{};void Clear(){++cleared;}}ActionsReplayCache;};
struct MovementComponent{int Position=1;};
struct Players:std::vector<Player*>{
 Player* GetById(unsigned id){for(auto* p:*this)if(p->id==id)return p;return nullptr;}
};
struct World{
 Players peers;unsigned id=7;OwnerComponent owner;CharacterComponent actor;CellIdComponent cell;
 AnimationComponent animation;MovementComponent movement;
 Players& GetPlayerManager(){return peers;}
 static unsigned ToInteger(unsigned e){return e;}
 bool valid(unsigned e){return e==id;}
 template<class...T>bool all_of(unsigned e){return valid(e);}
 template<class T>T& get(unsigned e){assert(valid(e));
 if constexpr(std::is_same_v<T,OwnerComponent>)return owner;
 else if constexpr(std::is_same_v<T,CharacterComponent>)return actor;
 else return cell;}
 template<class T>T* try_get(unsigned){
 if constexpr(std::is_same_v<T,MovementComponent>)return &movement;
 else return &animation;}
 struct View{World& w;const unsigned* find(unsigned e)const{return w.valid(e)?&w.id:nullptr;}
 const unsigned* end()const{return nullptr;}template<class T>T& get(unsigned e)const{return w.get<T>(e);}};
 template<class...T>View view(){return {*this};}
};
struct CharacterService {
 World& m_world;
 explicit CharacterService(World& w):m_world(w){}
 enum class OwnershipTransferReason{Relinquish,OwnerUnavailable,NativeBrawl,NativeFollower,NativeGuard,LeaderClaim};
 static const char* GetOwnershipTransferReasonName(OwnershipTransferReason){return "transfer";}
 static void Serialize(World&,unsigned,CharacterSpawnRequest*){}
 unsigned BuildActorData(unsigned)const{return 1;}
 void PopulateAssignmentResponse(unsigned id,AssignCharacterResponse& r)const{
 r.ServerId=id;r.OwnershipEpoch=m_world.owner.OwnershipEpoch;r.CurrentInventory=88;r.IsDead=true;}
 void ForgetCharacterMessages(unsigned)const noexcept;
 bool TransferOwnership(Player*,unsigned,OwnershipTransferReason,bool=true)const noexcept;
""" + sh[sh.index('    struct PendingAssignment'):sh.index('    void PopulateAssignmentResponse')]+ "};\n"
for kind,name in [('bool','TransferOwnership'),('bool','SendOwnerCorrection'),('bool','SendAssignment'),('void','ForgetCharacterMessages'),('void','RetryCharacterMessages')]:
    code+=function(server,kind+" CharacterService::"+name+"(")+"\n"
code+=r"""
namespace client{
enum class OwnershipReleaseReason{DeclineGrant,Relinquish};
struct RequestOwnershipTransfer{unsigned ServerId{},OwnershipEpoch{};OwnershipReleaseReason Reason{};};
struct Transport{bool ok=false;unsigned calls{};bool IsOnline(){return true;}
 bool Send(const RequestOwnershipTransfer&){++calls;return ok;}};
struct CharacterService{
 Transport& m_transport;
 explicit CharacterService(Transport& t):m_transport(t){}
""" + cc[cc.index("    void SendRelease("):cc.index("    void ReconcileActorData(")]+"};\n"
for name in ['SendRelease','DeclineOwnership','RetryReleases']:
    code+=function(character,"void CharacterService::"+name+"(")+"\n"
code+=r"""
}
int main(){
 World w;CharacterService s(w);Player a{1},b{2},c{3};w.peers.assign({&a,&b,&c});w.owner.owner=&a;
 using R=CharacterService::OwnershipTransferReason;
 b.snapshotOK=false;assert(!s.TransferOwnership(&b,7,R::Relinquish));
 assert(w.owner.owner==&a&&w.owner.OwnershipEpoch==4&&!b.grants&&!a.grants);
 b.snapshotOK=true;b.grantOK=false;assert(!s.TransferOwnership(&b,7,R::Relinquish));
 assert(w.owner.owner==&a&&w.owner.OwnershipEpoch==4&&!w.animation.ActionsReplayCache.cleared);
 assert(!w.owner.InvalidOwners.empty()&&!a.grants);
 b.grantOK=true;a.grantOK=false;assert(s.TransferOwnership(&b,7,R::Relinquish));
 assert(w.owner.owner==&b&&w.owner.OwnershipEpoch==5&&w.animation.ActionsReplayCache.cleared==1);
 assert(b.grants==2&&a.grants==1&&!c.grants&&s.m_pendingOwnershipNotices.size()==1);
 auto retry=[&]{s.m_retryCharacters={};s.RetryCharacterMessages();};
 a.grantOK=true;retry();retry();assert(a.grants==2&&s.m_pendingOwnershipNotices.empty());
 s.m_pendingOwnershipNotices[{1,7}]=4;retry();assert(a.grants==2);
 AssignCharacterResponse r{};r.ServerId=7;r.Cookie=42;r.CurrentInventory=13;r.RestoredCorpseInventory=true;
 a.assignOK=false;assert(!s.SendAssignment(a,r,true));retry();assert(s.m_pendingAssignments.size()==1);
 a.assignOK=true;retry();assert(a.received.Cookie==42&&a.received.CurrentInventory==13&&!a.received.Owner);
 b.assignOK=false;assert(!s.SendAssignment(b,r,false));b.assignOK=true;retry();
 assert(b.received.CurrentInventory==88&&b.received.Owner&&b.received.OwnershipEpoch==5);
 b.assignOK=false;assert(!s.SendAssignment(b,r,false));w.id=8;b.assignOK=true;retry();
 assert(!b.received.OwnershipEpoch&&b.received.Cookie==42);
 b.assignOK=false;assert(!s.SendAssignment(b,r,false));s.ForgetCharacterMessages(2);
 assert(s.m_pendingAssignments.empty());
 client::Transport t;client::CharacterService svc(t);svc.DeclineOwnership(7,5);svc.RetryReleases();
 assert(t.calls==1&&svc.m_pendingReleases.size()==1);
 svc.DeclineOwnership(7,4);assert(t.calls==1);
 svc.m_releaseRetry={};svc.RetryReleases();assert(t.calls==2);
 t.ok=true;svc.m_releaseRetry={};svc.RetryReleases();svc.RetryReleases();
 assert(t.calls==3&&svc.m_pendingReleases.empty());
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"ownership.cpp";src.write_text(code)
    exe=Path(d)/"ownership"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS ownership grant order, refusal, missed notice, reloaded player, retired entity, disputed inventory and release retry")

# Poison destination storage so an uninitialised swap cannot pass by chance.
ptr=function((root/"Games/Primitives.h").read_text(),"template <class T> struct GamePtr")
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"clone.cpp"
    src.write_text("""
#include <cassert>
#include <cstdint>
#include <new>
#include <utility>
#include <cstring>
struct Actor {
    int refs=0;
    struct Ref { int count=0; void IncRef(){++count;} void DecRefHandle(){--count;} } handleRefObject;
    bool dead=false,temp=true,remote=true;
    bool IsDeleted(){return dead;}
    bool IsTemporary(){return temp;}
    Actor* GetExtension(){return this;}
    bool IsRemote(){return remote;}
    struct Handle { struct Bits { unsigned iBits; } handle; };
    Handle GetHandle(){return {{77}};}
} npc;
struct TESForm { static Actor* GetById(unsigned id){return id==3?&npc:nullptr;} };
template<class T> T* Cast(Actor* a){return a;}
struct PlayerCharacter { static inline Actor* self=nullptr; static Actor* Get(){return self;} };
struct RemoteComponent { unsigned SpawnHandle,CachedRefId; };
"""+ptr+";\n"+function(character,"static Actor* PendingClone(")+"""
int main(){
    using P=GamePtr<Actor>;
    alignas(P) unsigned char storage[sizeof(P)];
    std::memset(storage,0xaa,sizeof(storage));
    P first(&npc);
    auto* second=new(storage) P(std::move(first));
    assert(!first && *(*second)==&npc && npc.handleRefObject.count==1);
    second->~P();
    assert(npc.handleRefObject.count==0);
    RemoteComponent r{77,3};
    assert(PendingClone(&r)==&npc && !PendingClone(nullptr));
    r.SpawnHandle=78; assert(!PendingClone(&r));
    r.SpawnHandle=77; r.CachedRefId=4; assert(!PendingClone(&r));
    r.CachedRefId=3; npc.remote=false; assert(!PendingClone(&r));
    npc.remote=true; npc.temp=false; assert(!PendingClone(&r));
    npc.temp=true; npc.dead=true; assert(!PendingClone(&r));
    npc.dead=false; PlayerCharacter::self=&npc; assert(!PendingClone(&r));
}
""")
    exe=Path(d)/"clone"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
remove=function(character,"void CharacterService::OnRemoveCharacter(")
assert remove.index("PendingClone(remote)") < remove.index("DeleteTempActor(") < remove.index("m_world.orphan(cEntity)")
assert "spawned.SpawnHandle=" in spawn and "remote->SpawnHandle=" in function(character,"void CharacterService::CreateCharacterForEntity(")
print("PASS custom clone identity before discovery and GamePtr move lifetime")

# Run the matching simulator handler on the same overlaid source in CI.
import runpy
runpy.run_path(str(Path(__file__).with_name("check_remote_hit.py")))

# Exercise the exact focus monitor and native furniture predicate without Skyrim.
focus_header=(Path(sys.argv[1])/"Code/client/FocusTiming.h").resolve()
matches=function((focus_header.parent/"Components/InterpolationComponent.h").read_text(),"bool Matches(")
assert relay.index("animation->ActionsReplayCache.Clear()")<relay.index("Serialize(m_world, entity")
furn=(focus_header.parent/"Games/NativeFurniture.h").read_text()
with tempfile.TemporaryDirectory() as tmp:
    source=Path(tmp)/"focus.cpp"
    source.write_text('#include "FocusTiming.h"\n'+r"""
#include <cassert>
enum class FormType{Chair=40,Actor=62};
struct Base{FormType formType;};
struct TESObjectREFR{
    Base* baseForm; int* parentCell; uint32_t formID;
    static TESObjectREFR* GetByHandle(unsigned n){
        static Base f{FormType::Chair},a{FormType::Actor};
        static int cell;
        static TESObjectREFR chair{&f,&cell,44},horse{&a,&cell,55};
        return n==1?&chair:n==2?&horse:nullptr;
    }
    bool IsDeleted(){return false;} bool IsDisabled(){return false;}
};
struct Mid{struct{struct{unsigned iBits;}handle;}occupiedFurniture;};
struct Proc{Mid* middleProcess;};
struct Actor{Proc* currentProcess;struct{unsigned flags1;}actorState;int* parentCell;
    bool remote=true,player=false,dead=false;
    Actor* GetExtension(){return this;} bool IsRemote()const{return remote;}
    bool IsPlayer()const{return player;} bool IsDead()const{return dead;}
};
struct Area{unsigned Interior,Space;bool OutsideArea;
"""+matches+"};\n"+furn[furn.index("namespace NativeFurniture"):]+r"""
int main(){
    Area area{12,0,false};
    assert(area.Matches(12,0)&&!area.Matches(13,0)&&!area.Matches(12,42));
    area={0,42,false};
    assert(area.Matches(13,42)&&!area.Matches(13,43)&&!area.Matches(13,0));
    area.OutsideArea=true;assert(!area.Matches(13,42));
    Mid mid{};Proc proc{&mid};Actor actor{&proc,{7u<<14},TESObjectREFR::GetByHandle(1)->parentCell};
    mid.occupiedFurniture.handle.iBits=1;
    assert(NativeFurniture::Occupied(&actor)==44);
    assert(!NativeFurniture::SuppressLocomotion(&actor));
    actor.actorState.flags1=3u<<14;
    assert(NativeFurniture::Occupied(&actor)==44);
    mid.occupiedFurniture.handle.iBits=2;
    assert(!NativeFurniture::Occupied(&actor));
    actor.actorState.flags1=0;mid.occupiedFurniture.handle.iBits=1;
    assert(!NativeFurniture::Occupied(&actor));
    assert(NativeFurniture::SuppressLocomotion(&actor));
    actor.dead=true;assert(!NativeFurniture::SuppressLocomotion(&actor));
    actor.player=true;assert(NativeFurniture::SuppressLocomotion(&actor));
    actor.remote=false;assert(!NativeFurniture::SuppressLocomotion(&actor));
    using namespace FocusTiming;
    for(int test=0;test<6;++test){
        Monitor m;Events=0;
        auto sample=[&](float scale,float ratio){return m.Sample(Events.load(),.016,.016f*ratio,.016f,scale,scale);};
        for(int i=0;i<30;++i)assert(!sample(test==1?2:1,1));
        if(test!=2){Notify(false);if(test!=5)assert(!sample(2,2));Notify(true);}
        int fixes=0;
        for(int i=0;i<60;++i)fixes+=sample(test==3?.5f:2.f,test==4?1.f:2.f);
        assert(fixes==(test==0||test==5));
    }
}
""")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-I",str(focus_header.parent),str(source),"-o",tmp+"/focus"],check=True)
    subprocess.run([tmp+"/focus"],check=True)
print("PASS focus transition and native furniture identification")

# Exercise the production registration, replacement and release branches with
# the two origins from Exports.zip. A local FF id is scoped to its creator.
create=function(server,"void CharacterService::CreateCharacter(")
retire=function(server,"void CharacterService::OnCharacterRemoveEvent(")
handoff=function(server,"void CharacterService::TransferToNextOwner(")
def segment(text,start,end):
    a=text.index(start)
    return text[a:text.index(end,a)]
assert "->Delete()" not in function(character,"void CharacterService::OnConnected(")
assert "pActor->IsTemporary() && pActor->GetExtension()->IsRemote()" in character
code=r"""
#include <cassert>
#include <limits>
#include <map>
#include <cstdint>
#include <type_traits>
struct Player{unsigned id;unsigned GetId(){return id;}};
struct OwnerComponent{Player* p; Player* GetOwner()const{return p;}};
struct CharacterComponent{unsigned TransientRef{};};
struct GameId{unsigned ModId,BaseId;};
struct Request{GameId ReferenceId;bool IsMount,IsPlayerSummon;unsigned Cookie;};
struct Packet{Player* pPlayer;};
struct AssignCharacterResponse{unsigned Cookie;bool Owner;};
struct CharacterRemoveEvent{unsigned ServerId;explicit CharacterRemoveEvent(unsigned id):ServerId(id){}};
struct World{static unsigned ToInteger(unsigned id){return id;}};
struct Sim{
 struct TransientBinding{unsigned Entity,Cookie;};
 std::map<std::pair<unsigned,unsigned>,TransientBinding> m_transientActors;
 std::map<unsigned,CharacterComponent> actors;
 std::map<unsigned,OwnerComponent> owners;
 unsigned seq=0,replyId=0;
 void PopulateAssignmentResponse(unsigned id,AssignCharacterResponse&){replyId=id;}
 void SendAssignment(Player&,AssignCharacterResponse&,bool){}
 Sim& GetDispatcher(){return *this;}
 template<class T> T* try_get(unsigned n){
  if constexpr(std::is_same_v<T,OwnerComponent>)return owners.count(n)?&owners.at(n):nullptr;
  else return actors.count(n)?&actors.at(n):nullptr;
 }
 template<class T> T& get(unsigned n){return *try_get<T>(n);}
 void trigger(CharacterRemoveEvent e){
  auto& view=*this; auto it=&e.ServerId;
  auto* character=try_get<CharacterComponent>(*it);
  if(!character)return;
 """+segment(retire,"if (character && character->TransientRef)","        RuntimeDiagnostics::RecordLazy")+r"""
  }
  owners.erase(*it);actors.erase(*it);
 }
 void assign(Player* p,Request message){
  Packet acMessage{p};auto& m_world=*this;auto gameId=message.ReferenceId;
 """+segment(create,"const auto isTemporary =","    const auto cEntity = m_world.create();")+r"""
  const auto cEntity=++seq;owners[cEntity]={p};auto& characterComponent=actors[cEntity];
 """+segment(create,"if (transient)\n    {\n        characterComponent.TransientRef","        RuntimeDiagnostics::RecordLazy")+r"""
  }
 }
 bool transferred=false;
 void release(unsigned aEntity){
  auto& m_world=*this;if(!actors.count(aEntity))return;
  auto characterComponent=actors.at(aEntity);
 """+segment(handoff,"if (characterComponent.TransientRef)","    for (Player* pPlayer")+r"""
  transferred=true;
 }
};
int main(){
 Sim s;Player a{2},b{3};Request deer{{~0u,0x140d},false,false,1};
 s.assign(&a,deer);s.assign(&a,deer);assert(s.seq==1&&s.replyId==1);
 s.assign(&b,deer);++deer.ReferenceId.BaseId;s.assign(&a,deer);
 assert(s.actors.size()==3);--deer.ReferenceId.BaseId;
 for(unsigned i=2;i<=2545;++i){
  auto old=s.m_transientActors.at({2,0xff00140d}).Entity;
  deer.Cookie=i;s.assign(&a,deer);s.release(old);
  assert(s.actors.size()==3&&s.actors.count(2)&&s.actors.count(3)&&!s.transferred);
 }
 s.release(s.seq);s.release(2);s.release(3);
 assert(!s.transferred&&s.actors.empty()&&s.m_transientActors.empty());
 for(auto other:{Request{{0,42},false,false,1},Request{{~0u,43},true,false,1},Request{{~0u,44},false,true,1}}){
  s.transferred=false;s.assign(&a,other);s.release(s.seq);assert(s.transferred);
 }
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"transient.cpp";src.write_text(code)
    exe=Path(d)/"transient"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS temporary actors: 2545 registrations, replay, late release, source isolation and handoff exclusions")
