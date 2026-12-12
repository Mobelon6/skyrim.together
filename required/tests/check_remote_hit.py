"""Run the receiving client's actual health handler with divergent local/owner HP and repeat delivery."""
from pathlib import Path
import subprocess
import sys
import tempfile

src = Path(sys.argv[1], 'Code/client/Services/Generic/ActorValueService.cpp').read_text()
start = src.index('void ActorValueService::OnHealthChangeBroadcast(')
finish = src.index('void ActorValueService::OnActorValueChanges(', start)
handler = src[start:finish]
mock = r"""
#include <algorithm>
#include <cmath>
namespace fmt{template<class...T>int format(T...){return 1;}}
namespace RuntimeDiagnostics{template<class F>void RecordLazy(const char*,F f){f();}}
#include <cassert>
#include <cstdint>
#include <optional>
struct NotifyHealthChangeBroadcast {unsigned Id, OwnershipEpoch;float DeltaHealth; bool KeepAlive;};
struct CharacterService {static inline bool brawl{};static bool IsNativeBrawlOpponent(unsigned){return brawl;}};
struct ActorExtension {
  enum class ReconciliationStage{None};
  ReconciliationStage Reconciliation=ReconciliationStage::None;
  bool player{}, remote{};
  bool IsRemote()const{return remote;}
  bool IsPlayer()const{return player;}
};
struct ActorValueInfo {enum {kHealth};};
struct ActorValueOwner {enum class ForceMode {DAMAGE};};
struct Actor {
  unsigned formID=7;ActorExtension ext;
  float hp=3;
  bool dead=false,essential=false;
  bool IsEssential()const{return essential;}
  bool IsDeleted()const{return false;}bool IsDisabled()const{return false;}
  bool IsStillLoading()const{return false;}bool GetNiNode()const{return true;}
  struct State{bool IsBleedingOut()const{return true;}}actorState;
  int kills=0,writes=0;
  ActorExtension* GetExtension(){return &ext;}
  float GetActorValue(int)const{return hp;}
  void ForceActorValue(ActorValueOwner::ForceMode,int,float val){hp=val;++writes;}
  bool IsDead()const{return dead;}
  void Kill(){++kills;dead=true;}
};
Actor npc;
namespace Utils {
std::optional<int> FindEntityByServerId(unsigned id){return id==9?std::optional<int>(0):std::nullopt;}
template<typename T>T* GetByServerId(unsigned){return &npc;}
}
struct LocalComponent{};struct WaitingFor3D{};
struct World{
 template<class T>bool any_of(int)const{return false;}
 template<class T>bool all_of(int)const{return !npc.ext.remote;}
};
struct OwnershipSystem {static unsigned GetOwnershipEpoch(World,int){return 7;}};
struct ActorValueService {World m_world;
mutable int samples=0;void PublishNpcLife(Actor&,unsigned,unsigned)const{++samples;}void OnHealthChangeBroadcast(const NotifyHealthChangeBroadcast&)const noexcept;};
"""
cases = r"""
int main(){
    ActorValueService receiver;
    const auto hit=[&](float damage,bool keepAlive,unsigned epoch=7){receiver.OnHealthChangeBroadcast({9,epoch,damage,keepAlive});};
    CharacterService::brawl=true;hit(-20,false);assert(npc.hp==1&&!npc.dead);CharacterService::brawl=false;
    npc=Actor{};hit(-12,true,6);assert(!npc.writes);
    hit(-12,true);assert(npc.hp==1&&!npc.kills);
    npc.hp=.3f;hit(-12,true);assert(npc.hp==.3f);
    npc=Actor{};npc.essential=true;hit(-12,false);assert(npc.hp==1&&!npc.kills);
    npc=Actor{};int before=receiver.samples;
    hit(-5,false);assert(npc.dead&&npc.kills==1&&receiver.samples==before+1);
    hit(-5,false);assert(npc.kills==1&&npc.writes==1);
    npc=Actor{};npc.hp=0;hit(-1,false);assert(npc.dead);
    npc=Actor{};npc.ext.remote=true;hit(-12,false);assert(!npc.kills && npc.hp==3);
    npc=Actor{};npc.ext.player=true;hit(-12,false);assert(!npc.kills);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp, 'receive')
    subprocess.run(['g++','-std=c++20','-Wall','-Werror','-x','c++','-','-o',str(exe)],
                   input=mock+handler+cases,text=True,check=True)
    subprocess.run([str(exe)],check=True)
print("PASS receiving actor health after a nonlethal hit, stale ownership and ordinary death")

movement = Path(sys.argv[1], 'Code/client/Services/Generic/CharacterService.cpp').read_text()
start = movement.index('        movement.NativeBrawl=IsNativeBrawlOpponent(')
end = movement.index('        movement.NativeFollower=',start)
probe = mock.replace('bool IsBleedingOut()', 'bool IsWeaponDrawn()const{return true;}bool IsBleedingOut()') + r"""
struct Sample{bool NativeBrawl{},ConfirmedDead{},BleedingOut{},Drawn{};};
Sample sample(Actor* pActor,Actor* pPlayer){
    Sample movement;
    auto IsNativeBrawlOpponent=CharacterService::IsNativeBrawlOpponent;
""" + movement[start:end] + r"""
    return movement;
}
int main(){
    Actor player;
    assert(sample(&player,&player).BleedingOut);
    auto normal=sample(&npc,&player);
    assert(!normal.BleedingOut&&normal.Drawn&&!normal.ConfirmedDead);
    npc.essential=true;assert(sample(&npc,&player).BleedingOut);
    npc.essential=false;CharacterService::brawl=true;
    assert(sample(&npc,&player).BleedingOut);
    npc.dead=true;auto dead=sample(&npc,&player);
    assert(dead.ConfirmedDead&&!dead.BleedingOut&&!dead.Drawn);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp, 'movement')
    subprocess.run(['g++','-std=c++20','-Wall','-Werror','-x','c++','-','-o',str(exe)],
                   input=probe,text=True,check=True)
    subprocess.run([str(exe)],check=True)
print("PASS native bleedout scope and death precedence")
