"""Run the actual dialogue hooks with a minimal engine/world fixture."""
from pathlib import Path
import subprocess
import sys
import tempfile

source=(Path(sys.argv[1])/"Code/client/Games/Misc/MenuTopicManager.cpp").read_text(encoding="utf-8")
def extract(signature):
    start=source.index(signature)
    i=source.index("{",start)
    end=i+1
    depth=1
    while depth:
        depth+=(source[end]=="{")-(source[end]=="}")
        end+=1
    return source[start:end]+"\n"

fixture=r"""
#include <cassert>
#include <cstdint>
#include <string>
#include <vector>
using String=std::string;
#define TP_SKYRIM_1_6_1170
#define TP_MAKE_THISCALL(name,type,...) name(type* apThis,__VA_ARGS__)
namespace TiltedPhoques {template<class Fn,class... Args>auto ThisCall(Fn fn,Args... args){return fn(args...);}}
namespace NativeTrade {
struct DialogueScope{explicit DialogueScope(unsigned form){assert(form==12);}};
unsigned queued{};
bool IsTradeOption(uint32_t quest,uint32_t info){return quest==444&&info==555;}
void QueueDialogueTrade(uint32_t handle,uint32_t form){assert(handle==22&&form==12);++queued;}
}
struct TESForm {uint32_t formID{};};
struct TESObjectREFR:TESForm {
    static inline TESObjectREFR* current{};
    static TESObjectREFR* GetByHandle(uint32_t){return current;}
    uint32_t GetHandle()const{return formID;}
    bool deleted{},disabled{},loading{};
    bool IsDeleted()const{return deleted;}
    bool IsDisabled()const{return disabled;}
    bool IsStillLoading()const{return loading;}
};
struct TESQuest:TESForm {};
struct TESTopicInfo:TESForm {bool hire{};};
bool IsNativeHireOption(const TESTopicInfo* info){return info&&info->hire;}
struct UI {
    static UI* Get(){static UI u;return &u;}
    bool GetMenuOpen(const char*)const{return true;}
};
using BSFixedString=const char*;
struct MenuTopicManager {
    struct Option {const char* text{};TESTopicInfo* info{};TESQuest* quest{};};
    std::vector<Option*>* pOptions{};
    struct {struct {uint32_t iBits{};} handle;} speaker;
    bool menuOpen=true;
    static inline MenuTopicManager* current{};
    static MenuTopicManager* Get(){return current;}
    bool IsCurrentSpeaker(uint32_t)const{return true;}
    bool ResumeNativeHire(uint32_t,uint32_t)noexcept;
};
struct Service {
    int observations{},choices{},begins{},cancels{},hires{};
    bool foreign{},defer{},pending{};
    int hireCancels{};
    void ObserveNativeDialogue(){++observations;}
    bool IsForeignFollower(uint32_t)const{return foreign;}
    bool BeginNativeHire(uint32_t,uint32_t){++hires;pending=defer;return defer;}
    void CancelNativeHire(){if(pending){pending=false;++hireCancels;}}
    uint32_t BeginDialogueOutcome(uint32_t,uint32_t,uint32_t){++begins;return 7;}
    void PublishAcceptedDialogue(const String& text){assert(text=="line");++choices;}
    void CancelDialogueOutcome(uint32_t t){assert(t==7);++cancels;}
};
struct Transport{bool online=true;bool IsOnline()const{return online;}};
struct Runner{uint64_t ticket=2;uint64_t WorldTicket()const{return ticket;}bool AllowsWorldTicket(uint64_t t)const{return t==ticket&&!(t&1);}};
struct World {
    static inline bool exists=true;
    bool loading{},gameThread=true;
    Transport transport;Runner runner;Service service;
    static bool Exists(){return exists;}
    static World& Get(){assert(exists);static World w;return w;}
    bool IsLoadingSave()const{return loading;}
    bool IsGameThread()const{return gameThread;}
    Transport& GetTransport(){return transport;}
    Runner& GetRunner(){return runner;}
    Service& GetCharacterService(){return service;}
};
namespace Utils{void ShowHudMessage(const char*){}}
bool nativeResult=true,replaceWorld=false;
int calls{};
bool NativeOption(MenuTopicManager*,int32_t index){
    assert(index==0);++calls;
    if(replaceWorld)World::Get().runner.ticket+=2;
    return nativeResult;
}
auto RealPlayDialogueOption=&NativeOption;
struct TESConditionItem {
    enum class OpCode{kEqualTo};
    uint16_t function=74;void* params[2]{};uint8_t flags{},object{};float comparisonValue=1.f;
    OpCode GetOpCode()const{return OpCode::kEqualTo;}
};
struct FollowerConditionContext {TESObjectREFR* action;TESObjectREFR* target;TESQuest* quest;};
int conditions{};
bool NativeCondition(TESConditionItem*,FollowerConditionContext&){++conditions;return false;}
auto RealFollowerCondition=&NativeCondition;
"""
for signature in ("bool NativeDialogueOpen(", "bool DialogueWorldReady(", "bool DialogueWorldTicketReady(",
                  "bool MenuTopicManager::ResumeNativeHire(", "bool TP_MAKE_THISCALL(HookPlayDialogueOption,",
                  "bool TP_MAKE_THISCALL(HookFollowerCondition,"):
    fixture+=extract(signature)
