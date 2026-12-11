"""Run the production held-stage and scene-wait decisions against engine fixtures."""
from pathlib import Path
import subprocess
import sys
import tempfile

client = Path(sys.argv[1]) / "Code/client"
source = (client / "Services/Generic/QuestService.cpp").read_text()
def body(start, end):
    return source[source.index(start):source.index(end, source.index(start))]

fixture = r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
using StageClock = std::chrono::steady_clock;
struct PlayerCharacter {
    static inline PlayerCharacter* current{};
    static PlayerCharacter* Get() { return current; }
};
struct TESQuest {
    unsigned formID{1}, currentInstanceID{5};
    PlayerCharacter* alias{};
    auto* GetAliasedRef(unsigned) { return alias; }
};
struct BGSSceneAction {
    enum class Type { kDialogue };
    unsigned actorId{};
    bool IsInPhase(unsigned) { return true; }
    Type GetType() { return Type::kDialogue; }
    bool IsComplete() { return false; }
    bool Loops() { return false; }
};
struct BGSScene { std::vector<BGSSceneAction*> actions; TESQuest* owningQuest; };
struct HeldStages {
    std::vector<uint16_t> Stages, PendingItems;
    unsigned Instance{}, WorldTicket{};
    std::string Targets;
    StageClock::time_point Deadline{};
};
struct World { auto& GetRunner(){return *this;} unsigned WorldTicket(){return 1;} };
struct QuestService {
    std::map<unsigned,HeldStages> m_heldStages;
    World m_world;
    void HoldStage(TESQuest*,uint16_t) noexcept;
};
bool IsRepeatQuest(TESQuest*) { return false; }
std::string CaptureRepeatTargets(World&,TESQuest*) { return {}; }
namespace spdlog { template<class... A> void warn(A&&...){} }
namespace fmt { template<class... A> int format(A&&...){return 0;} }
namespace RuntimeDiagnostics { template<class F> void RecordLazy(const char*,F){} }
"""
fixture += body("static bool IsPhaseWaitingOnConditions(BGSScene* apScene, uint32_t aPhaseIndex) noexcept\n{", "// Whether a phase the playing scenes")
fixture += body("static void AbandonMirrorChain(TESQuest* quest", "static void AdvanceHeldFront")
fixture += r"""
int main() {
    PlayerCharacter player;
    TESQuest quest;
    BGSSceneAction line;
    BGSScene scene{{&line}, &quest};
    assert(!IsPhaseWaitingOnConditions(&scene, 0));
    PlayerCharacter::current = &player;
    assert(!IsPhaseWaitingOnConditions(&scene, 0));
    quest.alias = &player;
    assert(IsPhaseWaitingOnConditions(&scene, 0));
    QuestService service;
    for (unsigned stage=1; stage<=64; ++stage) service.HoldStage(&quest,stage);
    auto& held=service.m_heldStages.at(1);
    auto original=held.Stages;
    held.PendingItems={3};
    auto deadline=held.Deadline;
    service.HoldStage(&quest,12);
    assert(held.Stages==original && held.PendingItems.size()==1 && held.Deadline==deadline);
    service.HoldStage(&quest,65);
    assert(held.Stages.empty() && held.PendingItems.empty());
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp = Path(work) / "quest.cpp"
    cpp.write_text(fixture)
    exe = cpp.with_suffix("")
    subprocess.run(["g++", "-std=c++20", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS scene player identity and duplicate stage at queue limit")


# Production native event callbacks: keep instance and world at observation,
# run party/ECS-dependent work on the game thread. The queue/native APIs are
# modeled here; check_world_epoch exercises the real generation gate.
start=body("BSTEventResult QuestService::OnEvent(const TESQuestStartStopEvent*","BSTEventResult QuestService::OnEvent(const TESSceneEvent*")
party=(client/"Services/PartyService.h").read_text()
assert "std::atomic<bool> m_inParty" in party
assert "m_inParty.load(std::memory_order_acquire)" in party
assert "if (auto* app=m_world.GetOverlayService().GetOverlayApp())" in source
code=r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
using StageClock=std::chrono::steady_clock;
template<class T>using Vector=std::vector<T>;
enum class BSTEventResult{kOk};
template<class T>struct EventDispatcher{};
struct TESQuestStartStopEvent{uint32_t formId;bool started,failed;};
struct TESQuestStageEvent{void* callback;uint32_t formId;uint16_t stageId;bool bUnk;};
struct TESQuestStageItemDoneEvent{uint32_t formId;uint16_t stageId;bool unk;};
struct TESQuest{
    enum class Type:uint8_t{None,Miscellaneous,Main};
    static constexpr unsigned RunOnce=1,AllowRepeatStages=2;
    uint32_t formID{},currentInstanceID{1};
    uint16_t currentStage{5};
    Type type{Type::Main};
    unsigned flags{RunOnce};
    bool reached=true,excluded=false;
    unsigned GetStageItemCount(uint16_t){return 1;}
    bool IsStageReached(uint16_t){return reached;}
};
bool gameThread=true,overrideQuest=false;
struct ScopedQuestOverride{static bool IsOverriden(){return overrideQuest;}};
struct TESForm{
    static inline std::map<uint32_t,TESQuest*> forms;
    static inline std::function<void()> duringLookup;
    static TESQuest* GetById(uint32_t form){
        if(duringLookup){auto fn=std::move(duringLookup);duringLookup={};fn();}
        auto it=forms.find(form);return it==forms.end()?nullptr:it->second;
    }
};
template<class T>T* Cast(TESQuest* q){return q;}
struct GameId{uint32_t BaseId{},ModId{};};
struct RequestQuestUpdate{
    enum{Stopped,Started,StageUpdate};
    GameId Id{};uint16_t Stage{};int Status{};
    uint8_t ClientQuestType{};bool JournalQuest{},Repeat{},LocalStage{},RewardCandidate{};
    uint32_t Instance{};std::string Targets;
};
struct ModSystem{
    bool GetServerModId(uint32_t form,GameId& id){assert(gameThread);id={form,1};return true;}
};
struct Transport{
    bool online=true;
    std::vector<RequestQuestUpdate> sent;
    bool IsOnline(){return online;}
    bool Send(const RequestQuestUpdate& p){assert(gameThread);sent.push_back(p);return true;}
};
struct Runner{
    uint64_t ticket=1;bool open=true;
    std::vector<std::pair<uint64_t,std::function<void()>>> jobs;
    uint64_t WorldTicket(){return ticket;}
    bool AllowsWorldTicket(uint64_t t){return open&&t==ticket;}
    void Queue(std::function<void()> f){if(open)jobs.emplace_back(ticket,std::move(f));}
    void Drain(){
        assert(gameThread);
        auto batch=std::move(jobs);jobs.clear();
        for(auto& [t,f]:batch)if(AllowsWorldTicket(t))f();
    }
};
struct Party{bool in=true;bool IsInParty(){return in;}};
struct World{
    Runner runner;Party party;Transport transport;ModSystem mods;bool loading{};
    Runner& GetRunner(){return runner;}
    Party& GetPartyService(){return party;}
    Transport& GetTransport(){return transport;}
    ModSystem& GetModSystem(){assert(gameThread);return mods;}
    bool IsLoadingSave(){return loading;}
};
struct HeldStages{
    uint32_t Instance{};uint64_t WorldTicket{};
    Vector<uint16_t> PendingItems;
    StageClock::time_point Deadline{};
};
// Production uses Tilted Map iterator::value().
struct HeldMap {
    std::map<uint32_t,HeldStages> data;
    struct Iterator {
        std::map<uint32_t,HeldStages>::iterator it;
        bool operator==(const Iterator&)const=default;
        HeldStages& value(){return it->second;}
    };
    Iterator find(uint32_t id){return {data.find(id)};}
    Iterator end(){return {data.end()};}
    HeldStages& operator[](uint32_t id){return data[id];}
};
namespace CityHouseBinding {
    constexpr uint32_t Quest=10;constexpr uint16_t PurchaseStage=5,PlotPurchaseStage=6;
    bool NativeEstateStage(uint16_t s){return s==PlotPurchaseStage;}
    bool Find(uint32_t cell){return cell==100;}
}
namespace NativeHomePurchase {bool IsPlotQuest(uint32_t form){return form==20;}}
namespace StoryTravel {bool EarlyFallback(uint32_t form,uint16_t stage){return form==30&&stage==5;}}
namespace QuestRecovery {bool LocalPassageStage(uint32_t,uint16_t){return false;}}
struct PaidHouse{bool FragmentDone{};};
std::map<uint32_t,PaidHouse> s_paidHouses;
int rewards=0,refresh=0;
bool RefreshNativeStages(World&){assert(gameThread);++refresh;return true;}
void RewardFragmentDone(uint32_t,uint16_t,uint32_t){assert(gameThread);++rewards;}
bool InPlayerJournal(uint32_t){assert(gameThread);return true;}
bool IsRepeatQuest(TESQuest*){assert(gameThread);return false;}
std::string CaptureRepeatTargets(World&,TESQuest*){assert(gameThread);return {};}
namespace spdlog{template<class...T>void info(const char*,T...){} template<class...T>void debug(const char*,T...){}}
namespace fmt{template<class...T>std::string format(const char*,T...){return {};}}
namespace RuntimeDiagnostics{template<class F>void RecordLazy(const char*,F f){f();}}
struct QuestService{
    World& m_world;HeldMap m_heldStages;
    int prompts{};
    void NotifyOverlayOfQuestUpdate(uint32_t){assert(gameThread);++prompts;}
    bool IsNonSyncableQuest(TESQuest* quest){assert(gameThread);return quest->excluded;}
    BSTEventResult OnEvent(const TESQuestStartStopEvent*,const EventDispatcher<TESQuestStartStopEvent>*);
    BSTEventResult OnEvent(const TESQuestStageEvent*,const EventDispatcher<TESQuestStageEvent>*);
    BSTEventResult OnEvent(const TESQuestStageItemDoneEvent*,const EventDispatcher<TESQuestStageItemDoneEvent>*);
};
""" + start + r"""
int main(){
    World w;QuestService service{w,{}};
    TESQuest q{30},city{10},plot{20};
    TESForm::forms={{30,&q},{10,&city},{20,&plot}};
    TESQuestStartStopEvent begin{30,true,false};
    TESQuestStageEvent stage{nullptr,30,5,false};
    TESQuestStageItemDoneEvent fragment{10,5,false};
    gameThread=false;
    service.OnEvent(static_cast<const TESQuestStartStopEvent*>(nullptr),nullptr);
    service.OnEvent(static_cast<const TESQuestStageEvent*>(nullptr),nullptr);
    service.OnEvent(static_cast<const TESQuestStageItemDoneEvent*>(nullptr),nullptr);
    w.transport.online=false;service.OnEvent(&begin,nullptr);service.OnEvent(&stage,nullptr);
    assert(w.runner.jobs.empty());
    w.transport.online=true;w.party.in=false;
    service.OnEvent(&begin,nullptr);service.OnEvent(&stage,nullptr);
    assert(!service.prompts&&w.transport.sent.empty());
    gameThread=true;w.runner.Drain();assert(service.prompts==2);
    gameThread=false;service.OnEvent(&begin,nullptr);w.party.in=true;
    gameThread=true;w.runner.Drain();assert(service.prompts==2&&w.transport.sent.empty());
    gameThread=false;overrideQuest=true;service.OnEvent(&stage,nullptr);
    overrideQuest=false;begin.failed=true;service.OnEvent(&begin,nullptr);
    assert(w.runner.jobs.empty());begin.failed=false;
    service.OnEvent(&begin,nullptr);service.OnEvent(&stage,nullptr);
    assert(w.transport.sent.empty());
    gameThread=true;w.runner.Drain();
    assert(w.transport.sent.size()==2&&w.transport.sent[0].Status==RequestQuestUpdate::Started);
    assert(w.transport.sent[1].Status==RequestQuestUpdate::StageUpdate&&service.m_heldStages[30].PendingItems==Vector<uint16_t>{5});
    // A restart between native observation and processing must discard
    // both old stage packets and old fragment completion, including housing.
    s_paidHouses[100]={};s_paidHouses[20]={};
    gameThread=false;service.OnEvent(&stage,nullptr);service.OnEvent(&fragment,nullptr);
    ++q.currentInstanceID;++city.currentInstanceID;
    gameThread=true;w.runner.Drain();assert(w.transport.sent.size()==2&&!s_paidHouses[100].FragmentDone&&!rewards);
    gameThread=false;service.OnEvent(&fragment,nullptr);
    gameThread=true;w.runner.Drain();assert(s_paidHouses[100].FragmentDone&&rewards==1);
    TESQuestStageItemDoneEvent done{20,6,false};
    gameThread=false;service.OnEvent(&done,nullptr);++plot.currentInstanceID;
    gameThread=true;w.runner.Drain();assert(!s_paidHouses[20].FragmentDone&&rewards==1);
    gameThread=false;service.OnEvent(&done,nullptr);
    gameThread=true;w.runner.Drain();assert(s_paidHouses[20].FragmentDone&&rewards==2);
    // Old held-stage instance must not be released by a new fragment.
    TESQuestStageItemDoneEvent travel{30,5,false};
    gameThread=false;service.OnEvent(&travel,nullptr);
    gameThread=true;w.runner.Drain();assert(service.m_heldStages[30].PendingItems.size()==1);
    service.m_heldStages[30].Instance=q.currentInstanceID;
    gameThread=false;service.OnEvent(&travel,nullptr);
    gameThread=true;w.runner.Drain();assert(service.m_heldStages[30].PendingItems.empty());
    // Simulate native lookup spanning a boundary: Queue sees a new epoch,
    // but the explicit original ticket must prevent the old observation.
    const auto before=w.transport.sent.size();const auto rewardBefore=rewards;
    gameThread=false;TESForm::duringLookup=[&]{++w.runner.ticket;};
    service.OnEvent(&stage,nullptr);
    TESForm::duringLookup=[&]{++w.runner.ticket;};service.OnEvent(&fragment,nullptr);
    gameThread=true;w.runner.Drain();
    assert(w.transport.sent.size()==before&&rewards==rewardBefore);
    w.loading=true;gameThread=false;service.OnEvent(&fragment,nullptr);service.OnEvent(&stage,nullptr);
    assert(w.runner.jobs.empty());
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"quest_callbacks.cpp";cpp.write_text(code)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS native quest callbacks: deferred prompt/send, override/offline, restart, city/plot fragment, held stage and epoch during lookup")


# Production lumber pump must skip only settled idle work, not an actual
# native mutation, unknown initial state, incoming notice or send retry.
local = body("struct LumberNotice {","uint32_t s_nextLumberTicket")
pump = body("bool MapHomeId(ModSystem& mods","// A fresh pair or a reloaded client")
code=r"""
#include <cassert>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
#include <LumberSync.h>
struct GameId{uint32_t BaseId{},ModId{};explicit operator bool()const{return BaseId!=0;}bool operator==(const GameId&)const=default;};
struct RequestQuestUpdate {
 enum{HomeLumberReport,HomeLumberDelta};
 GameId Id{};unsigned Status{},HomeTicket{},Stage{},HomeBalance{},HomeSequence{};
};
struct Mods {
 unsigned mappings{};bool available=true;
 bool GetServerModId(uint32_t f,GameId& id){++mappings;id.BaseId=available?f:0;return available;}
 uint32_t GetGameId(const GameId& id){return id.BaseId;}
};
struct Transport {
 bool ok=true;std::vector<RequestQuestUpdate> sent;
 bool Send(RequestQuestUpdate p){if(!ok)return false;sent.push_back(p);return true;}
};
using ModSystem=Mods;
struct World{Mods mods;Transport t;Mods& GetModSystem(){return mods;}Transport& GetTransport(){return t;}};
namespace NativeHomePurchase {
 unsigned forms{},reads{},applies{};bool available=true,wrongPostRead=false;
 std::optional<uint32_t> count;
 uint32_t LumberForm(){++forms;return available?1:0;}
 std::optional<uint32_t> ReadLumber(){++reads;return count;}
 bool ApplyLumber(uint32_t value){++applies;count=wrongPostRead?value-1:value;return true;}
}
namespace RuntimeDiagnostics{template<class F>void RecordLazy(const char*,F f){f();}}
namespace fmt{template<class...T>std::string format(const char*,T...){return {};}}
namespace Utils{void ShowHudMessage(const char*){}}
std::atomic_bool s_lumberDirty{true},s_lumberSynchronized{};
""" + local + pump + r"""
int main(){
 using namespace NativeHomePurchase;
 World w;
 PumpLumber(w);assert(forms==0);
 s_lumber.Ticket=1;
 PumpLumber(w);assert(forms==1&&reads==1&&w.t.sent.size()==1&&!s_lumber.Known);
 count=20;PumpLumber(w);assert(s_lumber.Known&&s_lumber.LastNative==20&&w.t.sent.size()==2);
 s_lumber.Notice=LumberNotice{20,0,true};
 PumpLumber(w);assert(s_lumber.HaveBalance&&s_lumberSynchronized.load());
 auto oldForms=forms,oldReads=reads,oldMaps=w.mods.mappings;
 for(unsigned i=0;i<120;++i)PumpLumber(w);
 assert(forms==oldForms&&reads==oldReads&&w.mods.mappings==oldMaps);
 count=25;s_lumberDirty=true;available=false;PumpLumber(w);assert(s_lumberDirty.load());
 available=true;w.mods.available=false;PumpLumber(w);assert(s_lumberDirty.load());
 w.mods.available=true;w.t.ok=false;PumpLumber(w);
 assert(s_lumber.Pending==5&&s_lumber.InFlight==0&&!s_lumberDirty.load());
 w.t.ok=true;PumpLumber(w);assert(w.t.sent.size()==3&&s_lumber.InFlight==5&&s_lumber.Pending==0);
 // A new native mutation while a prior delta is in flight must be observed.
 count=27;s_lumberDirty=true;PumpLumber(w);
 assert(s_lumber.Pending==2&&s_lumber.InFlight==5);
 oldForms=forms;oldReads=reads;oldMaps=w.mods.mappings;
 for(unsigned i=0;i<120;++i)PumpLumber(w);
 assert(forms==oldForms&&reads==oldReads&&w.mods.mappings==oldMaps);
 s_lumber.Notice=LumberNotice{25,1,true};PumpLumber(w);
 assert(w.t.sent.size()==4&&s_lumber.InFlight==2&&s_lumber.Pending==0&&count==27);
 // Another actual notice still performs native application/readback.
 s_lumber.Notice=LumberNotice{30,2,true};PumpLumber(w);
 assert(count==30&&applies==1&&s_lumber.InFlight==0&&s_lumberSynchronized.load());
 // A native call can report success, but the subsequent observed
 // inventory must still match the exact target before enabling deltas.
 wrongPostRead=true;
 count=31;s_lumberDirty=true;
 s_lumber.Notice=LumberNotice{40,2,true};PumpLumber(w);
 assert(count==40&&s_lumber.LastNative==40&&s_lumber.Pending==1);
 assert(!s_lumber.HaveBalance&&!s_lumberSynchronized.load()&&w.t.sent.size()==4);
 // No automatic repeat of the uncertain native mutation. A fresh
 // authoritative balance can reconcile the actual observed baseline.
 PumpLumber(w);assert(applies==2&&w.t.sent.size()==4);
 wrongPostRead=false;
 s_lumber.Notice=LumberNotice{40,2,true};PumpLumber(w);
 assert(count==41&&applies==3&&s_lumber.HaveBalance&&s_lumberSynchronized.load());
 assert(w.t.sent.size()==5&&s_lumber.InFlight==1&&s_lumber.Pending==0);
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"lumber_idle.cpp";cpp.write_text(code)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-I",str(client.parent/"common"),str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS production lumber pump: idle and blocked delta skip native lookup, dirty/unknown/notice/retry remain active")


# QA-01 E: real repeat-run invalidation retains the peer's actual native
# instance without allowing the old matching evidence to authorize a stage.
server=(client.parent/"server/Services/QuestService.cpp").read_text()
def extract_function(src,name):
    start=src.index(name);i=src.index("{",start);end=i+1;depth=1
    while depth:
        depth+=(src[end]=="{")-(src[end]=="}");end+=1
    return src[start:end]
invalidate=extract_function(server,"void InvalidateRepeatRun(")
defined=extract_function(source,"static bool IsNativeStageDefined(")
code=r"""
#include <cassert>
#include <cstdint>
#include <algorithm>
#include <string>
#include <vector>
#include <QuestRecovery.h>
template<class T>using Vector=std::vector<T>;
struct GameId{uint32_t id{};bool operator==(const GameId&)const=default;};
struct PartyService{struct Party{struct NativeQuestRun{
 GameId Quest;uint32_t PlayerId,Instance;std::string Targets;
};};};
struct TESQuest{struct Stage{uint16_t stageIndex;};Vector<Stage*> stages;};
""" + invalidate + defined + r"""
int main(){
 using Run=PartyService::Party::NativeQuestRun;
 Vector<Run> runs{{{1},10,4,"targetA"},{{1},20,7,"targetA"},{{2},20,9,"targetB"}};
 InvalidateRepeatRun(runs,GameId{1},10);
 assert(runs.size()==2&&runs[0].PlayerId==20&&runs[0].Instance==7&&runs[0].Targets.empty());
 assert(runs[1].Quest.id==2&&runs[1].Targets=="targetB");
 runs.push_back({{1},10,5,"targetA"});
 assert(!QuestRecovery::MatchingRepeatTargets(runs[0].Targets,runs.back().Targets));
 assert(QuestRecovery::RefreshRepeatTargets(runs[0].Instance,7,"targetA"));
 assert(!QuestRecovery::RefreshRepeatTargets(runs[0].Instance,6,"targetA"));
 runs[0].Targets="targetA";
 assert(QuestRecovery::MatchingRepeatTargets(runs[0].Targets,runs.back().Targets));
 TESQuest::Stage stage{40};TESQuest quest{{nullptr,&stage}};
 assert(IsNativeStageDefined(&quest,40)&&!IsNativeStageDefined(&quest,60));
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"quest_repeat.cpp";cpp.write_text(code)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined","-I",str(client.parent/"common"),str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
server_receive=extract_function(server,"void QuestService::OnQuestChanges(")
assert server_receive.count("InvalidateRepeatRun(runs,message.Id,pPlayer->GetId());")==2
assert "own->Instance==message.Instance" in server_receive
scope=extract_function(source,"bool RefreshNativeStages(World& world)")
assert scope.index("ClearHeldStages();")<scope.index("s_stageWorldTicket=ticket;")
receive=extract_function(source,"void QuestService::OnQuestUpdate(")
assert receive.index("!IsNativeStageDefined(pQuest,aUpdate.Stage)")<receive.index("pQuest->EnsureQuestStarted(started,false)")
assert receive.index("TESQuest::State::WaitingPromotion")<receive.index("pQuest->EnsureQuestStarted(started,false)")
print("PASS repeat run identity after stop/restart, fresh target evidence, native stage definition and central scope reset")


# QA-01 E: real native reward stack proof and server ESS reset. Missing
# change data or two matching records must never authorize a deletion.
clean=extract_function(source,"bool CleanReward(")
party=(client.parent/"server/Services/PartyService.cpp").read_text()
reset=extract_function(party,"void PartyService::ResetPlayerWorld(")
code=r"""
#include <cassert>
#include <algorithm>
#include <cstdint>
#include <vector>
#include <optional>
enum class ExtraDataType{Count,Other};
struct TESBoundObject{bool deleted{};bool IsDeleted()const{return deleted;}};
struct BaseEntry{TESBoundObject* form{};void* data{};};
struct Container{uint32_t count{};BaseEntry** entries{};};
struct Extra{ExtraDataType type;Extra* next{};ExtraDataType GetType(){return type;}};
struct Lock{void LockForRead(){}void UnlockRead(){}};
struct ExtraList{Lock lock;Extra* data{};};
struct ChangeEntry{
 TESBoundObject* form{};bool quest{};std::vector<ExtraList*>* dataList{};
 bool IsQuestObject(){return quest;}
};
struct Changes{std::vector<ChangeEntry*>* entries{};};
struct PlayerCharacter{
 int count=1;Container* base{};Changes* changes{};
 int GetItemCountInInventory(TESBoundObject*){return count;}
 Container* GetContainer(){return base;}Changes* GetContainerChanges(){return changes;}
};
""" + clean + r"""
struct Player{uint32_t id;uint32_t GetId()const{return id;}};
namespace PairedSave{enum{Write,Partial,Cancelled};}
struct PartyService{
 struct Party{
  struct SaveState{int Token{},Stage{};}Save;
  int NextSave=7;
  struct Run{uint32_t PlayerId;};std::vector<Run> NativeQuestRuns;
  struct Reward{uint32_t Source,Peer;};std::vector<Reward> RewardStages;
  std::vector<int> QuestStages{10,20};
  struct LumberState{
   struct Report{int Ticket=1,Sequence=1;std::optional<int> Count=20;}report;
   Report* Find(uint32_t){return &report;}
  }Lumber;
 }party;
 Party* GetPlayerParty(Player*){return &party;}
 void ResetPlayerWorld(Player&)noexcept;
};
void SendPairedSave(PartyService::Party&,int){}
""" + reset + r"""
int main(){
 TESBoundObject item,other;
 PlayerCharacter player;
 std::vector<ChangeEntry*> entries;
 Changes changes{&entries};player.changes=&changes;
 assert(!CleanReward(player,&item));
 ChangeEntry unrelated{&other};entries.push_back(&unrelated);
 assert(!CleanReward(player,&item));
 ChangeEntry reward{&item};entries.push_back(&reward);
 assert(CleanReward(player,&item));
 ChangeEntry ambiguous{&item};entries.push_back(&ambiguous);
 assert(!CleanReward(player,&item));entries.pop_back();
 reward.quest=true;assert(!CleanReward(player,&item));reward.quest=false;
 Extra extra{ExtraDataType::Other};ExtraList list{{},&extra};
 std::vector<ExtraList*> data{&list};reward.dataList=&data;
 assert(!CleanReward(player,&item));
 extra.type=ExtraDataType::Count;assert(CleanReward(player,&item));
 player.count=2;assert(!CleanReward(player,&item));player.count=1;
 item.deleted=true;assert(!CleanReward(player,&item));
 PartyService service;Player one{1};
 service.party.NativeQuestRuns={{1},{2}};
 service.party.RewardStages={{1,2},{2,1},{3,4}};
 service.party.Save.Token=1;service.party.Save.Stage=PairedSave::Write;
 service.ResetPlayerWorld(one);
 assert(service.party.RewardStages.size()==1&&service.party.RewardStages[0].Source==3);
 assert(service.party.NativeQuestRuns.size()==1&&service.party.NativeQuestRuns[0].PlayerId==2);
 assert((service.party.QuestStages==std::vector<int>{10,20}));
 assert(!service.party.Save.Token&&!service.party.NextSave);
 assert(!service.party.Lumber.report.Ticket&&!service.party.Lumber.report.Count);
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"reward_copy.cpp";cpp.write_text(code)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
valid=extract_function(source,"bool ValidCopy(")
assert "RewardClock::now()<done->second.Deadline" in valid
answer=extract_function(source,"void AnswerQuestReward(")
assert answer.index("RewardClock::now()>=ticket->second.Deadline")<answer.index("RequestQuestUpdate::RewardChoose")
print("PASS unique reward: positive stack evidence, missing/ambiguous/special stack refusal, ESS reset cancels pending reward rounds, shared stages preserved")


# Scene condition stage identifiers must not be silently truncated.
stage_check=extract_function(source,"static bool Compare(")+extract_function(source,"static bool IsCheckedByStage(")
code=r"""
#include <cassert>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
struct TESQuest{uint16_t currentStage=10;};
struct TESConditionItem{
 enum Function{kGetStage=58,kGetStageDone=59};
 enum class OpCode{kEqualTo,kNotEqualTo,kGreaterThan,kGreaterThanOrEqualTo,kLessThan,kLessThanOrEqualTo};
 TESConditionItem* pNext{};float comparisonValue=1.f;Function function=kGetStageDone;
 void* params[2]{};OpCode op=OpCode::kEqualTo;bool global{};
 bool UsesGlobal()const{return global;}OpCode GetOpCode()const{return op;}
};
struct TESCondition{TESConditionItem* pHead{};};
""" + stage_check + r"""
int main(){
 TESQuest quest;TESConditionItem item;item.params[0]=&quest;
 TESCondition condition{&item};
 item.params[1]=reinterpret_cast<void*>(uintptr_t{40});
 assert(IsCheckedByStage(condition,&quest,40,false));
 assert(!IsCheckedByStage(condition,&quest,30,true));
 item.params[1]=reinterpret_cast<void*>(uintptr_t{65536+40});
 assert(!IsCheckedByStage(condition,&quest,40,true));
 item.params[1]=reinterpret_cast<void*>(uintptr_t{40});item.comparisonValue=std::numeric_limits<float>::quiet_NaN();
 assert(!IsCheckedByStage(condition,&quest,40,true));
 item.function=TESConditionItem::kGetStage;item.comparisonValue=40;
 assert(IsCheckedByStage(condition,&quest,40,false));
}
"""
with tempfile.TemporaryDirectory() as work:
    cpp=Path(work)/"scene_stage_identity.cpp";cpp.write_text(code)
    exe=cpp.with_suffix("")
    subprocess.run(["g++","-std=c++20","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS scene condition exact stage identity and finite comparison")
