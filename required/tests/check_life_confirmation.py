"""Exercise the production probe, owner reply and replica correction with two NPC simulations."""
from pathlib import Path
import subprocess,sys,tempfile
root=Path(sys.argv[1],'Code')
client=(root/'client/Services/Generic/ActorValueService.cpp').read_text()
server=(root/'server/Services/ActorValueService.cpp').read_text()
actor=(root/'client/Games/Skyrim/Actor.cpp').read_text()
def body(src,signature,upper=None):
    start=src.index(signature)
    return src[start:src.index(upper,start) if upper else len(src)]
pre=r"""
#include <cassert>
#include <cstdint>
#include <chrono>
#include <optional>
#include <vector>
using namespace std::chrono_literals;
struct RequestNpcLifeCheck{unsigned Id{},OwnershipEpoch{};};
struct NotifyNpcLifeCheck{unsigned Id{},OwnershipEpoch{};};
struct RequestDeathStateChange{unsigned Id{},OwnershipEpoch{};bool IsDead{};};
struct NotifyDeathStateChange{unsigned Id{},OwnershipEpoch{};bool IsDead{};};
"""
sv=r"""
namespace entt{using entity=unsigned;}
struct CellIdComponent{unsigned world{};bool IsInRange(const CellIdComponent& other,bool)const{return world==other.world;}};
struct Player{CellIdComponent cell{1};std::vector<NotifyNpcLifeCheck> sent;
 auto&GetCellComponent(){return cell;}void Send(NotifyNpcLifeCheck n){sent.push_back(n);}};
struct OwnerComponent{Player*p{};unsigned OwnershipEpoch=4;auto*GetOwner()const{return p;}};
struct World{OwnerComponent owner;CellIdComponent cell{1};bool valid(unsigned id){return id==8;}
 template<class T>T*try_get(unsigned){if constexpr(std::is_same_v<T,OwnerComponent>)return &owner;else return &cell;}};
template<class T>struct PacketEvent{Player*pPlayer;T Packet;};
struct ActorValueService{World&m_world;void OnLifeCheck(const PacketEvent<RequestNpcLifeCheck>&)const noexcept;};
"""
svtest=r"""
int main(){Player owner,guest;World w;w.owner.p=&owner;ActorValueService s{w};
 auto query=[&](Player&p,unsigned id,unsigned epoch){s.OnLifeCheck({&p,{id,epoch}});};
 query(owner,8,4);query(guest,8,3);query(guest,8,0);query(guest,7,4);
 guest.cell.world=2;query(guest,8,4);assert(owner.sent.empty());
 guest.cell.world=1;query(guest,8,4);assert(owner.sent.size()==1&&owner.sent[0].Id==8&&owner.sent[0].OwnershipEpoch==4);
}
"""
cl=r"""
namespace entt{using entity=unsigned;}
struct OverlayService{static bool NonlethalOpponent(unsigned){return false;}static void CheckRevivedReplica(unsigned){}};
struct ActorExtension{bool IsRemote(){return !player;}bool player{};bool IsPlayer(){return player;}};
struct Actor{ActorExtension ex;bool dead=true,loaded=true;int resets{},resurrects{},positionUpdates{},kills{};
 auto*GetExtension(){return &ex;}bool IsDead(){return dead;}bool GetNiNode(){return loaded;}
 void Resurrect(bool resetInv){assert(!resetInv);dead=false;++resurrects;}void Update3DPosition(bool warp){assert(warp);++positionUpdates;}
 void Respawn(){++resets;}void Kill(){++kills;dead=true;}void RestoreRemoteLife()noexcept;
 unsigned formID=44;
};
Actor actor;
struct TESForm{static Actor*GetById(unsigned id){return id==44?&actor:nullptr;}};
template<class T>T*Cast(Actor*a){return a;}
struct FormIdComponent{unsigned Id=44;};struct PlayerComponent{};
struct RemoteComponent{unsigned ConfirmedCorpseEpoch{},OwnershipEpoch=4,Id=8;std::chrono::steady_clock::time_point NextLifeCheck{};};
struct WaitingFor3D{std::optional<NotifyDeathStateChange> PendingDeathState;};
struct World{FormIdComponent f;RemoteComponent r;WaitingFor3D wait;bool waiting{},player{},owner{};
 template<class T>T*try_get(unsigned){if constexpr(std::is_same_v<T,FormIdComponent>)return &f;else return waiting?&wait:nullptr;}
 template<class T>T&get(unsigned){return r;}
 template<class T>bool all_of(unsigned){return false;}
 template<class... T>bool any_of(unsigned){return waiting||player;}
};
namespace Utils{std::optional<unsigned>FindEntityByServerId(unsigned id){return id==8?std::optional<unsigned>(id):std::nullopt;}}
struct OwnershipSystem{
 static std::optional<unsigned>AcceptOwnerUpdate(World&w,unsigned id,unsigned epoch){return w.owner&&epoch==w.r.OwnershipEpoch?Utils::FindEntityByServerId(id):std::nullopt;}
 static std::optional<unsigned>AcceptRemoteUpdate(World&w,unsigned id,unsigned epoch){return !w.owner&&epoch==w.r.OwnershipEpoch?Utils::FindEntityByServerId(id):std::nullopt;}
};
namespace spdlog{template<class...T>void info(T...){}}
struct Transport{std::vector<RequestNpcLifeCheck> probes;std::vector<RequestDeathStateChange> replies;
 void Send(RequestDeathStateChange n){replies.push_back(n);}void Send(RequestNpcLifeCheck n){probes.push_back(n);}};
struct ActorValueService{World&m_world;Transport&m_transport;
 void OnLifeCheck(const NotifyNpcLifeCheck&)const noexcept;void OnDeathStateChange(const NotifyDeathStateChange&)const noexcept;
 void Observe(bool dead,std::chrono::steady_clock::time_point now){
 auto&remote=m_world.r;unsigned entity=8;
"""
probe=body(client,'        const bool confirmedDead =','        if (dead != remote.ObservedDead')
cltest=r"""
int main(){
 World w;Transport network;ActorValueService s{w,network};
 auto t=std::chrono::steady_clock::time_point{}+1s;
 s.Observe(true,t);s.Observe(true,t+500ms);assert(network.probes.empty());
 s.Observe(true,t+1s);s.Observe(true,t+2s);assert(network.probes.size()==1);
 w.owner=true;actor.dead=false;s.OnLifeCheck({8,3});assert(network.replies.empty());
 s.OnLifeCheck({8,4});assert(network.replies.size()==1&&!network.replies.back().IsDead);
 w.owner=false;actor.dead=true;s.OnDeathStateChange({8,3,false});assert(actor.dead);
 s.OnDeathStateChange({8,4,false});s.OnDeathStateChange({8,4,false});
 assert(!actor.dead&&actor.resurrects==1&&actor.positionUpdates==1&&!actor.resets);
 s.OnDeathStateChange({8,4,true});assert(actor.dead&&w.r.ConfirmedCorpseEpoch==4);
 s.Observe(true,t+10s);assert(network.probes.size()==1);
 s.Observe(false,t+10s);s.Observe(false,t+11s);assert(network.probes.size()==2&&w.r.ConfirmedCorpseEpoch==4);
 w.r.OwnershipEpoch=5;s.Observe(true,t+11s);assert(network.probes.size()==2);
 s.Observe(false,t+12s);w.waiting=true;s.Observe(true,t+14s);assert(network.probes.size()==2);
 s.OnDeathStateChange({8,5,false});assert(w.wait.PendingDeathState.has_value()&&actor.dead);
 w.waiting=false;actor.ex.player=true;s.OnDeathStateChange({8,5,false});assert(actor.dead);
}
"""
tests={'server':sv+body(server,'void ActorValueService::OnLifeCheck(')+svtest,
       'client':cl+probe+'}};\n'+body(actor,'void Actor::RestoreRemoteLife()','void Actor::Respawn()')+
                body(client,'void ActorValueService::OnDeathStateChange(')+cltest}