fixture+=r"""
int main(){
    auto& w=World::Get();auto& s=w.service;
    TESObjectREFR npc;npc.formID=12;TESObjectREFR::current=&npc;
    TESTopicInfo info;info.formID=34;TESQuest quest;quest.formID=0x750BA;
    MenuTopicManager menu;MenuTopicManager::current=&menu;
    MenuTopicManager::Option option{"line",&info,&quest};std::vector<MenuTopicManager::Option*> options{&option};menu.pOptions=&options;
    TESForm global{0xBCC98};TESConditionItem condition;condition.params[0]=&global;
    FollowerConditionContext ctx{&npc,nullptr,&quest};
    s.foreign=true;
    World::exists=false;
    assert(HookPlayDialogueOption(&menu,0)&&calls==1&&!s.observations);
    assert(!menu.ResumeNativeHire(12,34)&&calls==1);
    assert(!HookFollowerCondition(&condition,ctx)&&conditions==1);
    World::exists=true;
    w.loading=true;
    assert(HookPlayDialogueOption(&menu,0)&&calls==2&&!s.observations);
    assert(!menu.ResumeNativeHire(12,34)&&!HookFollowerCondition(&condition,ctx)&&conditions==2);
    w.loading=false;w.transport.online=false;
    assert(HookPlayDialogueOption(&menu,0)&&calls==3&&!s.observations);
    assert(!HookFollowerCondition(&condition,ctx)&&conditions==3);
    w.transport.online=true;w.gameThread=false;
    assert(HookPlayDialogueOption(&menu,0)&&calls==4&&!s.observations);
    assert(!menu.ResumeNativeHire(12,34));
    w.gameThread=true;
    assert(HookFollowerCondition(&condition,ctx)&&conditions==3);
    assert(!HookPlayDialogueOption(&menu,0)&&calls==4&&s.observations==1);
    s.foreign=false;
    assert(HookPlayDialogueOption(&menu,0)&&calls==5&&s.choices==1&&s.begins==1);
    nativeResult=false;assert(!HookPlayDialogueOption(&menu,0)&&calls==6&&s.cancels==1);
    nativeResult=true;replaceWorld=true;
    assert(HookPlayDialogueOption(&menu,0)&&calls==7&&s.choices==1);
    replaceWorld=false;info.hire=true;s.defer=true;
    assert(!HookPlayDialogueOption(&menu,0)&&calls==7&&s.hires==1);
    npc.loading=true;assert(!menu.ResumeNativeHire(12,34)&&calls==7);npc.loading=false;
    option.quest=nullptr;assert(!menu.ResumeNativeHire(12,34)&&calls==7);option.quest=&quest;
    assert(menu.ResumeNativeHire(12,34)&&calls==8&&s.choices==2);
    replaceWorld=true;
    assert(menu.ResumeNativeHire(12,34)&&calls==9&&s.choices==2);
    replaceWorld=false;w.runner.ticket|=1;
    assert(HookPlayDialogueOption(&menu,0)&&calls==10&&s.choices==2);
    assert(!menu.ResumeNativeHire(12,34));
    // Selecting an ordinary option without quest metadata supersedes
    // any earlier reservation instead of silently resuming it later.
    w.runner.ticket+=1;replaceWorld=false;s.pending=true;option.quest=nullptr;
    assert(HookPlayDialogueOption(&menu,0)&&calls==11&&!s.pending&&s.hireCancels==1);
    option.quest=&quest;quest.formID=444;info.formID=555;menu.speaker.handle.iBits=22;
    assert(HookPlayDialogueOption(&menu,0)&&NativeTrade::queued==1);
    nativeResult=false;assert(!HookPlayDialogueOption(&menu,0)&&NativeTrade::queued==1);
    nativeResult=true;replaceWorld=true;assert(HookPlayDialogueOption(&menu,0)&&NativeTrade::queued==1);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"dialogue.cpp";src.write_text(fixture,encoding="utf-8")
    exe=Path(d)/"dialogue"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS native dialogue fallback, suspended/absent world, accepted/rejected choice, follower condition, hire and stale epoch")


# QA-01 E: real native dialogue actor admission and identity at outcome poll.
root=Path(sys.argv[1])/"Code/client"
character=(root/"Services/Generic/CharacterService.cpp").read_text()
def body(source,signature):
    i=source.index(signature);j=source.index("{",i);depth=1;k=j+1
    while depth:
        depth+=(source[k]=="{")-(source[k]=="}");k+=1
    return source[i:k]
admit=body(character,"bool ReadyDialogueActor(")
code=r"""
#include <cassert>
struct ActorExtension {
 enum class ReconciliationStage{None,Rebuilding};
 ReconciliationStage Reconciliation=ReconciliationStage::None;
 bool player{};bool IsPlayer()const{return player;}
};
struct Actor {
 bool deleted{},disabled{},loading{},dead{},node=true,hasExt=true;
 ActorExtension ext;
 bool IsDeleted()const{return deleted;}bool IsDisabled()const{return disabled;}
 bool IsStillLoading()const{return loading;}bool IsDead()const{return dead;}
 bool GetNiNode()const{return node;}ActorExtension* GetExtension(){return hasExt?&ext:nullptr;}
};
""" + admit + r"""
int main(){
 Actor actor;assert(ReadyDialogueActor(&actor)&&!ReadyDialogueActor(nullptr));
 actor.hasExt=false;assert(!ReadyDialogueActor(&actor));actor.hasExt=true;
 actor.deleted=true;assert(!ReadyDialogueActor(&actor));actor.deleted=false;
 actor.disabled=true;assert(!ReadyDialogueActor(&actor));actor.disabled=false;
 actor.loading=true;assert(!ReadyDialogueActor(&actor));actor.loading=false;
 actor.dead=true;assert(!ReadyDialogueActor(&actor));actor.dead=false;
 actor.node=false;assert(!ReadyDialogueActor(&actor));actor.node=true;
 actor.ext.player=true;assert(!ReadyDialogueActor(&actor));actor.ext.player=false;
 actor.ext.Reconciliation=ActorExtension::ReconciliationStage::Rebuilding;
 assert(!ReadyDialogueActor(&actor));actor.ext.Reconciliation=ActorExtension::ReconciliationStage::None;
 assert(ReadyDialogueActor(&actor));
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"dialogue_admission.cpp";src.write_text(code)
    exe=Path(d)/"dialogue_admission"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
poll=body(character,"void CharacterService::RunDialogueOutcomeUpdates(")
assert "Utils::GetByServerId<Actor>(m_outcome.Server)" in poll
assert poll.index("actor->formID!=m_outcome.Form")<poll.index("NativeRelationship(m_world,actor)")
voice=body((root/"Games/Skyrim/Actor.cpp").read_text(),"float TP_MAKE_THISCALL(HookSpeakSoundFunction,")
assert "extension && apName && *apName" in voice
assert "spdlog::debug" not in voice
subtitles=body((root/"Games/Misc/SubtitleManager.cpp").read_text(),"void TP_MAKE_THISCALL(HookShowSubtitle,")
assert "extension && !extension->IsPlayer()" in subtitles
assert "apSubtitleText && *apSubtitleText && isNpc" in subtitles
guard=body(character,"void CharacterService::TryClaimNativeGuardReaction(")
assert guard.index("IsForeignFollower(form->Id)")<guard.index("HasNativeGuardReaction(m_world,actor)")
follower=body(character,"void CharacterService::OnFollowerState(")
assert "m_world.get<RemoteComponent>(entity).GuardClaimEpoch=0;" in follower
print("PASS dialogue native readiness, current server actor identity, null voice/subtitle admission, guard rearm on follower release")

# Exercise the deferred handoff using the actual client code.
source=(Path(sys.argv[1])/"Code/client/Services/Generic/NativeTrade.cpp").read_text()
queue=r"""
#include <cassert>
#include <chrono>
#include <cstdint>
using namespace std::chrono_literals;
using Clock=std::chrono::steady_clock;
struct TESObjectREFR{
    uint32_t formID=12;
    static TESObjectREFR* GetByHandle(unsigned);
} target;
TESObjectREFR* TESObjectREFR::GetByHandle(unsigned h){return h==9?&target:nullptr;}
struct World{
    static World& Get(){static World w;return w;}
    unsigned ticket=1;bool online=true;
    World& GetRunner(){return *this;} World& GetTransport(){return *this;}
    unsigned WorldTicket(){return ticket;}bool AllowsWorldTicket(unsigned t){return ticket==t;}
    bool IsOnline(){return online;}bool IsLoadingSave(){return false;}
};
using BSFixedString=const char*;
struct UI{
    bool dialogue=true;
    static UI* Get(){static UI u;return &u;}
    bool GetMenuOpen(const char*){return dialogue;}
};
namespace RuntimeDiagnostics{template<class F>void RecordLazy(const char*,F f){f();}}
namespace fmt{template<class...T>int format(T...){return 1;}}
namespace Utils{void ShowHudMessage(const char*){}}
unsigned peer=2,activations=0;
bool ready=true;bool ReadyPlayer(){return ready;}
unsigned NearPeer(World&,TESObjectREFR*){return peer;}
bool TryActivate(TESObjectREFR* p){assert(p==&target);++activations;return true;}
struct Trade{unsigned Session{},Peer{};bool RequestPending{},Closing{},Incoming{};}trade;
""" + extract("struct DialogueRequest") + "; DialogueRequest dialogueRequest{};\n" + extract("void QueueDialogueTrade(") + extract("static void UpdateDialogue(") + r"""
int main(){
    auto& w=World::Get();
    QueueDialogueTrade(9,12);UpdateDialogue(w);assert(!activations);
    UI::Get()->dialogue=false;ready=false;UpdateDialogue(w);assert(!activations);
    ready=true;UpdateDialogue(w);UpdateDialogue(w);assert(activations==1);
    QueueDialogueTrade(9,12);++w.ticket;UpdateDialogue(w);assert(activations==1);
    QueueDialogueTrade(9,12);target.formID=13;UpdateDialogue(w);target.formID=12;assert(activations==1);
    QueueDialogueTrade(9,12);peer=3;UpdateDialogue(w);peer=2;assert(activations==1);
    trade={7,2,false,false,true};QueueDialogueTrade(9,12);trade.Session=8;UpdateDialogue(w);assert(activations==1);
    QueueDialogueTrade(9,12);UpdateDialogue(w);assert(activations==2);
    QueueDialogueTrade(9,12);dialogueRequest.Deadline={};UpdateDialogue(w);assert(activations==2);
}
"""
with tempfile.TemporaryDirectory() as d:
    exe=Path(d)/"dialogue_trade"
    subprocess.run(["g++","-x","c++","-std=c++20","-Wall","-Wextra","-Werror","-","-o",str(exe)],input=queue,text=True,check=True)
    subprocess.run([str(exe)],check=True)
print("PASS dialogue trade waits for native close, rechecks speaker, peer, session and world, expires and fires once")

prepare=r"""
#include <cassert>
#include <cstdint>
struct World{
 bool frame=true;
 static World& Get(){static World w;return w;}static bool Exists(){return true;}
 bool IsWorldResetPending(){return false;}World& GetTransport(){return *this;}
 bool IsOnline(){return true;}bool IsGameThread(){return frame;}
};
struct Mod{int GetFormId(int n){return n;}}mod;
Mod* ServiceMod(){return &mod;}
struct TESFaction{} marker;
struct TESForm{static int GetById(int n){return n;}};
struct TESQuest{
 enum class State{Stopped,WaitingPromotion};
 enum{Completed=2,Failed=64};unsigned flags{};bool alreadyRun{},enabled{};
 bool IsEnabled(){return enabled;}bool IsStopped(){return !enabled;}
 State getState(){return State::Stopped;}
 void EnsureQuestStarted(bool& ok,bool force){assert(!force);enabled=ok=true;}
}questRecord;
struct Actor{
 bool remote=false;int rank=-1;unsigned formID=17;
 Actor* GetExtension(){return this;}bool IsRemotePlayer(){return remote;}
 void SetFactionRank(TESFaction* f,int n){assert(f==&marker);rank=n;}
};
using TESObjectREFR=Actor;
template<class T>T* Cast(Actor* a){return a;}
template<class T>T* Cast(int id){
 if constexpr(__is_same(T,TESFaction)){assert(id==0x83b);return &marker;}
 else{assert(id==0x83c);return &questRecord;}
}
struct ScopedQuestOverride{~ScopedQuestOverride(){}};
namespace RuntimeDiagnostics{template<class F> void RecordLazy(const char*,F f){f();}}
namespace fmt{template<class... A>int format(const char*,A...){return 0;}}
"""+extract("void PrepareDialogue(")+r"""
int main(){
 Actor a;PrepareDialogue(&a);assert(a.rank==-1&&!questRecord.enabled);
 a.remote=true;World::Get().frame=false;PrepareDialogue(&a);assert(a.rank==-1&&!questRecord.enabled);
 World::Get().frame=true;PrepareDialogue(&a);assert(a.rank==0&&questRecord.enabled);
 questRecord.enabled=false;questRecord.flags=TESQuest::Completed;a.rank=-1;
 PrepareDialogue(&a);assert(a.rank==0&&!questRecord.enabled);
}
"""
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/"peer.cpp";src.write_text(prepare)
    exe=Path(d)/"peer"
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror",str(src),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS dialogue marker for remote player only, stopped quest recovery and completed quest exclusion")
