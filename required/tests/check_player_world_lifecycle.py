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