with tempfile.TemporaryDirectory() as td:
    for side,src in tests.items():
        exe=Path(td,side);subprocess.run(['g++','-std=c++20','-I',str(Path(sys.argv[1],'Code/client')),'-Wall','-Werror','-x','c++','-','-o',str(exe)],input='#include "Games/ReplicaPose.h"\n'+pre+src,text=True,check=True)
        subprocess.run([str(exe)],check=True)
print('PASS observed corpse debounce, ownership/range, authoritative living/dead reply, engine reset exclusion and unloaded actors')

# A native life-state change can refill health. Measure after that change
# and verify the actual item effect and in-place recovery on the client.
party_trade=(root/'client/Services/Generic/PartyTrade.cpp').read_text()
player_service=(root/'client/Services/Generic/PlayerService.cpp').read_text()
native=body(party_trade,'bool ApplyRescueNative(', '\n}\n}\n')+'\n}\n'
rise=body(player_service,'bool PlayerService::RiseFromBleedout(', 'bool PlayerService::InRescueCombat(')
run=body(player_service,'void PlayerService::RunRespawnUpdates()', 'void PlayerService::RunPostDeathUpdates()')
assert run.index('if (InRescueCombat(*pPlayer))') < run.index('RescueMaxHealth(*pPlayer)*0.20f')
assert 'cNow-m_peaceSince>=10s' in run
assert run.index('if (OverlayService::IsNativeBrawlActive())') < run.index('if (!m_fallObserved)')
assert run.index('if (pPlayer->actorState.IsBleedingOut()) return;') < run.index('if (!m_fallObserved)')
assert run.index('pPlayer->SetNoBleedoutRecovery(false);') < run.index('if (!m_fallObserved)')
assert 'if (m_returnRequested)' in run and 'cNow >= m_respawnDeadline' not in run
assert 'Interaction::PartyWipe' not in (root/'server/Services/PartyService.cpp').read_text()

