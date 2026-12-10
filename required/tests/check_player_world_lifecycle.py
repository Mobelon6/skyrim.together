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
