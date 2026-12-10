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
    template<class... T>View view()const{return {assigned?std::vector<unsigned>{0x14}:std::vector<unsigned>{0x20}}};}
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