recovery=r"""
#include <cassert>
#include <cmath>
#include <cstdint>
#include <climits>
#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>
struct World {};
struct TESForm {static TESForm* GetById(uint32_t){static TESForm form;return &form;}};
struct AlchemyItem {};
struct TESBoundObject {};
struct ExtraDataList {};
struct ActorValueInfo {static constexpr int kHealth=0;};
struct ActorState {
 uint32_t flags1=8u<<21;
 bool IsBleedingOut()const{return flags1==(8u<<21);}
};
struct Actor {
 explicit Actor(void** entries):table(entries){}
 void** table;
 ActorState actorState;
 float health{},max=150.f,effect=25.f;
 int uses{},rises{},count{};
 bool lock=true;
 bool currentProcess=true,loaded=true;
 struct Graph { bool IsReady()const{return true;} } animationGraphHolder;
 bool GetNiNode()const{return loaded;}
 float GetActorValue(int)const{return health;}
 bool IsDead()const{return false;}
 void SetNoBleedoutRecovery(bool b){lock=b;if(!b&& !actorState.IsBleedingOut())health=max;}
 int GetItemCountInInventory(TESForm*)const{return count;}
 void AddObjectToContainer(TESBoundObject*,void*,int n,void*){count+=n;}
 void RemoveItem(TESBoundObject*,int n,int,void*,void*){count-=n;}
};
using PlayerCharacter=Actor;
struct PlayerService {
 static bool SetRescueLifeState(Actor& a,uint32_t state){
   a.actorState.flags1=state<<21;
   if(!state)a.health=a.max; // engine side effect from the game report
   return true;
 }
 static bool SetRescueHealth(Actor& a,float target){a.health=target;return true;}
 static float RescueMaxHealth(const Actor& a){return a.max;}
 static void FinishRescueGetUp(Actor& a){++a.rises;}
 bool RiseFromBleedout(Actor&,float) noexcept;
};
struct VersionDb {static VersionDb Get(){return {};} std::string_view GetLoadedVersionString(){return "1.6.1170.0";}};
struct ITEM_REMOVE_REASON {static constexpr int kRemove=0;};
struct ScopedInventoryOverride {~ScopedInventoryOverride(){}};
struct ScopedSpellCastOverride {~ScopedSpellCastOverride(){}};
namespace spdlog {template<class...T>void info(const char*,T...){}}
std::optional<int64_t> ReceiptCount(World&,Actor& a,std::pair<uint32_t,int>,bool){return a.count;}
template<class T>T* Cast(TESForm*){static T t;return &t;}
bool RescueEligible(TESForm*){return true;}
void* table[0x110];
template<class T>T* Address(int){return reinterpret_cast<T*>(table);}
bool Consume(Actor* a,AlchemyItem*,ExtraDataList*){
 assert(a->health==1.f&&!a->actorState.IsBleedingOut()&&!a->lock);
 --a->count;++a->uses;
 a->health=std::min(a->max,a->health+a->effect);
 return true;
}
"""+native+rise+r"""
int main(){
 table[0x10F]=reinterpret_cast<void*>(&Consume);
 World w;
 PlayerService service;
 Actor potion(table);
 assert(ApplyRescueNative(w,potion,1,1,0));
 assert(potion.health==25.f&&potion.uses==1&&potion.rises==1&&!potion.count);
 Actor food(table);food.effect=5.f;
 assert(ApplyRescueNative(w,food,1,1,0));
 assert(food.health==5.f&&food.rises==1&&!food.count);
 Actor delayed(table);delayed.effect=0;
 assert(ApplyRescueNative(w,delayed,1,1,0));
 assert(delayed.health==0.f&&delayed.actorState.IsBleedingOut()&&delayed.lock&&!delayed.rises);
 delayed.health=2.f;
 assert(service.RiseFromBleedout(delayed,delayed.health));
 assert(delayed.health==2.f&&delayed.rises==1&&!delayed.actorState.IsBleedingOut());
 Actor peace(table);
 assert(service.RiseFromBleedout(peace,PlayerService::RescueMaxHealth(peace)*.2f));
 assert(peace.health==30.f&&peace.rises==1&&!peace.actorState.IsBleedingOut());
 Actor unloaded(table);unloaded.loaded=false;
 assert(!service.RiseFromBleedout(unloaded,30.f));
 assert(unloaded.actorState.IsBleedingOut()&&unloaded.health==0.f&&!unloaded.rises);
}
"""
with tempfile.TemporaryDirectory() as td:
    path=Path(td)
    (path/'essential_recovery.cpp').write_text(recovery)
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror',str(path/'essential_recovery.cpp'),'-o',str(path/'essential_recovery')],check=True)
    subprocess.run([str(path/'essential_recovery')],check=True)
print('PASS essential recovery: full-health state transition, native potion and food, delayed effect, post-combat 20%')

# Run the production branches on a deterministic clock. Ordinary combat
# clears the peace interval. A scripted loss remains native even when the
# finishing fragment stops the quest before the player stands.
brawl_guard=body(run,'    if (OverlayService::IsNativeBrawlActive())',
                '    if (!pPlayer->actorState.IsBleedingOut())')
peace_timer=body(run,'        if (InRescueCombat(*pPlayer))',
                '        if (m_waitingRescue && !alone && cNow')
timed_recovery=r"""
#include <cassert>
#include <chrono>
#include <cstdint>
using namespace std::chrono_literals;
using Clock=std::chrono::steady_clock;
struct ActorValueInfo {static constexpr int kHealth=0;};
struct Player {
 struct State {bool down{};bool IsBleedingOut()const{return down;}} actorState;
 bool locked=true;
 unsigned changes{};
 float health{},max=150.f;
 void SetNoBleedoutRecovery(bool b){locked=b;++changes;}
 float GetActorValue(int)const{return health;}
};
struct OverlayService {
 static inline bool native{};
 static bool IsNativeBrawlActive(){return native;}
 bool shown=true;
 void ShowRescueReturn(bool b){shown=b;}
};
struct World {OverlayService overlay;OverlayService& GetOverlayService(){return overlay;}};
struct Transport {unsigned GetLocalPlayerId()const{return 1;}};
namespace spdlog{template<class...T>void info(const char*,T...){}}
struct Service {
 bool m_nativeBrawl{};
 bool m_waitingRescue=true,m_returnRequested=true,m_returnOffered=true,m_healPending=true,m_fallObserved=true;
 unsigned m_rescueToken=3,ends{},pass{};
 bool combat=false;
 World m_world;
 Transport m_transport;
 Clock::time_point m_peaceSince{};
 void ReportRescueState(bool down){assert(!down);++ends;}
 bool InRescueCombat(Player&){return combat;}
 float RescueMaxHealth(Player& p){return p.max;}
 bool RiseFromBleedout(Player& p,float h){p.health=h;p.actorState.down=false;return true;}
 void guard(Player* pPlayer){
"""+brawl_guard+r"""
   ++pass;
 }
 void tick(Player* pPlayer,Clock::time_point cNow){
"""+peace_timer+r"""
 }
};
int main(){
 Service s;Player actor;
 OverlayService::native=true;
 s.guard(&actor);
 assert(!actor.locked&&actor.changes==1&&s.m_nativeBrawl&&s.ends==1&&!s.m_waitingRescue&&!s.m_healPending&&!s.pass&&!s.m_world.overlay.shown);
 actor.actorState.down=true;
 s.guard(&actor);
 OverlayService::native=false;
 s.guard(&actor);
 assert(!s.pass&&s.m_nativeBrawl&&!actor.locked&&actor.health==0.f);
 actor.actorState.down=false;
 s.guard(&actor);
 assert(s.pass==1&&!s.m_nativeBrawl&&actor.locked&&actor.changes==2);

 actor.actorState.down=true;
 auto start=Clock::time_point{}+1s;
 s.tick(&actor,start);s.tick(&actor,start+9s);
 assert(actor.actorState.down&&actor.health==0);
 s.combat=true;s.tick(&actor,start+9500ms);
 assert(s.m_peaceSince==Clock::time_point{});
 s.combat=false;s.tick(&actor,start+10s);s.tick(&actor,start+19999ms);
 assert(actor.actorState.down&&actor.health==0);
 s.tick(&actor,start+20s);
 assert(!actor.actorState.down&&actor.health==30.f);
}
"""
with tempfile.TemporaryDirectory() as td:
    path=Path(td)
    (path/'timed_recovery.cpp').write_text(timed_recovery)
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror',str(path/'timed_recovery.cpp'),'-o',str(path/'timed_recovery')],check=True)
    subprocess.run([str(path/'timed_recovery')],check=True)
print('PASS brawl recovery remains native through standing and normal recovery requires 10 continuous seconds out of combat')
