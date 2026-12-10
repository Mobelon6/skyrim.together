"""Compile production method bodies with an in-memory game, without a Windows Skyrim install."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess as sp
import sys

code = Path(sys.argv[1]).resolve() / 'Code'
def extract(file, start, end):
    source = (code / file).read_text()
    offset = source.index(start)
    return source[offset:source.index(end, offset)]
def run(name, source, extra=()):
    with TemporaryDirectory() as directory:
        path = Path(directory)
        (path / 'test.cpp').write_text(source)
        sp.run(['g++', '-std=c++20', '-Wall', '-Werror','-Wno-reorder','-Wno-unused-variable', '-Wno-unused-parameter',
                '-fsanitize=undefined','-fno-sanitize-recover=undefined',*extra,str(path/'test.cpp'),'-o',str(path/'test')],check=True)
        sp.run([str(path/'test')],check=True)
    print('PASS', name, flush=True)

headers = '''
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <vector>
'''
inventory = extract('encoding/Structs/Inventory.cpp', 'int32_t Inventory::AddOrRemoveEntry', 'void Inventory::UpdateEquipment')
game_id = extract('encoding/Structs/GameId.cpp','GameId::GameId','void GameId::Serialize')
run('actual inventory snapshot methods',headers+'''
namespace TiltedPhoques {
struct Buffer { struct Reader; struct Writer; };
using String=std::string;
template<class T> using Vector=std::vector<T>;
}
#include <Structs/Inventory.h>
'''+game_id+inventory+'''
int main(){
    Inventory inv;
    Inventory::Entry sword;
    sword.BaseId={0,10};
    auto change=[&](Inventory::Entry item,int count){item.Count=count;inv.AddOrRemoveEntry(item);};
    change(sword,-1);assert(inv.Entries.empty());change(sword,0);assert(inv.Entries.empty());
    Inventory::Entry frost=sword,fire=sword;
    frost.ExtraEnchantId={0xFFFFFFFFu,1};fire.ExtraEnchantId={0xFFFFFFFFu,2};
    Inventory::EffectItem magic;magic.EffectId={0,31};magic.Magnitude=12;
    frost.EnchantData.Effects.push_back(magic);magic.EffectId={0,32};fire.EnchantData.Effects.push_back(magic);
    change(frost,2);change(fire,3);change(sword,8);assert(inv.Entries.size()==3);
    change(frost,-8);assert(inv.Entries.size()==2&&inv.Entries[0].CanBeMerged(fire)&&inv.Entries[0].Count==3);
    const auto max=std::numeric_limits<int32_t>::max();
    change(sword,max);assert(inv.Entries.size()==3&&inv.Entries[1].Count==8&&inv.Entries[2].Count==max);
    change(sword,std::numeric_limits<int32_t>::min());assert(inv.Entries.size()==2&&inv.Entries[1].Count==7);
    change(sword,-7);change(fire,-3);change(fire,-3);assert(inv.Entries.empty());
    change(sword,1);change(sword,-1);assert(inv.Entries.empty());
    // Repeated removals of the last available item cannot underflow the
    // snapshot or consume another item. No claim about native grants/CTDs.
    change(sword,1);change(fire,2);change(sword,-1);change(sword,-1);
    assert(inv.Entries.size()==1&&inv.Entries.front().CanBeMerged(fire)&&inv.Entries.front().Count==2);
    change(fire,-2);assert(inv.Entries.empty());
    auto other=frost;other.EnchantData.Effects.front().Duration=25;assert(!other.CanBeMerged(frost));
    other=frost;other.EnchantData.IsWeapon=true;assert(!other.CanBeMerged(frost));
}
''', ['-I'+str(code/'encoding')])

qs='client/Services/Generic/QuestService.cpp'
receive=extract(qs,'static bool IsFreshLiveStart(', 'QuestService::QuestService')
run('automatic accepted party quest dispatch',headers+'''
struct NotifyQuestUpdate {
    uint32_t Id{},LocalInstance{},SharedRun{},Encounter{},Speaker{};std::string RecoveryWitness{};
    enum {StageUpdate,Started,Stopped};uint8_t Status=StageUpdate;uint16_t Stage=20;
    enum class DeliveryKind {History,Live,LiveWithoutHistory,LocalOnly};DeliveryKind Delivery=DeliveryKind::History;
    bool CheckInstance{};std::string Targets{};
    uint64_t RewardToken{};std::string RewardState{};
    uint32_t ExpectedInstance{};
};
struct TESForm { static TESForm* GetById(uint32_t); };
struct TESQuest:TESForm {
    uint32_t currentInstanceID{17};bool personal{},stopped{};unsigned items{};
    enum Flags{RunOnce=1,Completed=2,Failed=4,AllowRepeatStages=8};uint16_t flags=RunOnce;
    struct Stage{uint16_t stageIndex=20;} stage;
    std::vector<Stage*> stages{&stage};
    bool IsStopped(){return stopped;}
    unsigned GetStageItemCount(uint16_t){return items;}
} quest;
TESForm* TESForm::GetById(uint32_t id){return id==10?&quest:nullptr;}
template<class T>T* Cast(TESForm* form){return static_cast<T*>(form);}
struct World {
    struct Party {bool joined{true};bool IsInParty(){return joined;}} party;
    struct Mods {uint32_t GetGameId(uint32_t id){return id;}} mods;
    Party& GetPartyService(){return party;}
    Mods& GetModSystem(){return mods;}
    struct Transport {uint32_t GetLocalPlayerId(){return 7;}} transport;
    Transport& GetTransport(){return transport;}
};
namespace CampaignReplication {struct Link{enum class Mode{Disabled,Ready,Failed};};}
namespace CampaignAccess {
    auto mode=CampaignReplication::Link::Mode::Ready;
    auto Mode(){return mode;}
    unsigned retained{};void RememberRecoveryWitness(World&,std::string_view){++retained;}
}
unsigned rewardPackets{};
bool ReceiveLiveRewardNotice(World& w,const NotifyQuestUpdate& n) noexcept
{++rewardPackets;return !n.RewardState.empty()||n.Speaker==w.GetTransport().GetLocalPlayerId();}
bool matching=true;
bool MatchesQuestTargets(TESQuest*,const NotifyQuestUpdate&){return matching;}
struct QuestService {
    World m_world;std::vector<NotifyQuestUpdate> applied;
    std::map<uint32_t,std::vector<NotifyQuestUpdate>> m_afterHeldStages;
    static bool IsNonSyncableQuest(TESQuest* q){return q->personal;}
    void OnQuestUpdate(const NotifyQuestUpdate& u){applied.push_back(u);}
    void ReceiveQuestProgress(const NotifyQuestUpdate&) noexcept;
};
'''+receive+'''
int main(){
    QuestService service;
    NotifyQuestUpdate notice{10,0,1,99};
    service.ReceiveQuestProgress(notice);
    assert(service.applied.size()==1&&service.applied.back().LocalInstance==17);
    assert(service.applied.back().Encounter==99);
    service.m_world.party.joined=false;service.ReceiveQuestProgress(notice);
    service.m_world.party.joined=true;quest.personal=true;service.ReceiveQuestProgress(notice);
    quest.personal=false;matching=false;service.ReceiveQuestProgress(notice);
    matching=true;notice.Id=11;service.ReceiveQuestProgress(notice);
    assert(service.applied.size()==1);
    notice.Id=10;notice.SharedRun=0;service.ReceiveQuestProgress(notice);
    assert(service.applied.size()==2);
    notice.RecoveryWitness="opaque";notice.Speaker=7;service.ReceiveQuestProgress(notice);
    assert(CampaignAccess::retained==1&&service.applied.size()==2);
    notice.Speaker=8;service.ReceiveQuestProgress(notice);
    assert(CampaignAccess::retained==2&&service.applied.size()==3);
    CampaignAccess::mode=CampaignReplication::Link::Mode::Failed;
    service.ReceiveQuestProgress(notice);
    assert(CampaignAccess::retained==2&&service.applied.size()==3); // no old replay without a verified history
    notice.RecoveryWitness.clear();notice.SharedRun=1;
    notice.Delivery=NotifyQuestUpdate::DeliveryKind::Live;
    service.ReceiveQuestProgress(notice);
    assert(service.applied.size()==4&&service.applied.back().Delivery==NotifyQuestUpdate::DeliveryKind::LiveWithoutHistory);
    quest.items=1;service.ReceiveQuestProgress(notice);assert(service.applied.size()==5); // native handler orders, never forces scripts
    quest.items=0;quest.stopped=true;service.ReceiveQuestProgress(notice);assert(service.applied.size()==5);
    // The dispatcher may pass an explicit start, but never its source stage.
    notice.Status=NotifyQuestUpdate::Started;service.ReceiveQuestProgress(notice);
    assert(service.applied.size()==6&&service.applied.back().Stage==0);
    notice.Delivery=NotifyQuestUpdate::DeliveryKind::LocalOnly;
    service.ReceiveQuestProgress(notice);assert(service.applied.size()==6);
    notice.Delivery=NotifyQuestUpdate::DeliveryKind::Live;
    quest.stopped=false;
    notice.Status=NotifyQuestUpdate::StageUpdate;notice.Stage=21;service.ReceiveQuestProgress(notice);assert(service.applied.size()==6);
    notice.Stage=20;notice.SharedRun=2;service.ReceiveQuestProgress(notice);assert(service.applied.size()==6);
    notice.SharedRun=1;quest.flags=0;service.ReceiveQuestProgress(notice);assert(service.applied.size()==6);
    quest.flags=TESQuest::RunOnce;notice.Targets="different";service.ReceiveQuestProgress(notice);assert(service.applied.size()==6);
    notice.Targets.clear();notice.Delivery=NotifyQuestUpdate::DeliveryKind::LocalOnly;
    CampaignAccess::mode=CampaignReplication::Link::Mode::Ready;
    service.ReceiveQuestProgress(notice);assert(service.applied.size()==7&&service.applied.back().Delivery==NotifyQuestUpdate::DeliveryKind::LocalOnly);
    notice.Delivery=NotifyQuestUpdate::DeliveryKind::Live;notice.RewardToken=88;notice.Speaker=7;
    service.ReceiveQuestProgress(notice);assert(rewardPackets==1&&service.applied.size()==7);
    notice.Speaker=8;notice.RewardState="state";
    service.ReceiveQuestProgress(notice);assert(rewardPackets==2&&service.applied.size()==7);
    notice.RewardState.clear();
    service.ReceiveQuestProgress(notice);assert(rewardPackets==3&&service.applied.size()==8);
    CampaignAccess::mode=CampaignReplication::Link::Mode::Failed;
    notice.RewardToken=0;notice.SharedRun=2;notice.CheckInstance=true;
    notice.ExpectedInstance=17;notice.Targets="2:r:616263.1;";quest.flags=0;
    service.ReceiveQuestProgress(notice);assert(service.applied.size()==9);
    notice.ExpectedInstance=18;service.ReceiveQuestProgress(notice);assert(service.applied.size()==9);
    notice.ExpectedInstance=17;matching=false;
    service.ReceiveQuestProgress(notice);assert(service.applied.size()==9);
    matching=true;quest.stopped=true;service.ReceiveQuestProgress(notice);assert(service.applied.size()==9);
}
''')
bodies = (extract(qs,'static bool MatchesQuestTargets(', 'void QuestService::ReceiveQuestProgress(')
        +extract(qs,'bool QuestService::PrepareQuestEvent(', 'BSTEventResult QuestService::OnEvent(')
        +extract(qs,'void QuestService::HoldStage','void QuestService::NotifyOverlayOfQuestUpdate')
        +extract(qs,'bool QuestService::StopQuest','static constexpr std::array kNonSyncableQuestIds'))
# Exercise the real adapter to Papyrus, not a replacement ScriptSetStage.
bodies += extract('client/Games/Skyrim/Forms/TESQuest.cpp',
    'bool TESQuest::ScriptSetStage(', 'void TESQuest::SetStopped(')
bodies += extract(qs,
    'BSTEventResult QuestService::OnEvent(const TESQuestStageItemDoneEvent*',
    'BSTEventResult QuestService::OnEvent(const TESEnterBleedoutEvent*')
# The simulator supplies the standard map in place of TiltedCore's map adapter.
bodies=bodies.replace('it.value()', 'it->second').replace('deferred.value()', 'deferred->second').replace('retry.value()', 'retry->second')
# Q-11: join the actual server transitions, disk journal, client history
# parser and native stage adapter in the existing scene simulator.
branch_server=(extract('server/Services/QuestService.cpp','bool ValidQuestTargets(', 'std::string QuestKey(')
    +extract('server/Services/QuestService.cpp','bool RestoreQuestRun(', 'bool CanRecordQuestPickup(')
    +extract('server/Services/QuestService.cpp','bool RecordPhysicalStage(', 'void QuestService::OnQuestChanges('))
branch_history=extract('client/Services/Generic/QuestJournal.cpp','struct QuestReplayState','struct QuestPickup')
run('actual client quest handlers with simulated Skyrim scenes',headers+'''
#include <CampaignJournal.h>
#include <QuestPhysicalStage.h>
#include <QuestRunMember.h>
#include <TradeProperties.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#define __FUNCTION__ "test"
struct GameId{uint32_t BaseId;uint32_t ModId=0;GameId(uint32_t x=0):BaseId(x){}operator uint32_t()const{return BaseId;} uint32_t LogFormat()const{return BaseId;}};
template<class T> using Vector=std::vector<T>;
template<class K,class V> using Map=std::map<K,V>;
struct UpdateEvent{};struct DisconnectedEvent{};struct PartyLeftEvent{};
struct ScopedQuestOverride{ScopedQuestOverride(){}};
struct NotifyQuestUpdate{enum {StageUpdate,Started,Stopped};GameId Id;uint16_t Stage;uint8_t Status;uint8_t ClientQuestType{};std::string Targets{};uint32_t LocalInstance{};bool CheckInstance{};uint32_t ExpectedInstance{},SharedRun{};
    enum class DeliveryKind{History,Live,LiveWithoutHistory,LocalOnly};DeliveryKind Delivery=DeliveryKind::History;
    uint64_t RewardToken{};std::vector<uint16_t> RequiredLocalStages;};
struct TESForm{static TESForm* GetById(uint32_t);};
template<class T> T* Cast(TESForm* p){return static_cast<T*>(p);}
struct Conditions{uint16_t wants;};
struct TESConditionItem {
 enum Function:uint16_t{kGetStageDone=59};enum class OpCode:uint8_t{kEqualTo,kNotEqualTo,kGreaterThan,kGreaterThanOrEqualTo,kLessThan,kLessThanOrEqualTo};
 TESConditionItem* pNext{};float comparisonValue{};uint16_t function=kGetStageDone;void* params[2]{};uint8_t flags{},object{};
 OpCode GetOpCode() const{return static_cast<OpCode>(flags>>5);}
};
struct TESCondition{TESConditionItem* pHead{};};
struct BGSScenePhase{Conditions completionConditions;};
struct PhaseList{int length=1;BGSScenePhase* phase;auto operator[](int)const{return phase;}};
struct BGSScene{bool isPlaying=true;int currentPhaseIndex=0;PhaseList phases;int formID=44;bool ready=false;};
struct TESQuest:TESForm{
struct{struct{const char* AsAscii(){return "Quest";}}value;}fullName;enum class Type{Other,None,Miscellaneous};Type type=Type::Other;
uint32_t formID=2,currentInstanceID=1;uint16_t currentStage=0;bool stopped=false;std::string targets;
enum Flags{RunOnce=256,Completed=2,AllowRepeatStages=8,Failed=64};uint16_t flags{};
struct Stage{uint16_t stageIndex;std::vector<void*> items;};std::vector<Stage*> stages;
bool IsStageDone(uint16_t s){return reached.contains(s);}
enum class State{WaitingPromotion,Running,Stopped};bool pendingPromotion=false;int nativeStarts=0;
State getState(){return pendingPromotion?State::WaitingPromotion:stopped?State::Stopped:State::Running;}
bool EnsureQuestStarted(bool& success,bool force){assert(!force);++nativeStarts;success=true;stopped=false;return true;}
std::set<uint16_t> reached,reject;std::vector<int> actions;Vector<BGSScene*> scenes;
bool IsStageReached(uint16_t s){return reached.contains(s);}
std::function<void(uint16_t)> nativeFragment;
bool ScriptSetStage(uint16_t);
void NativeSetCurrentStageID(int s){
    if(reject.contains(s)||!reached.insert(s).second)return;
    stopped=false;actions.push_back(s);currentStage=s;
    if(nativeFragment)nativeFragment(s);
}
unsigned GetStageItemCount(uint16_t stage){return stage==100||(nativeFragment&&stage==20)?1:0;}
bool IsStopped(){return stopped;}void SetActive(bool){}
void SetStopped(){actions.push_back(-1);stopped=true;reached.clear();}
} quest;
#define PAPYRUS_FUNCTION(type, name, result, arg) auto s_p##name = [](type* self, arg s) -> result {self->NativeSetCurrentStageID(s);}
enum class BSTEventResult{kOk};
template<class T> struct EventDispatcher{};
struct TESQuestStageItemDoneEvent{uint32_t formId;uint16_t stageId;};
void QuestRewardStageDone(uint32_t,uint16_t) noexcept {}
uint64_t saveEpoch=1;
uint64_t ScriptedTravelEpoch(){return saveEpoch;}
namespace CityHomeClient{bool ManagedPlotQuest(uint32_t){return false;}void PlotStageDone(uint32_t,uint16_t,uint64_t){}}
TESForm* TESForm::GetById(uint32_t id){return id==2?&quest:nullptr;}
struct ModSystem{uint32_t GetGameId(uint32_t id){return id;}};
struct Party{bool leader=true;bool IsLeader(){return leader;}};
struct World{static World& Get(){static World w;return w;}ModSystem mods;Party party;ModSystem& GetModSystem(){return mods;}Party& GetPartyService(){return party;}
 bool loading{};bool IsLoadingSave(){return loading;}
 struct Runner{bool defer{};std::vector<std::function<void()>> jobs;template<class F> void Queue(F f){if(defer)jobs.emplace_back(f);else f();}} runner;
 Runner& GetRunner(){return runner;}
};
namespace spdlog{
template<class...T>void debug(T&&...){}
template<class...T>void info(T&&...){}
template<class...T>void error(T&&...){}
}
struct QuestService{
World& m_world=World::Get();struct HeldStages{Vector<uint16_t> Stages,PendingItems;std::chrono::steady_clock::time_point RetryAt{};std::string Targets;uint32_t LocalInstance{};bool CheckInstance{};bool BranchConflict{};};
std::map<uint32_t,std::pair<uint32_t,std::string>> m_lastQuestTargets;
std::map<uint32_t,uint32_t> m_encounterQuestInstances;
std::map<uint32_t,uint32_t> m_branchConflicts;
static std::string CaptureQuestTargets(TESQuest* q){return q->targets;}
Map<uint32_t,HeldStages> m_heldStages; Map<uint32_t,Vector<NotifyQuestUpdate>> m_afterHeldStages;
Map<uint32_t,std::chrono::steady_clock::time_point> m_questRetryAt;
bool PrepareQuestEvent() noexcept;uint64_t m_questEventEpoch{};
void OnUpdate(const UpdateEvent&) noexcept;void OnDisconnected(const DisconnectedEvent&) noexcept;void OnPartyLeft(const PartyLeftEvent&) noexcept;
void HoldStage(TESQuest*,uint16_t) noexcept;HeldStages* GetHeldStages(uint32_t,TESQuest*) noexcept;
void OnQuestUpdate(const NotifyQuestUpdate&) noexcept;static bool StopQuest(uint32_t);
BSTEventResult OnEvent(const TESQuestStageItemDoneEvent*,const EventDispatcher<TESQuestStageItemDoneEvent>*);
};
void FlushPhysicalQuestStages(World&){}
void ResetLiveRewardClient() noexcept {}
namespace CampaignReplication{struct Link{enum class Mode{Ready,Failed};};}
namespace CampaignAccess{auto mode=CampaignReplication::Link::Mode::Ready;auto Mode(){return mode;}}
bool liveStageTicket=true;
bool HasLiveRewardStage(World&,const NotifyQuestUpdate& n) noexcept{return liveStageTicket&&n.RewardToken==77;}
unsigned physicalDone{},physicalEpochRefreshes{};
bool livePhysicalPending{};
bool QuestPhysicalStagePending(uint32_t,uint32_t,uint16_t) noexcept{return livePhysicalPending;}
void FinishPhysicalQuestStage(World&,uint32_t,uint32_t,uint16_t){++physicalDone;}
void ClearPhysicalQuestStages(){}
void RefreshPhysicalEpoch(){++physicalEpochRefreshes;}
using HeldStages=QuestService::HeldStages;
static void ReleaseStagesForWaitingPhases(TESQuest*,HeldStages&) noexcept;
static void ReleaseUncheckedStages(TESQuest*,HeldStages&) noexcept;
static bool IsCheckedByPlayingScene(TESQuest* q,uint16_t){return !q->scenes.empty()&&q->scenes[0]->isPlaying;}
static bool IsCheckedByStage(const Conditions& c,TESQuest*,uint16_t s,bool){return s==c.wants;}
static bool IsPhaseWaitingOnConditions(BGSScene* s,int){return s->ready;}
struct QuestRun{
    unsigned Generation{1};
    std::set<uint16_t> Stages;
    std::vector<uint16_t> OrderedStages;
    bool Stopped=false,Started=false,CompletedRunOnce=false;
    std::string Targets;
    QuestRunMember::Members Members;
};
'''+bodies+branch_server+branch_history+'''
int main(int argc,char** argv){
    QuestService service;
    BGSScenePhase phase{{20}}; BGSScene scene;scene.phases.phase=&phase;quest.scenes={&scene};
    auto send=[&](uint16_t stage,uint8_t status){service.OnQuestUpdate({2,stage,status,0,{},quest.currentInstanceID});};
    send(100,0);send(20,0);send(100,0);send(20,2);send(10,1);send(15,0);
    service.OnUpdate({});assert(quest.actions.empty());
    assert((service.m_heldStages.at(2).Stages==Vector<uint16_t>{100,20}));
    scene.ready=true;service.OnUpdate({});assert((quest.actions==Vector<int>{100}));
    service.OnUpdate({});assert((quest.actions==Vector<int>{100}));
    service.m_heldStages.at(2).PendingItems.clear(); // simulated TESQuestStageItemDoneEvent
    service.OnUpdate({});assert((quest.actions==Vector<int>{100,20}));
    scene.isPlaying=false;
    service.OnUpdate({});assert((quest.actions==Vector<int>{100,20,-1,10,15}));
    assert(service.m_afterHeldStages.empty());
    scene.isPlaying=true;send(30,0);send(30,2);service.OnPartyLeft({});assert(service.m_heldStages.empty()&&service.m_afterHeldStages.empty());
    send(40,0);send(40,2);service.OnDisconnected({});assert(service.m_heldStages.empty()&&service.m_afterHeldStages.empty());
    scene.isPlaying=false;quest.reject.insert(50);send(50,0);send(60,0);
    assert(!quest.IsStageReached(50)&&!quest.IsStageReached(60));
    service.OnUpdate({});assert(!quest.IsStageReached(60));
    quest.reject.erase(50);service.m_questRetryAt.at(2)={};
    service.OnUpdate({});assert(quest.IsStageReached(50)&&quest.IsStageReached(60));
    assert(service.m_afterHeldStages.empty()&&service.m_questRetryAt.empty());
    scene.isPlaying=true;scene.ready=false;quest.reject.insert(70);send(70,0);send(80,0);send(80,2);
    scene.isPlaying=false;service.OnUpdate({});
    assert((service.m_heldStages.at(2).Stages==Vector<uint16_t>{70,80}));
    assert(!quest.IsStageReached(80)&&!quest.IsStopped());
    quest.reject.erase(70);service.m_heldStages.at(2).RetryAt={};
    service.OnUpdate({});service.OnUpdate({});
    assert(quest.IsStopped()&&service.m_afterHeldStages.empty());
    assert((Vector<int>(quest.actions.end()-3,quest.actions.end())==Vector<int>{70,80,-1}));
    quest.reject.insert(90);send(90,1);assert(service.m_afterHeldStages.count(2));
    service.OnDisconnected({});assert(service.m_afterHeldStages.empty()&&service.m_questRetryAt.empty());
    // Match the native IsStageReached(0) shortcut in a stopped quest.
    quest.stopped=true;quest.currentStage=0;quest.reached={0};quest.pendingPromotion=true;
    send(0,1);assert(quest.nativeStarts==0&&service.m_afterHeldStages.count(2));
    quest.pendingPromotion=false;service.m_questRetryAt.at(2)={};service.OnUpdate({});
    assert(!quest.IsStopped()&&quest.nativeStarts==1&&service.m_afterHeldStages.empty());
    send(0,1);assert(quest.nativeStarts==1);
    quest.stopped=true;quest.flags=TESQuest::RunOnce|TESQuest::Completed;send(0,1);
    assert(quest.IsStopped()&&quest.nativeStarts==1&&service.m_afterHeldStages.empty());
    send(91,0);assert(quest.IsStopped()&&!quest.IsStageReached(91));
    quest.flags=TESQuest::RunOnce;quest.reached.clear();quest.pendingPromotion=true;
    NotifyQuestUpdate start{2,0,NotifyQuestUpdate::Started,6,{},quest.currentInstanceID};
    start.SharedRun=1;
    auto firstObjective=start;firstObjective.Status=NotifyQuestUpdate::StageUpdate;firstObjective.Stage=10;
    service.OnQuestUpdate(start);service.OnQuestUpdate(firstObjective);
    assert(service.m_afterHeldStages.at(2).size()==2&&!quest.IsStageReached(10));
    ++quest.currentInstanceID;quest.stopped=false;quest.pendingPromotion=false;
    service.m_questRetryAt.at(2)={};service.OnUpdate({});
    assert(quest.IsStageReached(10)&&service.m_afterHeldStages.empty());
    auto exact=firstObjective;exact.CheckInstance=true;exact.ExpectedInstance=exact.LocalInstance;
    assert(!MatchesQuestTargets(&quest,exact));
    auto scoped=firstObjective;scoped.Targets="2:r:616263.2;";
    assert(!MatchesQuestTargets(&quest,scoped));
    quest.flags=TESQuest::RunOnce|TESQuest::AllowRepeatStages;
    assert(!MatchesQuestTargets(&quest,firstObjective));
    quest.flags=TESQuest::RunOnce|TESQuest::Completed;
    assert(!MatchesQuestTargets(&quest,firstObjective));
    // A guest must obey the same scene and fragment barriers as the host.
    quest.flags=0;quest.stopped=false;quest.reached.clear();quest.actions.clear();
    service.m_world.party.leader=false;
    scene.isPlaying=true;scene.ready=false;send(100,0);send(20,0);
    service.OnUpdate({});assert(quest.actions.empty());
    scene.ready=true;service.OnUpdate({});assert((quest.actions==Vector<int>{100}));
    service.OnUpdate({});assert((quest.actions==Vector<int>{100}));
    service.m_heldStages.at(2).PendingItems.clear();
    service.OnUpdate({});assert((quest.actions==Vector<int>{100,20}));
    service.OnPartyLeft({});
    // No playing scene: an applied stage can still start an async fragment.
    scene.isPlaying=false;quest.reached.clear();quest.actions.clear();
    send(100,0);send(20,0);send(20,2);
    assert((quest.actions==Vector<int>{100})&&!quest.IsStopped());
    service.OnUpdate({});assert((quest.actions==Vector<int>{100}));
    service.m_heldStages.at(2).PendingItems.clear();
    service.OnUpdate({});service.OnUpdate({});
    assert((quest.actions==Vector<int>{100,20,-1}));
    // Loading an older ESS can retain the same native quest instance.
    // Neither old queued stage/stop nor late fragment completion is valid.
    service.OnPartyLeft({});
    quest.stopped=false;quest.reached.clear();quest.actions.clear();
    scene.isPlaying=true;scene.ready=false;
    send(100,0);send(20,0);send(20,2);
    assert(service.m_heldStages.count(2)&&service.m_afterHeldStages.count(2));
    auto& runner=service.m_world.GetRunner();
    runner.defer=true;
    TESQuestStageItemDoneEvent done{2,100};
    service.OnEvent(&done,nullptr);
    assert(runner.jobs.size()==1);
    const auto oldDone=physicalDone;
    ++saveEpoch;service.m_world.loading=true;scene.isPlaying=false;
    service.OnUpdate({});send(30,0);
    assert(service.m_heldStages.empty()&&service.m_afterHeldStages.empty()&&quest.actions.empty());
    service.m_world.loading=false;
    send(100,0);
    assert(service.m_heldStages.at(2).PendingItems.size()==1);
    runner.jobs.front()();runner.jobs.clear();runner.defer=false;
    assert(physicalDone==oldDone&&service.m_heldStages.at(2).PendingItems.size()==1);
    service.OnEvent(&done,nullptr);
    assert(physicalDone==oldDone+1&&service.m_heldStages.at(2).PendingItems.empty());
    service.OnPartyLeft({});
    // A queued result must not survive a change of native quest instance.
    quest.stopped=false;quest.reached.clear();quest.actions.clear();quest.targets="2:r:616263.1;";
    quest.currentInstanceID=7;scene.isPlaying=true;scene.ready=false;
    service.OnQuestUpdate({2,100,0,0,quest.targets,7});
    assert(service.m_heldStages.count(2));quest.currentInstanceID=8;
    scene.isPlaying=false;service.OnUpdate({});
    assert(quest.actions.empty()&&service.m_heldStages.empty());
    service.OnQuestUpdate({2,20,0,0,"2:r:616263.2;",8});
    assert(quest.actions.empty());
    service.OnQuestUpdate({2,20,0,0,quest.targets,8});
    assert((quest.actions==Vector<int>{20}));
    service.OnPartyLeft({});
    quest.stopped=false;quest.targets.clear();quest.reached={5};quest.actions.clear();
    TESConditionItem excludes;excludes.params[0]=&quest;excludes.params[1]=reinterpret_cast<void*>(5);
    TESCondition entry{&excludes};TESQuest::Stage branch{30,{&entry}};quest.stages={&branch};
    assert(StageExcludedByLocalBranch(&quest,30));
    TESConditionItem unknown;unknown.function=47;excludes.flags=1;excludes.pNext=&unknown;
    assert(!StageExcludedByLocalBranch(&quest,30));
    excludes.flags=0;excludes.pNext=nullptr;TESCondition unrestricted;branch.items.push_back(&unrestricted);
    assert(!StageExcludedByLocalBranch(&quest,30));branch.items.pop_back();
    quest.flags=TESQuest::AllowRepeatStages;assert(!StageExcludedByLocalBranch(&quest,30));quest.flags=0;
    send(30,0);send(40,0);send(40,2);
    assert(quest.actions.empty()&&!quest.stopped&&service.m_branchConflicts.count(2));
    ++quest.currentInstanceID;quest.reached.clear();send(30,0);
    assert((quest.actions==Vector<int>{30})&&!service.m_branchConflicts.count(2));
    service.OnPartyLeft({});quest.reached.clear();quest.actions.clear();scene.isPlaying=true;scene.ready=false;
    send(30,0);send(40,0);send(40,2);quest.reached.insert(5);scene.isPlaying=false;
    service.OnUpdate({});assert(quest.actions.empty()&&!quest.stopped&&service.m_branchConflicts.count(2));
    assert(service.m_heldStages.empty()&&service.m_afterHeldStages.empty());
    service.OnPartyLeft({});quest.stages.clear();quest.reached.clear();quest.actions.clear();
    quest.stopped=false;scene.isPlaying=true;scene.ready=false;
    send(20,2);
    assert(!quest.stopped&&service.m_afterHeldStages.count(2)&&service.m_heldStages.empty());
    service.OnUpdate({});assert(!quest.stopped);
    scene.ready=true;service.m_questRetryAt.at(2)={};service.OnUpdate({});
    assert(quest.stopped&&quest.actions==Vector<int>{-1});
    quest.stopped=false;quest.actions.clear();scene.ready=false;send(20,2);
    assert(service.m_afterHeldStages.count(2));
    ++quest.currentInstanceID;scene.isPlaying=false;service.m_questRetryAt.at(2)={};
    service.OnUpdate({});assert(!quest.stopped&&quest.actions.empty()&&service.m_afterHeldStages.empty());

    // Restore two missed reward-bearing stages in the accepted journal order.
    // The test VM is deliberately asynchronous. The real ScriptSetStage calls
    // its SetCurrentStageID adapter; rewards occur only in native fragments,
    // never from the STM journal. These are representative effects, not actual
    // Skyrim scripts or an assertion about a particular quest's conditions.
    service.OnPartyLeft({});
    quest.flags=0;quest.stopped=false;quest.reached.clear();quest.actions.clear();
    quest.stages.clear();quest.targets.clear();scene.isPlaying=false;
    struct Personal{std::set<int> words,spells;int skill=15,souls=0;};
    Personal personal;
    std::vector<uint16_t> fragments;
    quest.nativeFragment=[&](uint16_t stage){fragments.push_back(stage);};
    auto finish=[&](uint16_t stage){
        assert(!fragments.empty()&&fragments.front()==stage);
        fragments.erase(fragments.begin());
        if(stage==100){personal.words.insert(1);personal.spells.insert(2);++personal.souls;}
        if(stage==20)personal.skill+=5;
        TESQuestStageItemDoneEvent event{2,stage};
        assert(service.OnEvent(&event,nullptr)==BSTEventResult::kOk);
    };
    auto restore=[&]{send(100,0);send(20,0);};
    restore();restore();
    assert((quest.actions==Vector<int>{100})&&(fragments==Vector<uint16_t>{100}));
    assert(personal.words.empty()&&personal.spells.empty()&&personal.skill==15&&personal.souls==0);
    service.OnUpdate({});assert((quest.actions==Vector<int>{100}));
    finish(100);service.OnUpdate({});
    assert((quest.actions==Vector<int>{100,20})&&(fragments==Vector<uint16_t>{20}));
    assert(personal.words.contains(1)&&personal.spells.contains(2)&&personal.souls==1&&personal.skill==15);
    finish(20);service.OnUpdate({});restore();service.OnUpdate({});
    assert(fragments.empty()&&personal.skill==20&&personal.souls==1);
    // Reconnect after spending the soul: an already executed stage must not
    // be executed again just because its personal resource was consumed.
    --personal.souls;service.OnDisconnected({});restore();service.OnUpdate({});
    assert(fragments.empty()&&personal.souls==0&&personal.skill==20);
    assert((quest.actions==Vector<int>{100,20}));
    // Load an older ESS in which stage 100 and its rewards are present but
    // stage 20 and its skill award are absent. Only the missing effect runs.
    service.OnDisconnected({});quest.reached={100};quest.currentStage=100;
    quest.actions.clear();personal.skill=15;
    restore();assert((fragments==Vector<uint16_t>{20}));
    finish(20);service.OnUpdate({});restore();service.OnUpdate({});
    assert((quest.actions==Vector<int>{20})&&fragments.empty());
    assert(personal.skill==20&&personal.souls==0&&personal.words.contains(1)&&personal.spells.contains(2));
    // Load an ESS from before both stages, including its original rewards.
    service.OnDisconnected({});quest.reached.clear();quest.currentStage=0;
    quest.actions.clear();personal=Personal{};
    restore();finish(100);service.OnUpdate({});finish(20);service.OnUpdate({});
    assert((quest.actions==Vector<int>{100,20})&&fragments.empty());
    assert(personal.words.contains(1)&&personal.spells.contains(2)&&personal.skill==20&&personal.souls==1);
    quest.nativeFragment={};
    std::puts("PASS native stage reward fragments: replay, ordering, duplicate, spent soul, older ESS");

    // Same cooperative campaign: either player can select either branch.
    // The branch definitions are synthetic, but use the real GetStageDone
    // exclusion guard and native adapter. No Skyrim quest PEX is executed.
    const auto key=TradeProperties::FormKey{"skyrim.esm",2}.Encode();
    const auto dir=std::filesystem::path(argv[0]).parent_path();
    TESConditionItem excludes30,excludes40;
    excludes30.params[0]=&quest;excludes30.params[1]=reinterpret_cast<void*>(40);
    excludes40.params[0]=&quest;excludes40.params[1]=reinterpret_cast<void*>(30);
    TESCondition entry30{&excludes30},entry40{&excludes40};
    TESQuest::Stage branch30{30,{&entry30}},branch40{40,{&entry40}};
    quest.stages={&branch30,&branch40};quest.flags=TESQuest::RunOnce;
    quest.scenes.clear();quest.targets.clear();
    auto reset=[&](std::set<uint16_t> reached){
        service.OnDisconnected({});
        quest.stopped=false;quest.reached=std::move(reached);quest.actions.clear();
        ++quest.currentInstanceID;quest.currentStage=0;
    };
    auto publish=[&](CampaignJournal::Journal& j,uint64_t author,uint16_t stage,uint8_t status,bool completed=false){
        QuestRun accepted;assert(RestoreQuestRun(j,key,accepted));
        NotifyQuestUpdate update{2,stage,status,6};
        if(!AdvanceQuestRun(accepted,update,completed)) return false;
        return StoreQuestRun(j,key,author,accepted,update,std::nullopt);
    };
    auto sync=[&](CampaignJournal::Journal& h,CampaignJournal::Journal& g){
        while(g.Current().Revision<h.Current().Revision){
            const auto prior=g.Current();const auto next=prior.Revision+1;
            assert(g.ImportExpected(prior,*h.At(next),*h.Export(next))==CampaignJournal::Result::Committed);
        }
        assert(g.Current()==h.Current()&&g.Operations()==h.Operations());
    };
    auto replay=[&](const CampaignJournal::Journal& replica){
        const auto history=ActiveQuestHistory(replica.Operations());
        assert(history&&history->contains(key));
        const auto& run=history->at(key);
        for(const auto& [stage,type]:run.Stages){
            NotifyQuestUpdate notice{2,stage,NotifyQuestUpdate::StageUpdate,type};
            notice.LocalInstance=quest.currentInstanceID;
            service.OnQuestUpdate(notice);
            service.OnUpdate({});
        }
    };
    const auto barrierPath=dir/"local-stage";
    CampaignJournal::Journal first,reopenedBarrier;
    assert(first.Open(barrierPath,71,"profile",true));
    assert(publish(first,101,10,NotifyQuestUpdate::Started));
    QuestRun local;
    assert(RestoreQuestRun(first,key,local));
    NotifyQuestUpdate localEvent{2,40,NotifyQuestUpdate::StageUpdate,6};
    assert(AdvanceQuestRun(local,localEvent));
    assert(StoreQuestRun(first,key,101,local,localEvent,std::nullopt,false,false,true));
    assert(reopenedBarrier.Open(barrierPath,71,"profile",false));
    assert(RestoreQuestRun(reopenedBarrier,key,local)&&local.Stages.contains(40));
    assert(HasPhysicalStages(reopenedBarrier,key,1));
    std::vector<uint16_t> required;
    const auto firstBarrierRecords=QuestPhysicalStage::Read(reopenedBarrier.Operations());
    assert(firstBarrierRecords);
    assert(!QuestPhysicalStage::DirectTail(*firstBarrierRecords,key,1,local.OrderedStages,
        std::set<uint64_t>{101,202},required)&&required.empty());
    const auto beforeReceipt=reopenedBarrier.Current();
    assert(RecordPhysicalStage(reopenedBarrier,key,1,40,101,true)&&reopenedBarrier.Current()==beforeReceipt);
    assert(RecordPhysicalStage(reopenedBarrier,key,1,40,202));
    const auto barrierRecords=QuestPhysicalStage::Read(reopenedBarrier.Operations());
    assert(barrierRecords);
    assert(!QuestPhysicalStage::Blocks(QuestPhysicalStage::Find(*barrierRecords,key,1,40),202,true,false));
    assert(QuestPhysicalStage::DirectTail(*barrierRecords,key,1,local.OrderedStages,
        std::set<uint64_t>{101,202},required)&&required==std::vector<uint16_t>{40});
    required.clear();
    assert(!QuestPhysicalStage::DirectTail(*barrierRecords,key,1,std::vector<uint16_t>{30},
        std::set<uint64_t>{101,202},required)&&required.empty());
    assert(!QuestPhysicalStage::DirectTail(*barrierRecords,key,1,std::vector<uint16_t>(256,40),
        std::set<uint64_t>{101,202},required)&&required.empty());
    // Two author roles x two valid branches, same ordered journal format.
    unsigned scenario=0;
    for(uint64_t author:{101u,202u}) for(uint16_t chosen:{30u,40u}){
        const uint16_t opposite=chosen==30?40:30;
        const uint64_t other=author==101?202:101;
        const auto hostPath=dir/("q11-host-"+std::to_string(++scenario));
        const auto peerPath=dir/("q11-peer-"+std::to_string(scenario));
        CampaignJournal::Journal h,g;
        assert(h.Open(hostPath,71,"profile",true)&&g.Open(peerPath,71,"profile",true));
        assert(publish(h,other,10,NotifyQuestUpdate::Started));
        sync(h,g); // peer goes offline before the choice
        const auto old=g.Current();
        reset({10});
        World::Get().party.leader=author==101;
        quest.NativeSetCurrentStageID(chosen); // local, already happened in Skyrim
        assert(publish(h,author,chosen,NotifyQuestUpdate::StageUpdate));
        assert(!publish(h,other,chosen,NotifyQuestUpdate::StageUpdate));
        assert(publish(h,other,70,NotifyQuestUpdate::StageUpdate)); // either can continue
        assert(publish(h,author,70,NotifyQuestUpdate::Stopped,true));
        assert(!publish(h,other,opposite,NotifyQuestUpdate::StageUpdate)); // completed run cannot accept a new stage
        CampaignJournal::Journal reopened,peer;
        assert(reopened.Open(hostPath,71,"profile",false));
        assert(peer.Open(peerPath,71,"profile",false)&&peer.Current()==old);
        QuestRun restored;assert(RestoreQuestRun(reopened,key,restored));
        assert(restored.CompletedRunOnce&&(restored.OrderedStages==Vector<uint16_t>{chosen,70}));
        sync(reopened,peer);
        const auto outcome=ActiveQuestHistory(peer.Operations());
        assert(outcome&&outcome->at(key).CanRestoreStart(other));
        reset({10});World::Get().party.leader=other==101;
        unsigned choiceEffects=0,continuationEffects=0;
        quest.nativeFragment=[&](uint16_t stage){
            if(stage==chosen)++choiceEffects;
            else if(stage==70)++continuationEffects;
            else assert(false);
        };
        replay(peer);replay(peer);
        assert((quest.actions==Vector<int>{chosen,70})&&choiceEffects==1&&continuationEffects==1);
        assert(StageExcludedByLocalBranch(&quest,opposite));
        // Old cooperative save with choice already applied but next stage missing.
        reset({10,chosen});choiceEffects=1;continuationEffects=0;
        replay(peer);replay(peer);
        assert((quest.actions==Vector<int>{70})&&choiceEffects==1&&continuationEffects==1);
        // Old cooperative save before choice; recover both, once.
        reset({10});choiceEffects=continuationEffects=0;
        replay(peer);assert((quest.actions==Vector<int>{chosen,70})&&choiceEffects==1&&continuationEffects==1);
        // A contradictory received stage cannot run its fragments.
        send(opposite,NotifyQuestUpdate::StageUpdate);
        assert((quest.actions==Vector<int>{chosen,70})&&service.m_branchConflicts.count(2));
        quest.nativeFragment={};
    }
    std::puts("PASS Q-11 either author/branch, authoritative disk replay, old cooperative saves, duplicate and incoming exclusion");
    // Characterize the remaining race, do not claim first-choice-wins:
    // two different native stages can arrive before either client replays
    // the other. The server has no quest condition data and accepts both.
    CampaignJournal::Journal race;
    assert(race.Open(dir/"q11-race",71,"profile",true));
    assert(publish(race,101,10,NotifyQuestUpdate::Started));
    assert(publish(race,101,30,NotifyQuestUpdate::StageUpdate));
    assert(publish(race,202,40,NotifyQuestUpdate::StageUpdate));
    QuestRun racing;assert(RestoreQuestRun(race,key,racing));
    assert((racing.OrderedStages==Vector<uint16_t>{30,40}));
    reset({10,30});send(40,NotifyQuestUpdate::StageUpdate);
    assert(quest.actions.empty()&&service.m_branchConflicts.count(2));
    reset({10,40});send(30,NotifyQuestUpdate::StageUpdate);
    assert(quest.actions.empty()&&service.m_branchConflicts.count(2));
    std::puts("PASS Q-11 known race characterization: no second native branch replay, server does not arbitrate different stages");
    // Saturate the actual background writer by blocking its first disk row.
    // The production StoreQuestRun must distinguish a storage failure from
    // invalid native progress so the caller can keep the live result.
    {
        namespace CJ=CampaignJournal;
        CJ::Journal full;
        const auto root=dir/"full-quest-writer";
        assert(full.Open(root,71,"profile",true));
        const auto blocked=root/"71"/"2.tsv";
        {std::ofstream out(blocked);out<<"conflicting row";}
        for (unsigned i=0;i<4096;++i)
            assert(full.AppendDeferred(full.Current(),{"queued-"+std::to_string(i),"quest-progress-v1","stage"})==CJ::Result::Accepted);
        const auto before=full.Current();
        QuestRun accepted;
        NotifyQuestUpdate event{2,110,NotifyQuestUpdate::StageUpdate,6};
        assert(AdvanceQuestRun(accepted,event));
        CJ::Result outcome=CJ::Result::Invalid;
        assert(!StoreQuestRun(full,key,101,accepted,event,std::nullopt,false,true,false,&outcome));
        assert(outcome==CJ::Result::StorageError&&full.Current()==before&&accepted.Stages.contains(110));
        assert(!StoreQuestRun(full,key,0,accepted,event,std::nullopt,false,true,false,&outcome));
        assert(outcome==CJ::Result::Invalid&&full.Current()==before);
    }
    // Run the real native handler with the same queue and no verified history.
    reset({});
    quest.nativeFragment={};quest.stopped=false;quest.flags=TESQuest::RunOnce;
    TESQuest::Stage scripted{100,{}},plain{110,{}},physical{120,{}},after{130,{}};
    quest.stages={&scripted,&plain,&physical,&after};
    auto liveNotice=[&](uint16_t stage,NotifyQuestUpdate::DeliveryKind delivery,uint64_t token=0){
        NotifyQuestUpdate n{2,stage,NotifyQuestUpdate::StageUpdate,0,{},quest.currentInstanceID};
        n.SharedRun=1;n.Delivery=delivery;n.RewardToken=token;service.OnQuestUpdate(n);
    };
    using Delivery=NotifyQuestUpdate::DeliveryKind;
    auto retryLive=[&]{service.m_questRetryAt[2]={};service.OnUpdate({});};
    liveNotice(100,Delivery::LiveWithoutHistory);
    liveNotice(110,Delivery::LiveWithoutHistory);
    retryLive();assert(quest.actions.empty()&&service.m_afterHeldStages.at(2).size()==2);
    // Native scripted stage occurred, but the fragment has not finished.
    quest.reached.insert(100);livePhysicalPending=true;retryLive();assert(quest.actions.empty());
    livePhysicalPending=false;retryLive();assert((quest.actions==Vector<int>{110}));
    liveNotice(120,Delivery::LocalOnly);
    liveNotice(130,Delivery::LiveWithoutHistory);retryLive();
    assert((quest.actions==Vector<int>{110}));
    quest.reached.insert(120);retryLive();assert((quest.actions==Vector<int>{110,130}));
    assert(service.m_afterHeldStages.empty());

    // A new verified scripted event runs the real ScriptSetStage and native
    // fragment barrier without a journal. The queued next stage must wait.
    reset({});
    CampaignAccess::mode=CampaignReplication::Link::Mode::Failed;
    liveNotice(100,Delivery::History,77);assert(quest.actions.empty());
    liveNotice(100,Delivery::LiveWithoutHistory,77);
    assert((quest.actions==Vector<int>{100}));
    assert(service.m_heldStages.at(2).PendingItems==Vector<uint16_t>{100});
    liveNotice(110,Delivery::LiveWithoutHistory,77);retryLive();
    assert((quest.actions==Vector<int>{100}));
    TESQuestStageItemDoneEvent liveDone{2,100};service.OnEvent(&liveDone,nullptr);
    retryLive();assert((quest.actions==Vector<int>{100,110}));
    liveNotice(120,Delivery::LocalOnly,77);liveNotice(130,Delivery::LiveWithoutHistory,77);
    retryLive();assert((quest.actions==Vector<int>{100,110}));
    quest.reached.insert(120);retryLive();assert((quest.actions==Vector<int>{100,110,130}));

    // A running native scene may itself be waiting for this exact stage.
    reset({});
    BGSScenePhase livePhase{{100}};BGSScene liveScene;
    liveScene.phases.phase=&livePhase;quest.scenes={&liveScene};
    liveNotice(100,Delivery::LiveWithoutHistory,77);retryLive();
    assert(quest.actions.empty());
    liveScene.ready=true;retryLive();
    assert((quest.actions==Vector<int>{100}));
    quest.scenes.clear();

    // A readable old prefix can supply prerequisites, not old actions.
    reset({});
    NotifyQuestUpdate tail{2,130,NotifyQuestUpdate::StageUpdate,0,{},quest.currentInstanceID};
    tail.SharedRun=1;tail.Delivery=Delivery::LiveWithoutHistory;tail.RewardToken=77;
    tail.RequiredLocalStages={110,120};
    service.OnQuestUpdate(tail);retryLive();
    assert(quest.actions.empty()&&service.m_afterHeldStages.contains(2));
    quest.reached.insert(110);retryLive();assert(quest.actions.empty());
    quest.reached.insert(120);livePhysicalPending=true;retryLive();assert(quest.actions.empty());
    livePhysicalPending=false;retryLive();assert((quest.actions==Vector<int>{130}));
    // With history still ready, allow the old planner to supply a missed
    // preceding stage rather than trapping the planner behind this notice.
    reset({});
    CampaignAccess::mode=CampaignReplication::Link::Mode::Ready;
    tail.LocalInstance=quest.currentInstanceID;tail.Delivery=Delivery::Live;
    service.OnQuestUpdate(tail);
    assert(quest.actions.empty()&&service.m_afterHeldStages.empty());
    quest.reached.insert(110);quest.reached.insert(120);
    service.OnQuestUpdate(tail);assert((quest.actions==Vector<int>{130}));
    CampaignAccess::mode=CampaignReplication::Link::Mode::Failed;

    // Explicit live native start: an isolated stage cannot start the
    // quest. Promotion may assign a new instance while the first objective
    // waits in the existing queue; no nonzero start stage is forced.
    reset({});
    quest.stopped=true;quest.pendingPromotion=true;
    const auto startsBefore=quest.nativeStarts;
    liveNotice(110,Delivery::LiveWithoutHistory);
    assert(quest.actions.empty()&&service.m_afterHeldStages.empty());
    NotifyQuestUpdate liveStart{2,0,NotifyQuestUpdate::Started,0,{},quest.currentInstanceID};
    liveStart.SharedRun=1;liveStart.Delivery=Delivery::LiveWithoutHistory;
    service.OnQuestUpdate(liveStart);
    auto wrongInstance=liveStart;wrongInstance.Status=NotifyQuestUpdate::StageUpdate;
    wrongInstance.Stage=110;wrongInstance.LocalInstance+=17;
    service.OnQuestUpdate(wrongInstance);
    assert(service.m_afterHeldStages.at(2).size()==1);
    liveNotice(110,Delivery::LiveWithoutHistory);
    assert(quest.nativeStarts==startsBefore&&service.m_afterHeldStages.at(2).size()==2);
    ++quest.currentInstanceID;quest.pendingPromotion=false;quest.stopped=false;
    retryLive();assert((quest.actions==Vector<int>{110})&&service.m_afterHeldStages.empty());
    auto staleStart=liveStart;staleStart.Stage=100;
    service.OnQuestUpdate(staleStart);assert((quest.actions==Vector<int>{110}));
    reset({});quest.stopped=true;quest.flags=TESQuest::RunOnce|TESQuest::Completed;
    service.OnQuestUpdate(liveStart);assert(quest.stopped&&quest.nativeStarts==startsBefore);
    quest.flags=TESQuest::RunOnce;
    // An obsolete start cannot start a different stopped local instance.
    service.OnQuestUpdate(liveStart);
    assert(quest.stopped&&quest.nativeStarts==startsBefore&&service.m_afterHeldStages.empty());
    liveStart.LocalInstance=quest.currentInstanceID;
    service.OnQuestUpdate(liveStart);
    assert(!quest.stopped&&quest.nativeStarts==startsBefore+1&&quest.actions.empty());
    service.OnQuestUpdate(liveStart);assert(quest.nativeStarts==startsBefore+1);

    // Exact running repeat instance and target; scripted effects still wait.
    reset({});quest.flags=0;quest.targets="2:r:616263.1;";
    NotifyQuestUpdate repeat{2,110,NotifyQuestUpdate::StageUpdate,0,quest.targets,quest.currentInstanceID};
    repeat.SharedRun=2;repeat.CheckInstance=true;repeat.ExpectedInstance=quest.currentInstanceID;
    repeat.Delivery=Delivery::LiveWithoutHistory;
    auto wrong=repeat;wrong.Targets="2:r:616263.2;";
    service.OnQuestUpdate(wrong);assert(quest.actions.empty());
    wrong=repeat;++wrong.ExpectedInstance;
    service.OnQuestUpdate(wrong);assert(quest.actions.empty());
    quest.stopped=true;service.OnQuestUpdate(repeat);assert(quest.actions.empty());
    quest.stopped=false;service.OnQuestUpdate(repeat);assert((quest.actions==Vector<int>{110}));
    service.OnQuestUpdate(repeat);assert((quest.actions==Vector<int>{110}));
    repeat.Stage=100;service.OnQuestUpdate(repeat);retryLive();
    assert((quest.actions==Vector<int>{110})&&service.m_afterHeldStages.contains(2));
    ++quest.currentInstanceID;retryLive();assert(service.m_afterHeldStages.empty());
    quest.targets.clear();quest.flags=TESQuest::RunOnce;

    // A lost/stale stage ticket cannot authorize a delayed scripted replay.
    reset({});liveStageTicket=false;
    liveNotice(100,Delivery::LiveWithoutHistory,77);retryLive();
    assert(quest.actions.empty());
    liveStageTicket=true;
    CampaignAccess::mode=CampaignReplication::Link::Mode::Ready;
}
''', ['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])

server=extract('server/Services/QuestService.cpp','bool AdvanceQuestRun(', 'std::string QuestKey(')
run('party quest lifecycle and ordered catch-up history',headers+'''
struct NotifyQuestUpdate{enum {StageUpdate,Started,Stopped};uint16_t Stage;uint8_t Status;std::string Targets{};};
// The target format is checked separately; this harness exercises actual run transitions.
bool ValidQuestTargets(std::string_view value){return value.size()<=2048&&value!="!";}
struct QuestRun{unsigned Generation{1};std::set<uint16_t> Stages;std::vector<uint16_t> OrderedStages; bool Stopped=false;bool Started=false;bool CompletedRunOnce=false;std::string Targets;};
'''+server+'''
int main(){
    QuestRun run;
    auto receive=[&](uint16_t stage,uint8_t status){NotifyQuestUpdate event{stage,status};return AdvanceQuestRun(run,event);};
    assert(receive(10,1));assert(!receive(10,1));assert(receive(100,0));
    assert(!receive(10,1));assert(!receive(100,0));assert(receive(20,0));
    assert((run.OrderedStages==std::vector<uint16_t>{100,20}));
    assert(receive(20,2));assert(!receive(20,2));assert(!receive(90,0));
    assert(run.OrderedStages.empty());assert(receive(10,1));assert(receive(100,0));
    assert(run.Generation==2&&(run.OrderedStages==std::vector<uint16_t>{100}));
    QuestRun partial;NotifyQuestUpdate stage{80,0};assert(AdvanceQuestRun(partial,stage));
    NotifyQuestUpdate start{10,1};assert(AdvanceQuestRun(partial,start));
    assert((partial.OrderedStages==std::vector<uint16_t>{80}));
    QuestRun finished;assert(AdvanceQuestRun(finished,start));assert(AdvanceQuestRun(finished,stage));
    NotifyQuestUpdate stop{80,2};assert(AdvanceQuestRun(finished,stop,true));
    assert(finished.CompletedRunOnce&&finished.Stopped&&finished.OrderedStages==std::vector<uint16_t>{80});
    assert(!AdvanceQuestRun(finished,start)&&!AdvanceQuestRun(finished,stage)&&!AdvanceQuestRun(finished,stop,true));
    QuestRun unknown;assert(!AdvanceQuestRun(unknown,stop,true));
    QuestRun radiant;NotifyQuestUpdate a{10,1,"2:r:616263.1;"},wrong{20,0,"2:r:616263.2;"},right{20,0,a.Targets};
    assert(AdvanceQuestRun(radiant,a));assert(!AdvanceQuestRun(radiant,wrong));assert(AdvanceQuestRun(radiant,right));
    NotifyQuestUpdate done{20,2,a.Targets};assert(AdvanceQuestRun(radiant,done));
    wrong.Status=1;assert(AdvanceQuestRun(radiant,wrong)&&radiant.Generation==2&&radiant.Targets==wrong.Targets);
    assert(!AdvanceQuestRun(radiant,right));
}
''')

history=extract('client/Services/Generic/QuestJournal.cpp','struct QuestReplayState','struct QuestPickup')
run('active quest catch-up from existing campaign history',headers+'''
#include <QuestPhysicalStage.h>
#include <QuestRunMember.h>
#include <sstream>
namespace CampaignJournal {struct Operation{std::string Id,Kind,Payload;};}
struct NotifyQuestUpdate{enum {StageUpdate,Started,Stopped};};
'''+history+'''
int main(){
    using CampaignJournal::Operation;
    std::vector<Operation> ops={{"1","quest-progress-v1","q 1 1 10 6 101"},
        {"2","quest-progress-v1","q 1 0 100 6 101"},
        {"3","quest-progress-v1","q 1 0 20 6 202"},
        {"4","unrelated","data"}};
    auto history=ActiveQuestHistory(ops);
    assert(history&&history->at("q").Generation==1&&!history->at("q").Stopped);
    assert((history->at("q").Stages==std::vector<std::pair<uint16_t,uint8_t>>{{100,6},{20,6}}));
    assert(history->at("q").CanRestoreStart(101)&&history->at("q").CanRestoreStart(202));
    assert(!history->at("q").CanRestoreStart(0));
    assert(history->at("q").StartStage==10&&history->at("q").StartType==6);
    ops.push_back({"5","quest-progress-v1","q 1 2 20 6 202"});
    history=ActiveQuestHistory(ops);
    assert(history&&history->at("q").Stopped&&history->at("q").Stages.size()==2);
    assert(!history->at("q").CanRestoreStart(101));
    ops.push_back({"6","quest-progress-v1","q 2 1 10 6 101"});
    ops.push_back({"7","quest-progress-v1","q 2 0 100 6 101"});
    history=ActiveQuestHistory(ops);
    assert(history&&history->at("q").Generation==2&&!history->at("q").Stopped);
    assert(!history->at("q").CanRestoreStart(101));
    ops.push_back({"8","quest-progress-v1","q 4 0 90 6 101"});
    assert(!ActiveQuestHistory(ops));
    ops={{"1","quest-progress-v1","q 1 1 10 6 101"},{"2","quest-progress-v1","q 1 0 80 6 101"},{"3","quest-completed-v1","q 1 2 80 6 101"}};
    history=ActiveQuestHistory(ops);assert(history&&history->at("q").Stopped&&history->at("q").CompletedRunOnce);
    assert(history->at("q").Stages.size()==1&&history->at("q").Stages[0].first==80);
    assert(history->at("q").CanRestoreStart(101)&&history->at("q").CanRestoreStart(202));
    auto incomplete=history->at("q");incomplete.StopStage=99;
    assert(!incomplete.CanRestoreStart(202));
    incomplete=history->at("q");incomplete.StartedBy=0;
    assert(!incomplete.CanRestoreStart(202));
    incomplete=history->at("q");incomplete.Targets="2:r:616263.1;";
    assert(!incomplete.CanRestoreStart(202));
    ops.push_back({"4","quest-progress-v1","q 2 1 10 6 202"});assert(!ActiveQuestHistory(ops));
    ops={{"1","quest-progress-v1","q 1 1 10 6 101 2:r:616263.1;"},
         {"2","quest-progress-v1","q 1 0 20 6 202 2:r:616263.1;"}};
    history=ActiveQuestHistory(ops);assert(history&&history->at("q~legacy").Targets=="2:r:616263.1;");
    ops[1].Payload="q 1 0 20 6 202 2:r:616263.2;";assert(!ActiveQuestHistory(ops));
    ops={{"1","quest-progress-v1","q 1 1 10 6 101 2:r:616263.1; @17"},
         {"2","quest-binding-v1","q 1 1 10 6 202 2:r:616263.1; @83"},
         {"3","quest-progress-v1","q 1 0 20 6 202 2:r:616263.1; @83"},
         {"4","quest-progress-v1","q 1 2 20 6 101 2:r:616263.1; @17"},
         {"5","quest-progress-v1","q 2 1 10 6 101 2:r:616263.1; @18"},
         {"6","quest-binding-v1","q 2 1 10 6 202 2:r:616263.1; @84"},
         {"7","quest-progress-v1","q 2 0 20 6 202 2:r:616263.1; @84"}};
    history=ActiveQuestHistory(ops);assert(history&&history->at("q~legacy").Generation==2);
    const auto& latest=history->at("q~legacy");
    assert(QuestRunMember::Bound(latest.Members,101,2,18));
    assert(QuestRunMember::Bound(latest.Members,202,2,84));
    assert(latest.Prior.size()==1&&latest.Prior[0].Stopped&&latest.Prior[0].Stages.size()==1);
    assert(QuestRunMember::Bound(latest.Members,202,1,83));
    assert(!latest.CanRestoreStart(101)&&!latest.Prior[0].CanRestoreStart(101));
    ops[6].Payload="q 2 0 20 6 202 2:r:616263.1; @83";assert(!ActiveQuestHistory(ops));
    ops={{"1","quest-progress-v1","q~ 1 1 10 6 101 2:r:616263.1; @17"},
         {"2","quest-progress-v1","q~ 1 1 10 6 202 2:r:616263.2; @83"},
         {"3","quest-progress-v1","q~ 1 0 20 6 101 2:r:616263.1; @17"},
         {"4","quest-progress-v1","q~ 1 0 20 6 202 2:r:616263.2; @83"},
         {"5","quest-progress-v1","q~ 1 2 20 6 101 2:r:616263.1; @17"},
         {"6","quest-progress-v1","q~ 1 0 30 6 202 2:r:616263.2; @83"}};
    history=ActiveQuestHistory(ops);assert(history&&history->size()==2);
    const auto& left=history->at("q~2:r:616263.1;");
    const auto& right=history->at("q~2:r:616263.2;");
    assert(left.Stopped&&!right.Stopped&&left.Stages.size()==1&&right.Stages.size()==2);
    assert(QuestRunMember::Bound(left.Members,101,1,17)&&!QuestRunMember::Instance(left.Members,202,1));
    assert(QuestRunMember::Bound(right.Members,202,1,83)&&!QuestRunMember::Instance(right.Members,101,1));
    assert(QuestRunMember::BaseKey("q~2:r:616263.1;")=="q");
    ops.push_back({"7","quest-progress-v1","q~ 2 1 10 6 202 2:r:616263.1; @84"});
    history=ActiveQuestHistory(ops);assert(history&&history->at("q~2:r:616263.1;").Generation==2&&history->at("q~2:r:616263.2;").Generation==1);
}
''', ['-I'+str(code/'common')])

catchup=extract('client/Services/Generic/QuestJournal.cpp',
    'template<class CanDispatch>\nvoid ReconcileRepeatStarts','\n}\n}\n\nuint32_t ExpectedRepeatRun')+'\n}'
run('late completed run starts natively and missing stages remain retryable',headers+'''
#include <QuestRunMember.h>
#include <QuestPhysicalStage.h>
#include <TradeProperties.h>
#include <sstream>
namespace CampaignJournal {
struct Operation{std::string Id,Kind,Payload;};
struct Journal{std::vector<Operation> rows;const auto& Operations() const{return rows;}};
}
using GameId=uint32_t;
struct NotifyQuestUpdate{
 enum {StageUpdate,Started,Stopped};GameId Id{};uint16_t Stage{};uint8_t ClientQuestType{},Status{};
 uint32_t SharedRun{},Speaker{},ExpectedInstance{};bool CheckInstance{};std::string Targets;
};
struct RequestQuestUpdate{
 enum {StageUpdate,Started,Stopped,LocalStageReached};GameId Id{};uint16_t Stage{};uint8_t ClientQuestType{},Status{};
 bool BindInstance{};uint32_t Instance{},ExpectedRun{};std::string Targets;
};
struct ScopedQuestOverride{};
struct TESForm{static TESForm* GetById(uint32_t);};
struct TESQuest:TESForm{
 enum Flags{RunOnce=256,Completed=2,Failed=64,AllowRepeatStages=8};
 uint32_t formID=2,currentInstanceID=1;uint16_t flags=RunOnce;
 bool stopped=true;std::string targets;std::set<uint16_t> reached;
 uint16_t currentStage{};int starts{};bool promotion{};
 enum class State{WaitingPromotion,Stopped,Running};
 State getState(){return promotion?State::WaitingPromotion:stopped?State::Stopped:State::Running;}
 bool EnsureQuestStarted(bool& success,bool force){assert(!force);++starts;stopped=false;++currentInstanceID;success=true;reached={0};currentStage=0;return true;}
 bool IsStopped()const{return stopped;}
 bool IsStageReached(uint16_t s)const{return reached.contains(s);}
 bool IsStageDone(uint16_t s)const{return reached.contains(s);}
} quest;
TESForm* TESForm::GetById(uint32_t id){return id==2?&quest:nullptr;}
template<class T>T* Cast(TESForm* p){return static_cast<T*>(p);}
struct PlayerCharacter {
 struct Instance{TESQuest* quest;};struct Objective{Instance* instance;};
 std::vector<Objective> objectives;
 static PlayerCharacter* Get(){static PlayerCharacter p;return &p;}
};
struct Mod{
 bool lite=false,loaded=true;bool IsLoaded(){return loaded;}bool IsLite(){return lite;}
 uint32_t GetFormId(uint32_t local){return local;}
};
struct ModManager{
 Mod mod;static ModManager* Get(){static ModManager m;return &m;}
 Mod* GetByName(const char* name){return std::string(name)=="abc.esp"?&mod:nullptr;}
};
struct World{
 struct Party{bool joined=true;bool IsInParty(){return joined;}uint32_t GetLeaderPlayerId(){return 9;}} party;
 struct Mods{bool GetServerModId(uint32_t id,GameId& result){result=id;return true;}} mods;
 struct Transport{std::vector<RequestQuestUpdate> sent;void Send(const RequestQuestUpdate& update){sent.push_back(update);}} transport;
 Transport& GetTransport(){return transport;}
 bool loading=false;bool IsLoadingSave(){return loading;}
 Party& GetPartyService(){return party;}Mods& GetModSystem(){return mods;}
};
bool ready=true;bool SaveWorldReady(){return ready;}
bool nonSyncable=false;
struct QuestService{static bool IsNonSyncableQuest(TESQuest*){return nonSyncable;}
 static std::string CaptureQuestTargets(TESQuest* q){return q->targets;}};
uint32_t LocalQuestForm(const std::string& value){const auto key=TradeProperties::DecodeForm(value);return key?key->Local:0;}
struct RepeatJoin{uint64_t Campaign{},Character{};uint32_t Run{},Before{};
 std::chrono::steady_clock::time_point RetryAt{};bool SawRunning{};};
std::map<uint32_t,RepeatJoin> repeatJoins;
bool physicalPending=false;
bool QuestPhysicalStagePending(uint32_t,uint32_t,uint16_t){return physicalPending;}
'''+history+catchup+'''
int main(){
    World world;CampaignJournal::Journal journal;
    const auto key=TradeProperties::FormKey{"abc.esp",2}.Encode();
    journal.rows={{"1","quest-progress-v1",key+" 1 1 0 6 101"},
                  {"2","quest-progress-v1",key+" 1 0 40 6 101"},
                  {"3","quest-progress-v1",key+" 1 0 20 6 101"},
                  {"4","quest-completed-v1",key+" 1 2 20 6 101"}};
    bool busy=false;
    auto plan=[&]{return MissingActiveQuestStages(world,journal,202,[&](uint32_t id,uint32_t instance){
        assert(id==2&&instance==quest.currentInstanceID);return !busy;});};
    auto start=plan();assert(start.size()==1&&start[0].Status==NotifyQuestUpdate::Started&&start[0].Stage==0);
    // An issued but unapplied update is not a receipt.
    assert(plan().size()==1);
    busy=true;assert(plan().empty());busy=false;
    quest.stopped=false;quest.reached.insert(0);
    auto stages=plan();assert(stages.size()==2&&stages[0].Stage==40&&stages[1].Stage==20);
    assert(stages[0].Status==NotifyQuestUpdate::StageUpdate&&stages[1].Status==NotifyQuestUpdate::StageUpdate);
    journal.rows.push_back({"physical","quest-physical-stage-v1",QuestPhysicalStage::Payload(key,1,40,101)});
    assert(plan().empty()); // cannot replay the physical stage or its successors
    quest.reached.insert(40);physicalPending=true;assert(plan().empty());
    physicalPending=false;stages=plan();assert(stages.size()==1&&stages[0].Stage==20);
    journal.rows.push_back({"arrival","quest-physical-stage-v1",QuestPhysicalStage::Payload(key,1,40,202)});
    quest.reached.erase(40);assert(plan().empty()); // old ESS overrides historical receipt
    journal.rows.pop_back();journal.rows.pop_back();
    journal.rows[1].Kind=std::string(QuestPhysicalStage::LocalProgressKind);
    assert(plan().empty()&&world.transport.sent.empty()); // the partner has not passed it locally
    quest.reached.insert(40);physicalPending=true;
    assert(plan().empty()&&world.transport.sent.empty()); // do not certify a running local fragment
    physicalPending=false;
    assert(plan().empty()&&world.transport.sent.size()==1);
    const auto& receipt=world.transport.sent.back();
    assert(receipt.Status==RequestQuestUpdate::LocalStageReached&&receipt.Stage==40&&receipt.ExpectedRun==1&&!receipt.BindInstance);
    journal.rows.push_back({"arrival",std::string(QuestPhysicalStage::LocalAttainmentKind),QuestPhysicalStage::Payload(key,1,40,202)});
    stages=plan();assert(stages.size()==1&&stages[0].Stage==20);
    quest.reached.erase(40);assert(plan().empty()); // both had passed it, but this ESS predates it
    world.transport.sent.clear();
    journal.rows.pop_back();journal.rows[1].Kind="quest-progress-v1";
    quest.reached.insert(40);stages=plan();assert(stages.size()==1&&stages[0].Stage==20);
    busy=true;assert(plan().empty());busy=false;
    quest.reached.insert(20);assert(plan().empty());
    // An older ESS can contain a later stage but not an earlier reward
    // fragment. Select the absent recorded stage rather than the max stage.
    quest.reached.erase(40);stages=plan();
    assert(stages.size()==1&&stages[0].Stage==40&&stages[0].Status==NotifyQuestUpdate::StageUpdate);
    quest.reached.insert(40);assert(plan().empty());
    const auto previousRows=journal.rows;
    journal.rows={{"1","quest-progress-v1",key+" 1 1 0 6 101"},
                  {"2","quest-progress-v1",key+" 1 0 10 6 101"},
                  {"3","quest-progress-v1",key+" 1 0 200 6 101"},
                  {"4","quest-progress-v1",key+" 1 0 255 6 101"},
                  {"5","quest-completed-v1",key+" 1 2 255 6 101"}};
    quest.flags=TESQuest::RunOnce|TESQuest::Completed;quest.reached={200};
    stages=plan();
    assert(stages.size()==1&&stages[0].Stage==255&&stages[0].Status==NotifyQuestUpdate::StageUpdate);
    quest.reached.insert(255);assert(plan().empty());
    quest.reached={123};assert(plan().empty()); // no overlap with the authoritative run
    quest.reached={200};
    journal.rows[3].Kind=std::string(QuestPhysicalStage::LocalProgressKind);
    assert(plan().empty()); // the tail still respects the agreed local-stage barrier
    journal.rows=previousRows;
    quest.stopped=true;quest.flags=TESQuest::RunOnce|TESQuest::Completed;assert(plan().empty());
    quest.flags=TESQuest::RunOnce|TESQuest::Failed;assert(plan().empty());
    quest.flags=TESQuest::RunOnce|TESQuest::AllowRepeatStages;assert(plan().empty());
    quest.flags=TESQuest::RunOnce;quest.reached.clear();
    nonSyncable=true;assert(plan().empty());nonSyncable=false;
    world.loading=true;assert(plan().empty());world.loading=false;
    journal.rows.back().Payload=key+" 1 2 99 6 101";assert(plan().empty());
    journal.rows.pop_back();assert(plan().size()==1);
    journal.rows.push_back({"4","quest-progress-v1",key+" 1 2 20 6 101"});assert(plan().empty());
    journal.rows[0].Payload=key+" 1 1 0 6 101 2:r:616263.1;";
    journal.rows[1].Payload=key+" 1 0 40 6 101 2:r:616263.1;";
    journal.rows[2].Payload=key+" 1 0 20 6 101 2:r:616263.1;";
    journal.rows[3]={"4","quest-completed-v1",key+" 1 2 20 6 101 2:r:616263.1;"};
    assert(plan().empty()); // no fabricated radiant target
    // A late second participant joins a witnessed fixed-target generation.
    quest.flags=0;quest.stopped=true;quest.targets.clear();quest.currentInstanceID=80;quest.reached.clear();
    journal.rows={{"1","quest-progress-v1",key+" 1 1 0 6 101 @17"},
                  {"2","quest-progress-v1",key+" 1 0 40 6 101 @17"}};
    auto join=[&]{ReconcileRepeatStarts(world,journal,55,202,[&](uint32_t,uint32_t){return !busy;});};
    busy=true;join();assert(!quest.starts);busy=false;
    join();assert(quest.starts==1&&quest.currentInstanceID==81&&world.transport.sent.empty());
    assert(plan().empty()); // no stage before an authoritative bind
    join();assert(world.transport.sent.size()==1&&world.transport.sent.back().ExpectedRun==1&&world.transport.sent.back().Instance==81);
    journal.rows.push_back({"3","quest-binding-v1",key+" 1 1 0 6 202 @81"});
    join();assert(repeatJoins.empty());stages=plan();
    assert(stages.size()==1&&stages[0].Stage==40&&stages[0].CheckInstance&&stages[0].ExpectedInstance==81);
    // Closed generation and a new start require a new native instance.
    journal.rows.push_back({"4","quest-progress-v1",key+" 1 2 40 6 101 @17"});
    journal.rows.push_back({"5","quest-progress-v1",key+" 2 1 0 6 101 @18"});
    quest.stopped=true;quest.currentInstanceID=79;join();assert(quest.starts==1);
    quest.currentInstanceID=81;join();assert(quest.starts==2&&quest.currentInstanceID==82);
    join();assert(world.transport.sent.back().ExpectedRun==2&&world.transport.sent.back().Instance==82);
    // A racing stop cannot turn the pending instance into generation three.
    journal.rows.push_back({"6","quest-progress-v1",key+" 2 2 0 6 101 @18"});
    journal.rows.push_back({"7","quest-progress-v1",key+" 3 1 0 6 101 @19"});
    const auto sent=world.transport.sent.size();join();assert(world.transport.sent.size()==sent&&repeatJoins.at(2).Run==2);
    // Nonempty targets must never be filled by a fabricated native start.
    repeatJoins.clear();quest.stopped=true;quest.targets="2:r:616263.1;";
    journal.rows={{"1","quest-progress-v1",key+" 1 1 0 6 101 2:r:616263.1; @17"}};
    join();assert(quest.starts==2);
}
''', ['-I'+str(code/'common')])

run('native instance identity across repeated quest generations',headers+'''
#include <QuestRunMember.h>
#include <sstream>
int main(){
    using namespace QuestRunMember;
    Members m;
    assert(Admit(m,101,1,17,false,true,false,false));
    assert(Remember(m,101,1,17));
    assert(Admit(m,101,1,17,false,false,true,false));
    assert(!Admit(m,101,1,18,false,false,true,false));
    assert(Admit(m,202,1,83,false,false,true,false));
    assert(Remember(m,202,1,83));
    assert(!Admit(m,101,1,17,true,true,false,false));
    assert(Admit(m,101,1,18,true,true,false,false));
    assert(Remember(m,101,2,18));
    assert(!Admit(m,101,2,17,true,true,false,false));
    assert(!Admit(m,202,2,83,false,true,false,false));
    assert(!Admit(m,202,2,84,false,false,true,false));
    assert(Admit(m,202,2,84,false,true,false,false));
    assert(Remember(m,202,2,84)&&Bound(m,202,2,84));
    assert(!Remember(m,202,2,83)&&!Remember(m,202,3,83));
    assert(!Admit(m,303,2,1,false,false,true,false));
    assert(Admit(m,303,2,1,true,true,false,false,true));
    assert(!Admit(m,101,2,17,true,true,false,false,true));
    assert(ScopeKey("q","2:r:616263.1;")!=ScopeKey("q","2:r:616263.2;"));
    assert(RecordKey("q","")=="q"&&RecordKey("q","2:r:616263.1;")=="q~");
    assert(CanAttach(m,303,2,2,1,true,false));
    assert(!CanAttach(m,303,3,2,1,true,false)&&!CanAttach(m,303,2,2,1,true,true));
    assert(!CanAttach(m,303,2,2,1,false,false));
    assert(CanAttach(m,202,2,2,84,true,false)&&!CanAttach(m,202,2,2,83,true,false));
    assert(CanStartMissing(m,303,3,1)&&CanStartMissing(m,202,3,84));
    assert(!CanStartMissing(m,202,3,99)&&!CanStartMissing(m,202,2,84));
    std::string targets;std::optional<uint32_t> id;
    std::istringstream old("2:r:616263.1;");assert(ReadTail(old,targets,id)&&!id);
    std::istringstream current("2:r:616263.1; @0");assert(ReadTail(current,targets,id)&&id==0);
    std::istringstream bare("@42");assert(ReadTail(bare,targets,id)&&targets.empty()&&id==42);
    std::istringstream wrong("@042");assert(!ReadTail(wrong,targets,id));
    std::istringstream invalid("@4294967296");assert(!ReadTail(invalid,targets,id));
    std::istringstream extra("@42 x");assert(!ReadTail(extra,targets,id));
}
''', ['-I'+str(code/'common')])

pickup=extract('client/Games/Skyrim/Actor.cpp','void* TP_MAKE_THISCALL(HookPickUpObject','void Actor::PickUpObject(')
run('native local pickup requires actual inventory increase, quest or ordinary',headers+'''
#include <QuestPickupInventoryScope.h>
#define TP_MAKE_THISCALL(name,cls,...) name(cls* apThis, __VA_ARGS__)
struct Base {uint32_t formID=10;};
struct Extra {bool quest=true;};
struct TESObjectREFR {Base* baseForm;Extra extra;bool temporary=false;
 Extra* GetExtraDataList(){return &extra;}bool IsTemporary(){return temporary;}};
struct Inventory {struct Entry{uint32_t BaseId{};int32_t Count{};bool IsQuestItem{};};};
struct Actor{uint32_t formID=20;int64_t count=0;int32_t actual=0;int calls=0;
 int64_t GetItemCountInInventory(Base*){return count;}
 void GetItemFromExtraData(Inventory::Entry& item,Extra* e){item.IsQuestItem=e->quest;}};
struct PlayerCharacter:Actor{static PlayerCharacter* Get(){static PlayerCharacter player;return &player;}};
namespace HomeActorProtection{bool Resident(Actor*){return false;}bool PickupBlocked(TESObjectREFR*){return false;}}
struct ScopedInventoryOverride{static bool IsOverriden(){return false;}};
struct ScopedActivateOverride{static bool IsOverriden(){return false;}};
struct ModSystem{void GetServerModId(uint32_t id,uint32_t& out){out=id;}};
struct World{static World& Get(){static World world;return world;}ModSystem mods;ModSystem& GetModSystem(){return mods;}};
struct InventoryChangeEvent{uint32_t id;Inventory::Entry Item;bool Drop,UpdateClients;uint32_t QuestId{},QuestRef{},QuestAlias{};uint64_t DropToken{};};
namespace LiveDropClient{uint32_t picked{};uint64_t TokenFor(TESObjectREFR* o){return o->temporary?71:0;}void ObservedPickup(uint64_t token,uint32_t count){if(token){assert(token==71);picked+=count;}}}
void CaptureQuestPickup(TESObjectREFR* object,InventoryChangeEvent& change){if(!object->temporary){change.QuestId=30;change.QuestRef=40;change.QuestAlias=3;}}
std::vector<InventoryChangeEvent> sent;
void QuestRewardInventoryTouched(Actor*,uint32_t) noexcept {}
void QueueActorInventoryChange(InventoryChangeEvent e){sent.push_back(e);}
void* RealPickUpObject(Actor* actor,TESObjectREFR* object,int32_t,bool,float){
 if(actor==PlayerCharacter::Get())
    assert(QuestPickupInventory::IsNestedAdd(actor->formID,object->baseForm->formID));
 ++actor->calls;actor->count+=actor->actual;return actor;
}
namespace TiltedPhoques{template<class F,class... A>auto ThisCall(F f,A... a){return f(a...);}}
namespace spdlog{template<class... A>void debug(A...){}}
'''+pickup+'''
int main(){
 Base base;TESObjectREFR object{&base};auto* player=PlayerCharacter::Get();
 player->actual=0;assert(HookPickUpObject(player,&object,1,false,0)==player);
 assert(sent.empty()&&player->calls==1&&!QuestPickupInventory::IsNestedAdd(player->formID,base.formID));
 player->actual=1;HookPickUpObject(player,&object,2,false,0);
 assert(sent.size()==1&&sent[0].Item.Count==1&&sent[0].Item.IsQuestItem&&!sent[0].UpdateClients&&player->calls==2);
 assert(sent[0].QuestId==30&&sent[0].QuestRef==40&&sent[0].QuestAlias==3);
 object.temporary=true;player->actual=2;HookPickUpObject(player,&object,2,false,0);
 assert(sent.size()==2&&sent.back().Item.Count==2&&sent.back().UpdateClients&&!sent.back().QuestId&&sent.back().DropToken==71&&LiveDropClient::picked==2);
 Actor npc;npc.actual=0;HookPickUpObject(&npc,&object,1,false,0);
 assert(sent.size()==3&&npc.calls==1);
 object.extra.quest=false;player->actual=0;HookPickUpObject(player,&object,1,false,0);
 assert(sent.size()==3); // failed ordinary pickup must not add server stock
 player->actual=1;HookPickUpObject(player,&object,3,false,0);
 assert(sent.size()==4&&!sent.back().Item.IsQuestItem&&sent.back().Item.Count==1&&sent.back().UpdateClients&&!sent.back().QuestId);
 object.temporary=false;player->actual=2;HookPickUpObject(player,&object,2,false,0);
 assert(sent.size()==5&&sent.back().Item.Count==2&&!sent.back().UpdateClients&&!sent.back().QuestId);
 const auto calls=player->calls;
 assert(!HookPickUpObject(player,nullptr,1,false,0));
 TESObjectREFR invalid{nullptr};
 assert(!HookPickUpObject(player,&invalid,1,false,0));
 assert(!HookPickUpObject(player,&object,0,false,0));
 assert(player->calls==calls&&sent.size()==5);
}
''', ['-I'+str(code/'common')])

item_change=extract('server/Services/QuestService.cpp','bool CanRecordQuestPickup','// A player who has independently accepted')
run('unique quest item consumption matches original holder and reference',headers+'''
struct QuestRun{unsigned Generation{1};bool Stopped{},Started{},CompletedRunOnce{};std::vector<uint16_t> OrderedStages;};
namespace CampaignJournal {struct Operation{std::string Id,Kind,Payload;};}
'''+item_change+'''
int main(){
    using D=QuestItemDecision;
    QuestRun initial;assert(!CanRecordQuestPickup(initial,false,1));
    assert(CanRecordQuestPickup(initial,true,1)&&!CanRecordQuestPickup(initial,true,2));
    initial.Started=true;assert(CanRecordQuestPickup(initial,false,1));
    assert(!CanRecordQuestPickup(initial,true,2));
    initial.Stopped=true;assert(!CanRecordQuestPickup(initial,true,1));
    initial.Stopped=false;initial.Generation=2;assert(!CanRecordQuestPickup(initial,true,1));
    initial.Generation=1;initial.CompletedRunOnce=true;assert(!CanRecordQuestPickup(initial,true,1));
    std::vector<CampaignJournal::Operation> ops;
    const std::string prefix="q 1 3 ",pickup=prefix+"ref item 1 101";
    assert(QuestItemChange(ops,prefix,pickup,false)==D::Record);
    assert(QuestItemChange(ops,prefix,pickup,true)==D::Reject);
    ops.push_back({"1","quest-pickup-v1",pickup});
    assert(QuestItemChange(ops,prefix,pickup,false)==D::Duplicate);
    assert(QuestItemChange(ops,prefix,pickup,true)==D::Record);
    assert(QuestItemChange(ops,prefix,prefix+"ref item 1 202",true)==D::Reject);
    assert(QuestItemChange(ops,prefix,prefix+"other item 1 101",true)==D::Reject);
    assert(QuestItemChange(ops,prefix,prefix+"ref item 2 101",true)==D::Reject);
    assert(QuestItemChange(ops,"q 2 3 ","q 2 3 ref item 1 101",true)==D::Reject);
    ops.push_back({"2","quest-consumed-v1",pickup});
    assert(QuestItemChange(ops,prefix,pickup,true)==D::Duplicate);
    assert(QuestItemChange(ops,prefix,pickup,false)==D::Duplicate);
    const std::string second=prefix+"ref item 1 202";
    assert(QuestItemChange(ops,prefix,second,false)==D::Copy);
    assert(QuestItemChange(ops,prefix,second,true)==D::Reject);
    ops.pop_back(); // unspent original
    ops.push_back({"2","quest-copy-v1",second});
    assert(QuestItemChange(ops,prefix,second,false)==D::Duplicate);
    assert(QuestItemChange(ops,prefix,second,true)==D::ConsumeCopy);
    assert(QuestItemChange(ops,prefix,prefix+"ref item 1 303",true)==D::Reject);
    ops.push_back({"3","quest-consumed-v2",second});
    assert(QuestItemChange(ops,prefix,pickup,true)==D::Duplicate);
    assert(QuestItemChange(ops,prefix,second,true)==D::Duplicate);
    assert(QuestItemChange(ops,prefix,prefix+"other item 1 303",false)==D::Reject);
}
''')

pickup_history=extract('client/Services/Generic/QuestJournal.cpp','struct QuestPickup','// Return only a single unambiguous')
run('recovery selects only unconsumed original pickups of the loaded character',headers+'''
#include <sstream>
namespace CampaignJournal {struct Operation{std::string Id,Kind,Payload;};}
'''+pickup_history+'''
int main(){
    using CampaignJournal::Operation;
    std::vector<Operation> ops={{"1","quest-pickup-v1","q 1 3 ref base 1 101"},
      {"2","quest-pickup-v1","q 1 4 ref2 base2 1 202"},
      {"3","quest-pickup-v1","r 1 3 ref3 base3 2 101"}};
    auto history=QuestPickupHistory(ops);
    assert(history&&history->size()==3);
    assert(ShouldRestorePickup(history->at(0),101,1,false));
    assert(!ShouldRestorePickup(history->at(0),202,1,false));
    assert(!ShouldRestorePickup(history->at(0),101,2,false));
    assert(!ShouldRestorePickup(history->at(0),101,1,true));
    assert(!ShouldRestorePickup(history->at(2),101,1,false));
    ops.push_back({"4","quest-consumed-v1","q 1 3 ref base 1 101"});
    history=QuestPickupHistory(ops);assert(history);
    assert(!ShouldRestorePickup(history->at(0),101,1,false));
    assert(ShouldReconcileSpentPickup(history->at(0),101,1));
    assert(!ShouldReconcileSpentPickup(history->at(0),202,1));
    assert(!ShouldReconcileSpentPickup(history->at(0),101,2));
    assert(!ShouldReconcileSpentPickup(history->at(1),202,1));
    assert(ShouldRestorePickup(history->at(1),202,1,false));
    ops.push_back({"5","quest-consumed-v1","q 1 4 wrong base2 1 202"});
    assert(!QuestPickupHistory(ops));
    ops={{"1","quest-pickup-v1","q 1 3 ref base 1 101"},
         {"2","quest-copy-v1","q 1 3 ref base 1 202"}};
    history=QuestPickupHistory(ops);assert(history&&history->size()==1);
    assert(ShouldRestorePickup(history->at(0),101,1,false));
    assert(!ShouldRestorePickup(history->at(0),202,1,false));
    assert(!ShouldReconcileSpentPickup(history->at(0),202,1));
    ops.push_back({"3","quest-consumed-v2","q 1 3 ref base 1 202"});
    history=QuestPickupHistory(ops);assert(history&&history->at(0).Consumed);
    assert(ShouldReconcileSpentPickup(history->at(0),101,1));
    assert(ShouldReconcileSpentPickup(history->at(0),202,1));
    assert(!ShouldReconcileSpentPickup(history->at(0),303,1));
    assert(!ShouldRestorePickup(history->at(0),101,1,false));
    ops[2].Payload="q 1 3 ref base 1 303";assert(!QuestPickupHistory(ops));
}
''')

spent=extract('client/Services/Generic/QuestJournal.cpp','ExtraDataList* FindSpentQuestStack','// Keep attempts local')
run('exact native stack reconciliation after confirmed consumption',headers+'''
using GameId=unsigned;
struct TESBoundObject{};
enum class ExtraDataType{Count};
struct ExtraCount{int count=1;};
struct ExtraDataList{unsigned quest=10,ref=20,alias=3;ExtraCount count;void* GetByType(ExtraDataType){return &count;}};
template<class T>T* Cast(void* p){return static_cast<T*>(p);}
struct Inventory{struct Entry{};};
struct InventoryChangeEvent{unsigned FormId;Inventory::Entry Item;GameId QuestId{},QuestRef{};unsigned QuestAlias{};};
void CaptureQuestItem(ExtraDataList* extra,void*,TESBoundObject*,InventoryChangeEvent& e,bool allowStopped){assert(allowStopped);e.QuestId=extra->quest;e.QuestRef=extra->ref;e.QuestAlias=extra->alias;}
enum class ITEM_REMOVE_REASON{kRemove};
struct ScopedInventoryOverride{};struct ScopedQuestOverride{};struct ScopedEquipOverride{};
struct Entry{TESBoundObject* form;int count;std::vector<ExtraDataList*>* dataList;};
struct Changes{std::vector<Entry*>* entries;};
struct PlayerCharacter{
 unsigned formID=14;std::vector<Entry*> entries;Changes changes{&entries};bool reject=false;int removals=0;
 void* GetContainer(){return this;}Changes* GetContainerChanges(){return &changes;}
 int GetItemCountInInventory(TESBoundObject* base){int n=0;for(auto* e:entries)if(e&&e->form==base)n+=e->count;return n;}
 void RemoveItem(TESBoundObject* base,int n,ITEM_REMOVE_REASON,ExtraDataList* stack,void*){
  assert(n==1&&stack);++removals;if(reject)return;
  for(auto* e:entries)if(e&&e->form==base&&e->dataList){
   auto it=std::find(e->dataList->begin(),e->dataList->end(),stack);
   if(it!=e->dataList->end()){e->dataList->erase(it);--e->count;return;}
  }
 }
};
'''+spent+'''
int main(){
 TESBoundObject base,other;ExtraDataList exact,ordinary,duplicate,wrong;ordinary.quest=0;wrong.ref=21;
 std::vector<ExtraDataList*> stacks{&ordinary,&exact,&wrong},otherStacks{&duplicate};
 Entry a{&base,3,&stacks},b{&other,1,&otherStacks};PlayerCharacter player;player.entries={&a,&b};
 assert(FindSpentQuestStack(player,&base,10,20,3)==&exact);
 exact.count.count=2;assert(!FindSpentQuestStack(player,&base,10,20,3));exact.count.count=1;
 stacks.push_back(&duplicate);++a.count;assert(!ReconcileSpentQuestStack(player,&base,10,20,3)&&!player.removals);stacks.pop_back();--a.count;
 player.reject=true;assert(!ReconcileSpentQuestStack(player,&base,10,20,3)&&player.removals==1);
 player.reject=false;assert(ReconcileSpentQuestStack(player,&base,10,20,3)&&player.removals==2);
 assert(a.count==2&&stacks.size()==2&&stacks[0]==&ordinary&&stacks[1]==&wrong&&b.count==1);
 assert(!ReconcileSpentQuestStack(player,&base,10,20,3)&&player.removals==2);
}
''')

hp=extract('server/Services/ActorValueService.cpp','void ActorValueService::OnHealthChangeBroadcast(','void ActorValueService::OnDeathStateChange')
run('actual server health relay over an actor ownership transfer',headers+'''
#include <cmath>
namespace entt {enum class entity:uint32_t{};}
struct RequestHealthChangeBroadcast{uint32_t Id, OwnershipEpoch;float DeltaHealth;bool KeepAlive=false;};
using NotifyHealthChangeBroadcast=RequestHealthChangeBroadcast;
template<class T>struct PacketEvent{T Packet;int* pPlayer;};
struct ActorValuesComponent{struct{std::map<int,float> ActorValuesList{{24,100.f}};}CurrentActorValues;};
struct OwnerComponent{int* player;uint32_t OwnershipEpoch;int* GetOwner(){return player;}int* GetOwner()const{return player;}};
struct View{ActorValuesComponent& v;OwnerComponent& o;std::optional<int> find(entt::entity id){return (int)id==9?std::optional<int>(1):std::nullopt;}std::optional<int> end(){return std::nullopt;}
template<class T>T& get(int){if constexpr(std::is_same_v<T,OwnerComponent>)return o;else return v;}};
struct World{int owner=2;OwnerComponent o{&owner,1};ActorValuesComponent v;
template<class...T>View view(){return {v,o};}};
struct GameServer{static GameServer* Get(){static GameServer s;return &s;}std::vector<NotifyHealthChangeBroadcast> sent;
bool SendToPlayersInRange(const NotifyHealthChangeBroadcast& m,entt::entity,int*){sent.push_back(m);return true;}};
namespace spdlog{template<class...T>void error(T&&...){}}
struct ActorValueService{mutable World m_world;void OnHealthChangeBroadcast(const PacketEvent<RequestHealthChangeBroadcast>&) const noexcept;};
'''+hp+'''
int main(){ActorValueService svc;int sender=1;
auto send=[&](int id,int epoch,float delta){svc.OnHealthChangeBroadcast({{(uint32_t)id,(uint32_t)epoch,delta},&sender});};
send(9,1,-10);svc.m_world.o.OwnershipEpoch=2;send(9,1,-90);send(7,2,-1);send(9,0,-10);
send(9,2,std::numeric_limits<float>::quiet_NaN());send(9,2,3);
svc.m_world.o.player=nullptr;send(9,2,-3);
auto& got=GameServer::Get()->sent;assert(got.size()==2&&got.back().OwnershipEpoch==2&&got.back().DeltaHealth==3);
assert(svc.m_world.v.CurrentActorValues.ActorValuesList.at(24)==93);
svc.m_world.o.player=&svc.m_world.owner;
svc.OnHealthChangeBroadcast({{9,2,-200.f,true},&sender});
assert(svc.m_world.v.CurrentActorValues.ActorValuesList.at(24)==1.f && got.back().KeepAlive);
send(9,2,-10.f);assert(svc.m_world.v.CurrentActorValues.ActorValuesList.at(24)<=0.f);
}
''')

run('exclusive native quest pickup permits',headers+'''
#include <QuestPickupPermit.h>
int main(){
    using namespace QuestPickupPermit;
    Claim c{"736b7972696d2e65736d.123","736b7972696d2e65736d.456","736b7972696d2e65736d.789",3};
    assert(c.Valid()&&Decode(c.Encode()));
    assert(!Decode(c.Encode()+" ")&&!Decode("bad 3 ref base"));
    Leases leases;auto now=Leases::Clock::now();
    assert(leases.Acquire(c,101,now));
    assert(leases.Acquire(c,101,now));
    assert(!leases.Acquire(c,202,now));
    auto d=c;d.Reference="736b7972696d2e65736d.457";
    assert(!leases.Acquire(d,202,now));
    d=c;d.Alias=4;assert(!leases.Acquire(d,202,now));
    assert(leases.Acquire(c,202,now+std::chrono::seconds(31)));
    LiveOriginals live;
    assert(live.Reserve(c,101,now)&&live.Reserved(c,101,now));
    assert(!live.Find(c)&&!live.Reserved(c,202,now));
    assert(!live.Hold(c,202,now)&&live.Hold(c,101,now));
    assert(live.Find(c)->Holder==101&&!live.Reserve(c,202,now+std::chrono::seconds(60)));
    assert(!live.Hold(d,202,now)&&!live.Consume(c,202));
    assert(live.Consume(c,101)&&live.Consume(c,101));
    assert(!live.Hold(c,101,now)&&!live.Reserve(c,101,now));
    TurnInLeases turnIns;
    assert(turnIns.Acquire(c,101,1,7,now));
    assert(turnIns.Acquire(c,101,1,7,now));
    assert(!turnIns.Acquire(c,101,1,8,now));
    assert(!turnIns.Acquire(c,101,2,7,now));
    assert(!turnIns.Acquire(c,202,2,7,now));
    assert(!turnIns.Acquire(d,202,2,7,now));
    assert(turnIns.Acquire(c,202,2,9,now+std::chrono::seconds(121)));
    assert(turnIns.Allows(c,202,now+std::chrono::seconds(122)));
    assert(!turnIns.Allows(c,101,now+std::chrono::seconds(122)));
    assert(!turnIns.Allows(c,202,now+std::chrono::seconds(242)));
    assert(PositiveSingleItem(0,1.f)&&PositiveSingleItem(3<<5,1.f));
    assert(PositiveSingleItem(1<<5,0.f)&&PositiveSingleItem(2<<5,0.f));
    assert(!PositiveSingleItem(1,1.f)&&!PositiveSingleItem(4,1.f)&&!PositiveSingleItem(0,2.f));
    assert(CompareSingleItem(0,0.f,0)==true&&CompareSingleItem(0,0.f,1)==false);
    assert(CompareSingleItem(1<<5,0.f,0)==false&&CompareSingleItem(1<<5,0.f,1)==true);
    assert(CompareSingleItem(2<<5,0.f,1)==true&&CompareSingleItem(3<<5,1.f,1)==true);
    assert(CompareSingleItem(4<<5,1.f,0)==true&&CompareSingleItem(5<<5,0.f,1)==false);
    assert(!CompareSingleItem(6<<5,1.f,1)&&!CompareSingleItem(4,1.f,1)&&!CompareSingleItem(0,1.f,2));
    assert(SharedSingleItemCount(0,false,false,false)==1);
    assert(SharedSingleItemCount(0,false,true,false)==-1);
    assert(SharedSingleItemCount(1,false,true,true)==1);
    assert(SharedSingleItemCount(1,true,true,true)==0);
    assert(SharedSingleItemCount(1,true,false,false)==-1);
    assert(SharedSingleItemCount(1,true,true,false)==-1);
    assert(SharedSingleItemCount(0,true,false,false)==0);
    assert(SharedSingleItemCount(2,true,true,true)==-1);
    assert(MinimumRequiredCount(0,3.f)==3);
    assert(MinimumRequiredCount(2u<<5,2.f)==3);
    assert(MinimumRequiredCount(3u<<5,2.1f)==3);
    assert(MinimumRequiredCount(3u<<5,9999.f)==9999);
    assert(!MinimumRequiredCount(0,2.5f));
    assert(!MinimumRequiredCount(1u<<5,0.f));
    assert(!MinimumRequiredCount(4u<<5,4.f));
    assert(!MinimumRequiredCount(1,3.f)); // OR
    assert(!MinimumRequiredCount(4,3.f)); // non-literal flags
    assert(!MinimumRequiredCount(2u<<5,9999.f));
    assert(CompareItemCount(3u<<5,3.f,2)==false);
    assert(CompareItemCount(3u<<5,3.f,3)==true);
    assert(!CompareSingleItem(3u<<5,3.f,3)); // previous exact path unchanged

    std::vector<CampaignJournal::Operation> ops={{"1","quest-pickup-v1",
        c.Quest+" 1 3 "+c.Reference+" "+c.Item+" 1 101"}};
    assert(AlreadyTaken(ops,c));assert(AlreadyTaken(ops,d));
    Receipt pickup{c,1,true},remove{c,-1,false},shared{c,-1,false,true};
    assert(AvailableOriginal(ops,c)==Payload(c,101));
    assert(HasAvailableHolder(ops,c,101)&&!HasAvailableHolder(ops,c,202));
    assert(!HasAvailableHolder(ops,c,0));
    assert(PhysicalHolder(101,101,false,1));
    assert(!PhysicalHolder(101,101,false,0));
    assert(!PhysicalHolder(202,101,false,1));
    assert(!PhysicalHolder(202,101,false,0));
    assert(PhysicalHolder(202,101,true,1));
    assert(!PhysicalHolder(202,101,true,2));
    assert(DecodeReceipt(shared.Encode())->Shared);
    assert(!DecodeReceipt("turnin "+pickup.Encode()));
    assert(!Acknowledged(ops,shared,202));
    assert(DecodeReceipt(pickup.Encode())&&DecodeReceipt(remove.Encode()));
    assert(!DecodeReceipt(remove.Encode()+" ")&&!DecodeReceipt(c.Encode()+" -1 1"));
    assert(Acknowledged(ops,pickup,101)&&!Acknowledged(ops,pickup,202));
    assert(!Acknowledged(ops,remove,101));
    ops.push_back({"2","quest-copy-v1",Payload(c,202)});
    assert(HasAvailableHolder(ops,c,101)&&HasAvailableHolder(ops,c,202));
    assert(!HasAvailableHolder(ops,c,303));
    ops.push_back({"3","quest-consumed-v2",Payload(c,202)});
    assert(!HasAvailableHolder(ops,c,101)&&!HasAvailableHolder(ops,c,202));
    assert(Acknowledged(ops,pickup,202)&&Acknowledged(ops,remove,101)&&Acknowledged(ops,remove,202));
    assert(!Acknowledged(ops,remove,303));
    assert(Acknowledged(ops,shared,303)&&!AvailableOriginal(ops,c));
    d.Reference="736b7972696d2e65736d.457";assert(!AlreadyTaken(ops,d));
}
''', ['-I'+str(code/'common')])

removal=extract('client/Games/Skyrim/TESObjectREFR.cpp','bool IdentifyQuestRemoval','int64_t TESObjectREFR::GetItemCountInInventory')
run('native quest removal without an explicit extra-data stack',headers+'''
using GameId=unsigned;
struct TESForm{};
enum class ExtraDataType{Count};
struct ExtraCount{int count=1;};
struct ExtraDataList{unsigned quest=10,ref=20,alias=3;ExtraCount count;bool hasCount=true;bool questItem=true;bool stopped=false;void* GetByType(ExtraDataType){return hasCount?&count:nullptr;}};
template<class T>T* Cast(void* p){return static_cast<T*>(p);}
struct Inventory{struct Entry{int Count=-1;bool IsQuestItem=false;};};
struct InventoryChangeEvent{unsigned FormId;Inventory::Entry Item;GameId QuestId{},QuestRef{};unsigned QuestAlias{};};
struct ScopedExtraDataOverride{};
void CaptureQuestItem(ExtraDataList* extra,void*,TESForm*,InventoryChangeEvent& e,bool allowStopped=false){if(extra->stopped&&!allowStopped)return;e.QuestId=extra->quest;e.QuestRef=extra->ref;e.QuestAlias=extra->alias;}
struct Entry{TESForm* form;std::vector<ExtraDataList*>* dataList;};
struct Changes{std::vector<Entry*>* entries;};
struct TESObjectREFR{
 int64_t total=1;std::vector<Entry*> entries;Changes changes{&entries};
 const Changes* GetContainerChanges(){return &changes;}
 int64_t GetItemCountInInventory(TESForm*){return total;}
 void GetItemFromExtraData(Inventory::Entry& entry,ExtraDataList* stack){entry.Count=stack->count.count;entry.IsQuestItem=stack->questItem;}
};
'''+removal+'''
int main(){
 TESForm base,other;ExtraDataList exact,ordinary,duplicate;
 ordinary.quest=0;ordinary.questItem=false;
 std::vector<ExtraDataList*> stacks{&exact},otherStacks{&ordinary};
 Entry a{&base,&stacks},b{&other,&otherStacks};TESObjectREFR player;player.entries={&a,&b};
 auto probe=[&](ExtraDataList* stack=nullptr){InventoryChangeEvent result{14,{}};return IdentifyQuestRemoval(player,&base,stack,result);};
 InventoryChangeEvent result{14,{}};
 assert(IdentifyQuestRemoval(player,&base,nullptr,result)&&result.Item.Count==-1&&result.Item.IsQuestItem&&result.QuestRef==20);
 player.total=2;assert(!probe());assert(probe(&exact));
 player.total=0;assert(!probe());player.total=1;
 stacks.push_back(&duplicate);assert(!probe());stacks.pop_back();
 exact.count.count=2;assert(!probe()&&!probe(&exact));exact.count.count=1;
 exact.hasCount=false;assert(probe());
 exact.stopped=true;assert(probe());exact.stopped=false;
 exact.questItem=false;assert(!probe());exact.questItem=true;
 stacks={&ordinary};assert(!probe());stacks.clear();assert(!probe());
 player.changes.entries=nullptr;assert(!probe());
}
''')

run('one unique quest reward and immutable recipient',headers+'''
#include <UniqueQuestReward.h>
int main(){
    using namespace UniqueQuestReward;
    const auto& azura=Catalog[0];const auto& black=Catalog[1];
    assert(FindSource(azura.Quest,"QF_DA01_00028AD6","Fragment_15")==&azura);
    assert(FindSource(black.Quest,"qf_da01_00028ad6","FRAGMENT_17")==&black);
    assert(!FindSource(azura.Quest,"QF_DA01_00028AD6","Fragment_13"));
    assert(!FindSource(azura.Quest+1,"QF_DA01_00028AD6","Fragment_15"));
    assert(!FindSource(azura.Quest,"WrongScript","Fragment_15"));
    const auto key=TradeProperties::FormKey{"skyrim.esm",azura.Quest}.Encode();
    std::vector<CampaignJournal::Operation> ops={{"1","quest-progress-v1",key+" 1 1 0 7 101"},
        {"2","quest-progress-v1",key+" 1 0 100 7 202"}};
    assert(KnownQuest(ops,azura.Quest)&&StageSource(ops,azura)==202&&!StageSource(ops,black));
    assert(!Read(ops,azura.Quest)->Item);
    auto offer=Decode("reward-offer "+std::to_string(azura.Item));assert(offer&&!offer->Choice);
    auto select=Decode("reward-choice "+std::to_string(azura.Item)+" 9");assert(select&&select->Choice&&select->Peer==9);
    assert(!Decode("reward-choice 15 9")&&!Decode("reward-choice "+std::to_string(azura.Item)+" 0"));
    ops.push_back({"3","quest-unique-offer-v1",std::to_string(azura.Item)+" 202"});
    auto state=Read(ops,azura.Quest);assert(state&&state->Source==202&&!state->Recipient);
    ops.push_back({"4","quest-unique-choice-v1",std::to_string(azura.Item)+" 202 101"});
    state=Read(ops,azura.Quest);assert(state&&state->Recipient==101);
    ops.push_back({"5","quest-unique-choice-v1",std::to_string(azura.Item)+" 202 202"});
    assert(!Read(ops,azura.Quest));
    ops.pop_back();ops.push_back({"5","quest-unique-offer-v1",std::to_string(black.Item)+" 101"});
    assert(!Read(ops,azura.Quest));
}
''', ['-I'+str(code/'common')])

# Native-first acceptance: execute the real ordinary STR object handlers,
# not a second implementation of locks, doors, or personal jail stashes.
objects = 'client/Services/Generic/ObjectService.cpp'
stash = extract(objects, 'Set<const TESObjectREFR*> GetPlayerStashContainers()', 'void ObjectService::ResetWorldTracking(')
reset_doors = extract(objects, 'void ObjectService::ResetWorldTracking(', 'void ObjectService::OnDisconnected(')
door_result=extract(objects,'static uint8_t DoorResult(', 'void ObjectService::OnActivate(')
wire_door=(code/'encoding/Structs/EstateDoor.h').read_text().replace('#pragma once','')
activate = extract(objects, 'void ObjectService::ObserveEstateDoor(', 'void ObjectService::OnLockChange(')
lock = extract(objects, 'void ObjectService::OnLockChangeNotify(', 'void ObjectService::OnScriptAnimationEvent(')
run('campaign physical doors, locks and activators stay local; legacy STR and confiscated inventory unchanged', headers+'''
template<class T> using Set=std::set<T>;
enum class FormType{Door=0x1D,Container=0x1C,Activator=0x18,TalkingActivator=0x19,Static=0x22,StaticCollection=0x23,MovableStatic=0x24,Furniture=0x28,Book=27,Character=62};
struct TESObjectCELL{
 uint32_t formID=10; void* worldspace{}; bool attached=true;
 bool IsAttached() const { return attached; }
};
struct PlayerCharacter {
 TESObjectCELL* cell{};
 static PlayerCharacter* Get(){static PlayerCharacter p;return &p;}
 TESObjectCELL* GetParentCellEx(){return cell;}
};
struct TESForm{uint32_t formID{};FormType formType{};static TESForm* GetById(uint32_t);};
template<class T>T* Cast(TESForm* p){return static_cast<T*>(p);}
struct Lock{bool locked=false;int lockLevel=0;bool IsLocked(){return locked;}void SetLock(bool b){locked=b;}};
struct Actor{};
struct TESObjectREFR:TESForm{
 enum OpenState{kNone=0,kOpen,kOpening,kClosed,kClosing};
 TESForm base{};TESForm* baseForm=&base;TESObjectCELL cell;Lock lock;
 bool hasLock=false;int lockChanges=0,activations=0,sets=0;OpenState state=kClosed;Actor* activator{};
 bool loaded=true; void* GetNiNode(){return loaded?this:nullptr;}
 TESObjectCELL* GetParentCellEx(){return &cell;}
 Lock* GetLock(){return hasLock?&lock:nullptr;}
 Lock* CreateLock(){hasLock=true;return &lock;}
 void LockChange(){++lockChanges;}
 OpenState GetOpenState(){return state;}
 void Activate(Actor* a,int,void*,int,int){activator=a;++activations;if(base.formType==FormType::Door)state=state==kClosed?kOpen:kClosed;}
} door,stashA,stashB,other,questChestA,questChestB,proxy;
bool doorPresent=true;
TESForm* TESForm::GetById(uint32_t id){return id==1&&doorPresent?&door:nullptr;}
struct TESFaction{struct{TESObjectREFR* playerInventoryContainer{};TESObjectREFR* stolenGoodsContainer{};}crimeData;};
struct ModManager{std::vector<TESFaction*> factions;static ModManager* Get(){static ModManager m;return &m;}};
namespace NativeTrade{bool IsProxy(const TESObjectREFR* p){return p==&proxy;}bool IsSharedContainer(const TESObjectREFR* p){return p==&stashA;}}
namespace CampaignReplication{struct Link{enum class Mode{Ready,Disabled,Faulted};};}
namespace CampaignAccess{auto mode=CampaignReplication::Link::Mode::Disabled;auto Mode(){return mode;}}
namespace HomeInstance{bool ManagedCell(uint32_t id){return id==99;}bool SharedEstateInterior(uint32_t id){return id==11;}}
namespace Workbench{bool owned=false,ordinary=false;bool Owns(const TESObjectREFR*){return owned;}bool OrdinaryRoute(const TESObjectREFR*){return ordinary;}}
struct World{
 struct ModSystem{
  uint32_t GetGameId(uint32_t id){return id;}
  bool GetServerModId(uint32_t id,uint32_t& result){result=id;return id!=0;}
 } mods;
 static World& Get(){static World w;return w;}
 ModSystem& GetModSystem(){return mods;}
 bool loading=false; bool IsLoadingSave() const {return loading;}
};
Actor remote;namespace Utils{template<class T>T* GetByServerId(uint32_t id){return id==2?&remote:nullptr;}}
namespace spdlog{template<class...T>void error(T&&...){} template<class...T>void info(T&&...){}}
bool SharedEstateDoor(TESObjectREFR* o){return o->cell.formID==11&&o->base.formType==FormType::Door;}
struct PapyrusService{static const void* Get(const char*,const char*){return &door;}};
template<class Ret,class Obj,class Arg>struct PapyrusFunction{
 const void* fn;void operator()(Obj* o,Arg open){o->state=open?Obj::kOpen:Obj::kClosed;++o->sets;}
};
struct NotifyActivate{uint32_t Id,ActivatorId;int PreActivationOpenState;};
struct ActivateRequest{uint32_t Id,CellId;uint8_t PreActivationOpenState;};
struct NotifyLockChange{uint32_t Id;bool IsLocked;int LockLevel;};
struct UpdateEvent{};
struct ObjectService{
 World& m_world=World::Get();
 struct Transport{
  std::vector<ActivateRequest> sent;
  bool IsConnected() const {return true;}
  bool Send(const ActivateRequest& request){sent.push_back(request);return true;}
 } m_transport;
 uint32_t m_estateDoorCell{};
 std::map<uint32_t,uint8_t> m_pendingEstateDoors;
 struct EstateDoorObservation{uint8_t Before;std::chrono::steady_clock::time_point Expires;};
 std::map<uint32_t,EstateDoorObservation> m_localEstateDoors;
 std::chrono::steady_clock::time_point m_estateDoorRetryAt{};
 void OnActivateNotify(const NotifyActivate&) noexcept;
 void OnLockChangeNotify(const NotifyLockChange&) noexcept;
 void QueueEstateDoor(uint32_t,uint8_t) noexcept;
 void ObserveEstateDoor(TESObjectREFR&,uint8_t,uint8_t) noexcept;
 void PublishEstateDoor(TESObjectREFR&,uint8_t) noexcept;
 void ResetWorldTracking() noexcept;
 void OnUpdate(const UpdateEvent&) noexcept;
};
'''+wire_door+stash+door_result+reset_doors+activate+lock+'''
int main(){
 TESFaction faction{{&stashA,&stashB}};
 ModManager::Get()->factions={nullptr,&faction};
 questChestA.formID=0x39CF1;questChestB.formID=0x3EF03;
 auto exclusions=GetPlayerStashContainers();
 assert(exclusions.size()==2&&!ShouldSyncObject(&stashA,exclusions)&&!ShouldSyncObject(&stashB,exclusions));
 assert(!ShouldSyncObject(&questChestA,exclusions)&&!ShouldSyncObject(&questChestB,exclusions));
 assert(!ShouldSyncObject(&proxy,exclusions)&&!ShouldSyncObject(nullptr,exclusions));
 assert(ShouldSyncObject(&other,exclusions)&&ShouldSyncObject(&door,exclusions));
 ObjectService svc;door.base.formType=FormType::Door;
 svc.OnActivateNotify({1,2,TESObjectREFR::kClosed});
 assert(door.state==TESObjectREFR::kOpen&&door.activations==1&&door.activator==&remote);
 svc.OnActivateNotify({1,2,TESObjectREFR::kClosed}); // repeated opening must not close it
 assert(door.state==TESObjectREFR::kOpen&&door.activations==1);
 svc.OnActivateNotify({1,2,TESObjectREFR::kOpen});
 assert(door.state==TESObjectREFR::kClosed&&door.activations==2);
 svc.OnActivateNotify({1,3,TESObjectREFR::kClosed});assert(door.activations==2);
 // Missing native state must not be interpreted as matching peer state.
 door.state=TESObjectREFR::kNone;
 svc.OnActivateNotify({1,2,TESObjectREFR::kNone});assert(door.activations==2);
 svc.OnActivateNotify({1,2,TESObjectREFR::kClosed});assert(door.activations==2);
 door.state=TESObjectREFR::kClosed;
 svc.OnActivateNotify({1,2,TESObjectREFR::kNone});assert(door.activations==2);
 svc.OnLockChangeNotify({1,true,50});
 assert(door.hasLock&&door.lock.locked&&door.lock.lockLevel==50&&door.lockChanges==1);
 svc.OnLockChangeNotify({1,false,50});assert(!door.lock.locked&&door.lockChanges==2);
 svc.OnLockChangeNotify({1,false,50});assert(door.lockChanges==2);
 door.cell.formID=99;svc.OnActivateNotify({1,2,TESObjectREFR::kClosed});svc.OnLockChangeNotify({1,true,50});
 assert(door.activations==2&&!door.lock.locked&&door.lockChanges==2); // managed objects stay on their existing route
 door.base.formType=FormType::Activator;Workbench::ordinary=true;
 svc.OnActivateNotify({1,2,TESObjectREFR::kClosed});assert(door.activations==3);
 Workbench::owned=true;svc.OnActivateNotify({1,2,TESObjectREFR::kClosed});assert(door.activations==3);
 Workbench::owned=false;Workbench::ordinary=false;
 // The actual incoming handlers must not open/close or unlock a peer's
 // geometry in campaign mode, including stale legacy packets.
 CampaignAccess::mode=CampaignReplication::Link::Mode::Ready;
 door.cell.formID=10;door.base.formType=FormType::Door;
 svc.OnActivateNotify({1,2,TESObjectREFR::kClosed});
 svc.OnLockChangeNotify({1,true,50});
 assert(door.activations==3&&!door.lock.locked&&door.lockChanges==2);
 for(auto t:{FormType::Activator,FormType::TalkingActivator,FormType::Container,
             FormType::Static,FormType::StaticCollection,FormType::MovableStatic}){
    door.base.formType=t;assert(LocalPhysicalActivation(&door));
    svc.OnActivateNotify({1,2,TESObjectREFR::kClosed});assert(door.activations==3);
 }
 for(auto t:{FormType::Book,FormType::Character,FormType::Furniture}){
    door.base.formType=t;assert(!LocalPhysicalActivation(&door));
 }
 door.base.formType=FormType::Door;
 PlayerCharacter::Get()->cell=&door.cell;
 auto retry=[&]{svc.m_estateDoorRetryAt={};svc.OnUpdate({});};
 svc.OnActivateNotify({1,0,EstateDoor::Open});retry();assert(door.sets==0); // ordinary dungeon door
 door.cell.formID=11;
 door.cell.attached=false;doorPresent=false;
 svc.OnActivateNotify({1,0,EstateDoor::Open});retry();
 assert(svc.m_pendingEstateDoors.at(1)==EstateDoor::Open&&door.sets==0);
 door.cell.attached=true;retry();assert(door.sets==0); // reference not registered yet
 doorPresent=true;door.loaded=false;retry();assert(door.sets==0);
 door.loaded=true;door.state=TESObjectREFR::kNone;retry();assert(door.sets==0);
 door.state=TESObjectREFR::kOpening;retry();assert(door.sets==0); // matching animation
 door.state=TESObjectREFR::kClosed;retry();assert(door.state==TESObjectREFR::kOpen&&door.sets==1);
 svc.OnActivateNotify({1,0,EstateDoor::Open});retry();assert(door.sets==1&&svc.m_pendingEstateDoors.empty());
 svc.OnActivateNotify({1,0,EstateDoor::Closed});retry();assert(door.state==TESObjectREFR::kClosed&&door.sets==2&&door.activations==3);
 svc.OnActivateNotify({1,0,EstateDoor::Open});
 svc.OnActivateNotify({1,0,EstateDoor::Closed});
 retry();assert(door.sets==2); // newest absolute state wins during loading
 svc.OnActivateNotify({1,0,EstateDoor::Open});
 door.cell.formID=10;retry();assert(door.sets==2&&svc.m_pendingEstateDoors.empty());
 door.cell.formID=11;
 svc.OnActivateNotify({1,0,EstateDoor::Open});World::Get().loading=true;retry();
 assert(door.sets==2&&svc.m_pendingEstateDoors.empty());
 World::Get().loading=false;
 door.formID=1;door.state=TESObjectREFR::kClosed;
 svc.ObserveEstateDoor(door,EstateDoor::Closed,EstateDoor::Closed);
 svc.OnActivateNotify({1,0,EstateDoor::Open});retry();
 assert(svc.m_transport.sent.empty()&&door.sets==2); // peer state cannot be mistaken for our activation
 door.state=TESObjectREFR::kOpening;retry();
 assert(svc.m_localEstateDoors.empty()&&svc.m_pendingEstateDoors.empty()&&door.sets==2);
 assert(svc.m_transport.sent.size()==1&&svc.m_transport.sent[0].Id==1&&svc.m_transport.sent[0].CellId==11&&
        svc.m_transport.sent[0].PreActivationOpenState==EstateDoor::Open);
 door.state=TESObjectREFR::kOpen;
 svc.ObserveEstateDoor(door,EstateDoor::Open,0);
 svc.m_localEstateDoors.at(1).Expires={};
 retry();assert(svc.m_transport.sent.size()==1&&svc.m_localEstateDoors.empty());
 svc.ObserveEstateDoor(door,EstateDoor::Open,0);
 svc.ResetWorldTracking();door.state=TESObjectREFR::kClosed;retry();assert(svc.m_transport.sent.size()==1);
 door.cell.formID=10;
 CampaignAccess::mode=CampaignReplication::Link::Mode::Faulted;
 door.base.formType=FormType::Door;
 assert(LocalPhysicalActivation(&door));
 svc.OnActivateNotify({1,2,TESObjectREFR::kClosed});assert(door.activations==3);
 CampaignAccess::mode=CampaignReplication::Link::Mode::Disabled;
 door.base.formType=FormType::Door;
 assert(!LocalPhysicalActivation(&door));
 svc.OnActivateNotify({1,2,TESObjectREFR::kClosed});assert(door.activations==4);
}
''')
physical_objects=(code/objects).read_text()
assert 'if (LocalPhysicalActivation(acEvent.pObject))' in physical_objects
assert 'if (!m_transport.IsConnected() || LocalPhysicalWorld())' in physical_objects
assert 'if (!LocalPhysicalWorld() && objectData.CurrentLockData != LockData{})' in physical_objects
assert 'if (!LocalPhysicalWorld())\n            if (Lock* pLock = pObject->GetLock())' in physical_objects
assert 'objectData.CurrentInventory = pObject->GetInventory();' in physical_objects
assert 'pObject->SetInventoryRetainingQuestItems(currentInventory, objectData.CurrentInventory);' in physical_objects
assert 'pObject->SetInventory(objectData.CurrentInventory);' in physical_objects
assert physical_objects.index('acEvent.pObject->Activate(acEvent.pActivator') < physical_objects.index('LocalPhysicalActivation(acEvent.pObject)')
print('PASS campaign local physical state preserves native activation, object inventory snapshots and existing leases',flush=True)

# The original server still relays weather and optional combat XP; test the
# actual network handler branches. An in-memory transport represents recipients.
serverObjects=extract('server/Services/ObjectService.cpp','void ObjectService::OnActivate(', 'void ObjectService::OnLockChange(')
serverDoors=(extract('server/Services/ObjectService.cpp','void ObjectService::UseEstateDoorCampaign(', 'ObjectService::ObjectService(')
    +extract('server/Services/ObjectService.cpp','void ObjectService::OnUpdate(', '// TODO(cosideci): the cell handling'))
weather=extract('server/Services/WeatherService.cpp','void WeatherService::OnWeatherChange(', 'void WeatherService::OnRequestCurrentWeather(')
weather_source=(code/'server/Services/WeatherService.cpp').read_text()
weather += weather_source[weather_source.index('void WeatherService::OnRequestCurrentWeather('):]
xp=extract('server/Services/CharacterService.cpp','void CharacterService::OnSyncExperienceRequest(', 'void CharacterService::OnDialogueRequest(')
run('ordinary object routing, weather cache and configurable native combat XP',headers+'''
struct GameId{uint32_t ModId{},BaseId{};explicit operator bool()const{return BaseId!=0;}bool operator==(const GameId&)const=default;};
struct ActivateRequest{GameId CellId,Id;uint32_t ActivatorId;int PreActivationOpenState;};
struct NotifyActivate{GameId Id;uint32_t ActivatorId{};int PreActivationOpenState{};};
struct RequestWeatherChange{GameId Id;};struct RequestCurrentWeather{};struct NotifyWeatherChange{GameId Id;};
struct SyncExperienceRequest{float Experience;};struct NotifySyncExperience{float Experience;};
struct Cell{GameId Cell;GameId WorldSpaceId{};bool estate=false;bool HasExteriorEstate()const{return estate;}};
struct Player{
 Cell location;uint32_t character=1;int party=1;std::vector<NotifyActivate> acts;std::vector<NotifyWeatherChange> weather;
 Cell GetCellComponent()const{return location;}
 const uint32_t* GetCharacter()const{return character?&character:nullptr;}
 int GetParty()const{return party;}
 void Send(const NotifyActivate& n){acts.push_back(n);}
 void Send(const NotifyWeatherChange& n){weather.push_back(n);}
};
template<class T>struct PacketEvent{Player* pPlayer;T Packet;Player* GetSender()const{return pPlayer;}};
namespace HomeScope{bool Private(uint32_t id){return id==99;}}
struct Party{GameId CachedWeather;};
struct ModsComponent{
 struct Mod{uint32_t id{};};
 std::map<std::string,Mod> standard{{"hearthfires.esm",{0}}},lite;
 const auto& GetStandardMods()const{return standard;}
 const auto& GetLiteMods()const{return lite;}
};
struct World{
 std::vector<Player*> players;Party party;
 ModsComponent mods;
 World& ctx(){return *this;}
 template<class T>const T& at(){return mods;}
 World& GetPartyService(){return *this;}
 Party* GetPlayerParty(Player* p){return p->party?&party:nullptr;}
 const auto& GetPlayerManager()const{return players;}
};
namespace InventoryEvidence{std::string CanonicalPlugin(std::string_view name){return std::string(name);}}
namespace TradeProperties{
 struct Form{std::string Plugin="hearthfires.esm";uint32_t Local=5;bool Valid()const{return true;}};
 std::optional<Form> DecodeForm(std::string_view value){return value=="hearthfire-door"?std::optional<Form>(Form{}):std::nullopt;}
}
namespace CampaignJournal {enum class Result{Accepted,StorageError};}
namespace CampaignReplication{struct Link{enum class Mode{Ready,Failed};};}
namespace CampaignAccess {
 uint64_t Character(const Player& p){return p.character;}
 struct Link {
    uint64_t Campaign=1;
    CampaignReplication::Link::Mode mode=CampaignReplication::Link::Mode::Ready;
    auto State()const{return mode;}
    struct JournalMock {
        struct Head{uint32_t Revision{};};
        struct Op{std::string Id,Kind,Payload;};
        bool blocked{};
        std::vector<Op> rows;
        const auto& Operations()const{return rows;}
        Head Current(){return {static_cast<uint32_t>(rows.size())};}
        CampaignJournal::Result AppendDeferred(Head head,Op op){
            assert(head.Revision==rows.size());
            if(blocked)return CampaignJournal::Result::StorageError;
            rows.push_back(std::move(op));
            return CampaignJournal::Result::Accepted;
        }
    } Journal;
 };
 Link& Authority(){static Link link;return link;}
}
std::string EstateDoorRoom(World&,Player& p){
 return CampaignAccess::Authority().Campaign&&p.character&&p.location.Cell.BaseId==10?"10 ":"";
}
std::string EstateDoorReference(World&,GameId id){return id.BaseId==5?"hearthfire-door":"";}
void SendEstateDoor(Player& p,GameId id,int state){p.Send({id,0,state});}
const std::string EstateDoorRecord="estate-door-v1";
namespace spdlog{template<class...T>void info(T&&...){}template<class...T>void error(T&&...){}template<class...T>void warn(T&&...){}}
struct GameServer{
 static GameServer* Get(){static GameServer s;return &s;}
 int weatherRelays=0,xpRelays=0;float xp=0;Player* sender{};int group=0;
 void SendToPartyInRange(const NotifyWeatherChange&,int p,uint32_t,Player* s){++weatherRelays;group=p;sender=s;}
 void SendToParty(const NotifySyncExperience& n,int p,Player* s){++xpRelays;xp=n.Experience;group=p;sender=s;}
};
bool bEnableXpSync=false;
struct UpdateEvent{};
struct ObjectService{
 World& m_world;
 uint64_t m_estateDoorCampaign{};
 std::map<std::string,uint8_t> m_pendingEstateDoors;
 std::chrono::steady_clock::time_point m_nextEstateDoorWrite{};
 void OnActivate(const PacketEvent<ActivateRequest>&) noexcept;
 void OnUpdate(const UpdateEvent&) noexcept;
 void UseEstateDoorCampaign(uint64_t) noexcept;
 void SendEstateDoors(Player&) noexcept;
};
struct WeatherService{World& m_world;void OnWeatherChange(const PacketEvent<RequestWeatherChange>&)const noexcept;void OnRequestCurrentWeather(const PacketEvent<RequestCurrentWeather>&)const noexcept;};
struct CharacterService{void OnSyncExperienceRequest(const PacketEvent<SyncExperienceRequest>&)const noexcept;};
'''+wire_door+serverDoors+serverObjects+weather+xp+'''
int main(){
 Player a,b,c; a.location.Cell=b.location.Cell={0,10};c.location.Cell={0,11};
 World world{{&a,&b,&c}};ObjectService objects{world};
 objects.OnActivate({&a,{{0,10},{0,5},1,2}});
 assert(a.acts.empty()&&c.acts.empty()&&b.acts.size()==1);
 assert(b.acts[0].Id==(GameId{0,5})&&b.acts[0].ActivatorId==1&&b.acts[0].PreActivationOpenState==2);
 b.location.estate=true;objects.OnActivate({&a,{{0,10},{0,5},1,2}});assert(b.acts.size()==1);
 objects.OnActivate({&a,{{0,11},{0,5},1,EstateDoor::Open}});
 assert(a.acts.empty()&&c.acts.empty()&&b.acts.size()==1);
 b.location.estate=false;
 auto& link=CampaignAccess::Authority();
 objects.OnActivate({&a,{{0,10},{0,5},1,EstateDoor::Open}});
 assert(a.acts.size()==1&&b.acts.size()==2&&c.acts.empty());
 assert(link.Journal.rows.empty()); // live relay before any journal write
 objects.OnUpdate({});
 assert(link.Journal.rows.size()==1&&link.Journal.rows.back().Payload=="10 hearthfire-door 6");
 link.Journal.blocked=true;
 objects.OnActivate({&b,{{0,10},{0,5},1,EstateDoor::Closed}});
 assert(a.acts.back().PreActivationOpenState==EstateDoor::Closed&&b.acts.back().PreActivationOpenState==EstateDoor::Closed);
 objects.OnUpdate({});assert(link.Journal.rows.size()==1);
 c.location.Cell={0,10};objects.SendEstateDoors(c);
 assert(c.acts.size()==1&&c.acts.back().PreActivationOpenState==EstateDoor::Closed); // catch-up beats old open on disk
 objects.OnActivate({&a,{{0,10},{0,5},1,EstateDoor::Open}});
 objects.OnActivate({&b,{{0,10},{0,5},1,EstateDoor::Closed}});
 link.Journal.blocked=false;objects.m_nextEstateDoorWrite={};objects.OnUpdate({});
 assert(link.Journal.rows.size()==2&&link.Journal.rows.back().Payload=="10 hearthfire-door 5");
 assert(objects.m_pendingEstateDoors.empty());
 c.acts.clear();objects.SendEstateDoors(c);
 assert(c.acts.size()==1&&c.acts.back().PreActivationOpenState==EstateDoor::Closed);
 link.mode=CampaignReplication::Link::Mode::Failed;
 objects.OnActivate({&a,{{0,10},{0,5},1,EstateDoor::Open}});
 objects.OnUpdate({});assert(link.Journal.rows.size()==2);
 c.acts.clear();objects.SendEstateDoors(c);
 assert(c.acts.size()==1&&c.acts.back().PreActivationOpenState==EstateDoor::Open);
 link.Campaign=2;link.Journal.rows.clear();link.mode=CampaignReplication::Link::Mode::Ready;
 c.acts.clear();objects.SendEstateDoors(c);objects.OnUpdate({});
 assert(c.acts.empty()&&objects.m_pendingEstateDoors.empty()&&link.Journal.rows.empty());
 auto* game=GameServer::Get();WeatherService svc{world};svc.OnWeatherChange({&a,{{0,42}}});
 assert(game->weatherRelays==1&&world.party.CachedWeather==(GameId{0,42}));
 svc.OnRequestCurrentWeather({&b,{}});assert(b.weather.size()==1&&b.weather[0].Id==(GameId{0,42}));
 a.party=0;svc.OnWeatherChange({&a,{{0,43}}});assert(game->weatherRelays==1&&world.party.CachedWeather==(GameId{0,42}));
 a.party=1;CharacterService cs;cs.OnSyncExperienceRequest({&a,{10.f}});assert(game->xpRelays==0);
 bEnableXpSync=true;cs.OnSyncExperienceRequest({&a,{10.f}});assert(game->xpRelays==1&&game->xp==10.f&&game->sender==&a&&game->group==1);
}
''')

client_actors = 'client/Services/Generic/CharacterService.cpp'
placed_replica = extract(client_actors, 'Actor* ReadyPlacedReplica(', 'void ReleaseLeveledDisable(')
cell_spawns = extract(client_actors, 'void CharacterService::RunPendingCellSpawns(', 'void CharacterService::RunSpawnUpdates(')
run('placed NPC snapshots wait for both the cell and the native reference', headers+'''
template<class T>using Vector=std::vector<T>;
using GameId=uint32_t;
struct Actor{
 bool loading=true;
 bool IsStillLoading() const{return loading;}
} npc;
Actor* registered=nullptr;
struct TESForm{static Actor* GetById(uint32_t id){return id==3?registered:nullptr;}};
template<class T>T* Cast(Actor* actor){return static_cast<T*>(actor);}
struct World{
 uint64_t tick=0;
 bool attached=false,allowed=true;
 GameId currentWorld{};
 uint64_t GetTick()const{return tick;}
 struct Mods{uint32_t GetGameId(uint32_t id){return id;}} mods;
 Mods& GetModSystem(){return mods;}
};
bool AcceptHomeSpawn(World& world,GameId,GameId space){return world.allowed&&space==world.currentWorld;}
bool ReplicaCell(World& world,GameId,GameId,int){return world.attached;}
struct CharacterSpawnRequest{GameId CellId,FormId; int Position;GameId WorldSpaceId{};};
std::vector<std::string> discardReasons;
namespace NpcTrace {
void Snapshot(const CharacterSpawnRequest&,uint32_t,const char* stage,const char* reason) {
    assert(std::string_view(stage)=="snapshot-discarded");
    discardReasons.emplace_back(reason);
}
}
struct CharacterService{
 World& m_world;
 struct Pending{CharacterSpawnRequest Request;uint64_t Expires;};
 mutable std::map<uint32_t,Pending> m_pendingCellSpawns;
 mutable std::vector<GameId> spawned;
 void OnCharacterSpawn(const CharacterSpawnRequest& request)const {spawned.push_back(request.FormId);}
 void RunPendingCellSpawns()const noexcept;
 struct Transport{uint32_t GetLocalPlayerId()const{return 2;}} m_transport;
};
'''+placed_replica+cell_spawns+'''
int main(){
 World world;
 CharacterService service{world,{{1,{{10,3,0},5000}}},{}};
 service.RunPendingCellSpawns();assert(service.spawned.empty());
 world.attached=true;service.RunPendingCellSpawns();assert(service.spawned.empty());
 registered=&npc;service.RunPendingCellSpawns();assert(service.spawned.empty());
 npc.loading=false;service.RunPendingCellSpawns();service.RunPendingCellSpawns();
 assert(service.spawned==std::vector<GameId>{3}&&service.m_pendingCellSpawns.empty());
 service.m_pendingCellSpawns.emplace(2,CharacterService::Pending{{10,0,0},5000});
 service.RunPendingCellSpawns();assert(service.spawned.size()==2&&service.spawned.back()==0);
 service.m_pendingCellSpawns.emplace(3,CharacterService::Pending{{10,3,0},5000});
 world.allowed=false;service.RunPendingCellSpawns();
 assert(service.spawned.size()==2&&service.m_pendingCellSpawns.empty());
 service.m_pendingCellSpawns.emplace(4,CharacterService::Pending{{10,3,0},5000});
 world.allowed=true;world.tick=5000;service.RunPendingCellSpawns();
 assert(service.spawned.size()==2&&service.m_pendingCellSpawns.empty());
 service.m_pendingCellSpawns.emplace(5,CharacterService::Pending{{10,3,0,9},10000});
 world.currentWorld=8;service.RunPendingCellSpawns();
 assert(service.spawned.size()==2&&service.m_pendingCellSpawns.empty());
 assert((discardReasons==std::vector<std::string>{"location-changed","wait-expired","location-changed"}));
}
''')

rest=extract('server/Services/CalendarService.cpp','void CalendarService::OnRest(', 'void CalendarService::OnUpdate(')
days=extract('common/DateTime.cpp','const uint32_t cDayLengthArray','void DateTime::Update(')
run('rest generations, single authoritative arrival and scoped sleep cohort',headers+'''
#include <RestAdmission.h>
#include <RestSleepPolicy.h>
#include <cmath>
#include <map>
#include <optional>
#include <vector>
struct TimeModel{float TimeScale=20.f,Time=12.f;uint32_t Year=201,Month=0,Day=1;};
struct DateTime{TimeModel m_timeModel;static uint32_t GetNumberOfDaysByMonthIndex(int);};
struct GameId{uint32_t ModId{},BaseId{};explicit operator bool()const{return BaseId!=0;}bool operator==(const GameId&)const=default;};
struct RequestRestTime{TimeModel Arrival;uint32_t Generation{};GameId Bed{};bool StartSleep{},Slept{};uint32_t Ticket{};uint8_t Admission{};};
struct ServerTimeSettings{TimeModel timeModel;uint32_t Generation{},Source{};uint8_t SleepPhase{};GameId Bed{};uint32_t Ticket{};bool AdmissionGranted{},RestCompleted{};};
struct CellIdComponent{GameId Cell{0,10},WorldSpaceId{};};
struct Vec3{float x{},y{},z{};};
namespace glm{float distance(Vec3 a,Vec3 b){return std::sqrt((a.x-b.x)*(a.x-b.x)+(a.y-b.y)*(a.y-b.y)+(a.z-b.z)*(a.z-b.z));}}
struct MovementComponent{Vec3 Position;};
struct Player{uint32_t id{};uint64_t conn=1,epoch=1;bool party=true,character=true;CellIdComponent cell;std::vector<ServerTimeSettings> messages;
 std::optional<uint32_t> GetCharacter()const{return character?std::optional(id):std::nullopt;}
 uint32_t GetId()const{return id;}uint64_t GetConnectionId()const{return conn;}uint64_t LocationEpoch()const{return epoch;}
 const CellIdComponent& GetCellComponent()const{return cell;}void Send(const ServerTimeSettings& m){messages.push_back(m);}
};
template<class T>struct PacketEvent{Player* pPlayer;T Packet;};
struct Party{std::vector<Player*> Members;};
struct World{Party party;std::map<uint32_t,MovementComponent> movement;World& GetPartyService(){return *this;}Party* GetPlayerParty(Player* p){return p->party?&party:nullptr;}const auto& GetPlayerManager()const{return party.Members;}template<class T>T* try_get(uint32_t id){auto it=movement.find(id);return it==movement.end()?nullptr:&it->second;}};
struct CalendarService{
 struct SleepPeer{uint32_t Id{};uint64_t Connection{},Location{};};
 struct SleepCohort{uint64_t Connection{};GameId Bed{},Cell{};TimeModel Start;std::vector<SleepPeer> Peers;};
 uint32_t m_restGeneration{};RestAdmission::Lease m_restLease;std::map<uint32_t,SleepCohort> m_sleepCohorts;
 World m_world;DateTime m_dateTime;int broadcasts=0,commits=0;void SendTimeResync(bool rest){++broadcasts;if(rest)++commits;}
 void OnRest(const PacketEvent<RequestRestTime>&)noexcept;
};
'''+days+rest+'''
int main(){
 CalendarService s;Player a,b,c;a.id=1;b.id=2;c.id=3;c.cell.Cell={0,11};
 s.m_world.party.Members={&a,&b,&c};s.m_world.movement={{1,{}},{2,{{50,0,0}}},{3,{}}};
 s.m_dateTime.m_timeModel={20.f,23.f,201,11,31};
 TimeModel arrival{99.f,7.f,202,0,1};GameId bed{0,50};
 const auto firstStart=s.m_dateTime.m_timeModel;
 s.OnRest({&a,{firstStart,0,bed,true,false}});
 assert(b.messages.size()==1&&b.messages[0].SleepPhase==1&&c.messages.empty());
 s.OnRest({&a,{arrival,0,bed,true,false}});assert(b.messages.size()==1);
 s.OnRest({&a,{arrival,0,bed,false,true}});
 assert(s.m_dateTime.m_timeModel.Day==1&&s.m_dateTime.m_timeModel.Year==202&&s.m_dateTime.m_timeModel.Time==7.f);
 assert(s.m_dateTime.m_timeModel.TimeScale==20.f&&s.commits==1&&s.m_restGeneration==1);
 assert(b.messages.size()==2&&b.messages.back().SleepPhase==2&&b.messages.back().Generation==0&&b.messages.back().RestCompleted);
 assert(RestSleepPolicy::Duration(b.messages[0].timeModel,b.messages[1].timeModel,DateTime::GetNumberOfDaysByMonthIndex)==8);
 s.OnRest({&b,{{1.f,9.f,202,0,1},0,bed,false,true}});
 assert(s.m_dateTime.m_timeModel.Time==7.f&&s.commits==1&&b.messages.size()==2);
 s.OnRest({&a,{{1.f,8.f,202,0,3},1}});assert(s.commits==1);
 s.OnRest({&a,{{1.f,8.f,202,1,30},1}});assert(s.commits==1);
 s.OnRest({&a,{arrival,1,bed,true,false}});++b.epoch;
 s.OnRest({&a,{{1.f,9.f,202,0,1},1,bed,false,true}});assert(s.commits==2&&b.messages.size()==3);
 s.OnRest({&a,{{1.f,10.f,202,0,1},2}});assert(s.commits==3&&b.messages.size()==3);
 b.party=false;s.OnRest({&b,{{1.f,11.f,202,0,1},3}});assert(s.commits==3);

 // Actual server route: contenders in the same generation, no unadmitted
 // native result, same-owner renewal, stale ticket, cancellation, disconnect.
 b.party=true;a.messages.clear();b.messages.clear();
 auto reserve=[&](Player& p,uint32_t ticket,uint32_t generation){
   s.OnRest({&p,{arrival,generation,{},false,false,ticket,1}});
   return p.messages.back().SleepPhase==3&&p.messages.back().AdmissionGranted;
 };
 assert(reserve(a,10,3)&&!reserve(b,11,3));
 assert(reserve(a,10,3)&&!reserve(a,12,3));
 s.OnRest({&b,{{1.f,11.f,202,0,1},3,bed,false,true,11,0}});
 assert(s.commits==3&&s.m_restLease.Ticket==10);
 s.OnRest({&b,{{1.f,11.f,202,0,1},3}});
 assert(s.commits==3&&s.m_restLease.Ticket==10);
 s.OnRest({&a,{arrival,3,{},false,false,9,2}});assert(s.m_restLease.Ticket==10);
 s.OnRest({&a,{arrival,3,{},false,false,10,2}});assert(!s.m_restLease.Ticket);
 assert(reserve(b,11,3));
 ++b.conn;assert(reserve(a,12,3)); // stale connection no longer owns admission
 s.OnRest({&a,{s.m_dateTime.m_timeModel,3,bed,true,false,12,0}});
 s.OnRest({&a,{{1.f,12.f,202,0,1},3,bed,false,true,12,0}});
 assert(s.commits==4&&s.m_restGeneration==4&&!s.m_restLease.Ticket);
 s.OnRest({&b,{{1.f,13.f,202,0,1},3,bed,false,true,11,0}});
 assert(s.commits==4);
 assert(reserve(b,13,4));
 s.m_restLease.Expires=0;
 assert(reserve(a,14,4));
 // A late/duplicate response cannot authorize a different generation or
 // a second callback once local confirmation has occurred.
 assert(RestAdmission::CanConfirm(100,14,101,4,4,false));
 assert(!RestAdmission::CanConfirm(101,14,101,4,4,false));
 assert(!RestAdmission::CanConfirm(100,0,101,4,4,false));
 assert(!RestAdmission::CanConfirm(100,14,101,4,5,false));
 assert(!RestAdmission::CanConfirm(100,14,101,4,4,true));
 // The exact native start/arrival difference, including a year boundary.
 assert(RestSleepPolicy::Duration(firstStart,arrival,DateTime::GetNumberOfDaysByMonthIndex)==8);
 assert(!RestSleepPolicy::Duration(arrival,firstStart,DateTime::GetNumberOfDaysByMonthIndex));
 assert(!RestSleepPolicy::Duration(firstStart,TimeModel{20.f,1.f,202,1,1},DateTime::GetNumberOfDaysByMonthIndex));
 assert(!RestSleepPolicy::Duration(firstStart,TimeModel{20.f,7.3f,202,0,1},DateTime::GetNumberOfDaysByMonthIndex));
 using Mode=RestSleepPolicy::Mode;
 assert(RestSleepPolicy::Select(false,false,0)==Mode::Vanilla);
 assert(RestSleepPolicy::Select(true,true,0)==Mode::Vanilla);
 assert(RestSleepPolicy::Select(true,true,1)==Mode::Survival);
 assert(RestSleepPolicy::Select(true,false,0)==Mode::Unavailable);
 assert(RestSleepPolicy::Select(true,true,2)==Mode::Unavailable);
 float amount{};assert(RestSleepPolicy::RestoreAmount(8,12.5f,amount)&&amount==100.f);
 assert(!RestSleepPolicy::RestoreAmount(0,12.5f,amount)&&!RestSleepPolicy::RestoreAmount(25,12.5f,amount));
 assert(!RestSleepPolicy::RestoreAmount(8,-1.f,amount)&&!RestSleepPolicy::RestoreAmount(8,std::numeric_limits<float>::infinity(),amount));
}
''',['-I'+str(code/'common')])


# Verify the approved weather policy against real client handlers, including
# party leadership changes and a delayed response after leaving the loaded area.
weather_client = (code/'client/Services/Generic/WeatherService.cpp').read_text()
weather_client = weather_client[weather_client.index('void WeatherService::OnDisconnected('):]
run('regional weather when apart; existing party weather on approach and handoff',headers+'''
namespace entt{struct registry{};using entity=int;}
struct GameId{uint32_t ModId{},BaseId{};};
struct TESForm{uint32_t formID{};static TESForm* GetById(uint32_t);};
struct TESWeather:TESForm{} regional{{10}},remoteWeather{{20}},mapWeather{{0xA6858}};
TESForm* TESForm::GetById(uint32_t id){return id==10?&regional:id==20?&remoteWeather:id==0xA6858?&mapWeather:nullptr;}
template<class T>T* Cast(TESForm* p){return static_cast<T*>(p);}
struct Sky{
 TESWeather* current=&regional;bool forced=false;int releases=0;
 static Sky* Get(){static Sky s;return &s;}
 TESWeather* GetWeather(){return current;}
 void ForceWeather(TESWeather* weather){current=weather;forced=true;}
 void ReleaseWeatherOverride(){current=&regional;forced=false;++releases;}
};
struct PlayerComponent{uint32_t Id{};};
struct PartyService{bool in=true,leader=false;uint32_t leaderId=2;bool IsInParty()const{return in;}bool IsLeader()const{return leader;}uint32_t GetLeaderPlayerId()const{return leaderId;}};
struct World:entt::registry{
 PartyService party;std::map<int,PlayerComponent> players;
 PartyService& GetPartyService(){return party;}
 struct ModSystem{uint32_t GetGameId(GameId id){return id.BaseId;}bool GetServerModId(uint32_t id,GameId& out){out={0,id};return true;}} mods;
 ModSystem& GetModSystem(){return mods;}
 template<class T>T* try_get(int id){auto it=players.find(id);return it==players.end()?nullptr:&it->second;}
 template<class T>T& get(int id){return players.at(id);}
 struct View{World& world;std::vector<int> ids;auto begin(){return ids.begin();}auto end(){return ids.end();}
  template<class T>T& get(int id){return world.get<T>(id);}
 };
 template<class T>View view(){View v{*this,{}};for(auto& [id,p]:players)v.ids.push_back(id);return v;}
};
struct RequestCurrentWeather{};struct RequestWeatherChange{GameId Id;};struct NotifyWeatherChange{GameId Id;};
struct TransportService{bool online=true;int requests=0;std::vector<uint32_t> published;
 bool IsOnline(){return online;}void Send(RequestCurrentWeather){++requests;}void Send(RequestWeatherChange p){published.push_back(p.Id.BaseId);}
};
struct DisconnectedEvent{};struct PartyJoinedEvent{bool IsLeader;};struct PartyLeftEvent{};
namespace spdlog{template<class...T>void error(T&&...){}}
struct WeatherService{
 World& m_world;TransportService& m_transport;uint32_t m_cachedWeatherId{};bool m_followingWeather{};
 void RefreshPartyWeather()noexcept;void OnDisconnected(const DisconnectedEvent&)noexcept;
 void OnPartyJoinedEvent(const PartyJoinedEvent&)noexcept;void OnPartyLeftEvent(const PartyLeftEvent&)noexcept;
 void OnWaitingFor3DRemoved(entt::registry&,entt::entity)noexcept;void OnPlayerComponentRemoved(entt::registry&,entt::entity)noexcept;
 void OnWeatherChange(const NotifyWeatherChange&)noexcept;void RunWeatherUpdates(double)noexcept;
 void ToggleGameWeatherSystem(bool)noexcept;void SetCachedWeather()noexcept;
};
'''+weather_client+'''
int main(){
 World world;TransportService transport;WeatherService service{world,transport};auto* sky=Sky::Get();
 service.OnPartyJoinedEvent({false});
 assert(!sky->forced&&!service.m_followingWeather&&transport.requests==0);
 service.OnWeatherChange({{0,20}});assert(!sky->forced);
 world.players[2]={2};
 service.OnWaitingFor3DRemoved(world,2);assert(service.m_followingWeather&&transport.requests==1);
 service.OnWeatherChange({{0,20}});assert(sky->forced&&sky->current==&remoteWeather);
 sky->current=&regional;service.RunWeatherUpdates(0);assert(sky->current==&remoteWeather);
 service.OnPlayerComponentRemoved(world,2);world.players.erase(2);
 assert(!sky->forced&&!service.m_followingWeather&&sky->current==&regional);
 service.OnWeatherChange({{0,20}});service.RunWeatherUpdates(0);assert(!sky->forced);
 world.players[2]={2};service.OnWaitingFor3DRemoved(world,2);
 service.OnWeatherChange({{0,20}});assert(sky->forced);
 world.party.leader=true;world.party.leaderId=1;service.RefreshPartyWeather();
 assert(!sky->forced&&!service.m_followingWeather&&transport.published==std::vector<uint32_t>{10});
 service.OnWeatherChange({{0,20}});assert(!sky->forced);
 world.party.leader=false;world.party.leaderId=2;service.RefreshPartyWeather();
 assert(service.m_followingWeather&&transport.requests==3);
 service.OnWeatherChange({{0,20}});assert(sky->forced);
 world.party.in=false;service.OnPartyLeftEvent({});service.OnWeatherChange({{0,20}});assert(!sky->forced);
 transport.online=false;service.OnDisconnected({});assert(!service.m_followingWeather);
}
''')
party_info=extract('client/Services/Generic/PartyService.cpp','void PartyService::OnPartyInfo(', 'void PartyService::OnPartyInvite(')
assert 'm_world.ctx().at<WeatherService>().RefreshPartyWeather();' in party_info
assert 'if (leaderChanged)' in party_info
assert 'm_leaderPlayerId = acPartyInfo.LeaderPlayerId;' in party_info
assert 'Console::Setting bEnableXpSync{"Gameplay:bEnableXpSync", "Syncs combat XP within the party", false};' in (code/'server/Services/CharacterService.cpp').read_text()
print('PASS individual combat XP default and party weather handoff integration',flush=True)


# Verify actual transient cell lifecycle, not native ESS persistence or reset.
leave_cell=extract('server/Services/ObjectService.cpp','void ObjectService::OnPlayerLeaveCellEvent(', '// NOTE: this whole system')
run('ordinary object lifecycle: one player remains versus empty cell',headers+'''
namespace entt{using entity=uint32_t;}
template<class T>using Vector=std::vector<T>;
struct CellIdComponent{uint32_t Cell;};
struct ObjectComponent{};
struct Player{CellIdComponent location;const CellIdComponent& GetCellComponent()const{return location;}};
struct PlayerLeaveCellEvent{uint32_t OldCell;};
struct World{
 std::vector<Player*> players;
 std::map<entt::entity,CellIdComponent> objects;
 const auto& GetPlayerManager()const{return players;}
 struct View{
  World& w;std::vector<entt::entity> ids;
  auto begin(){return ids.begin();}auto end(){return ids.end();}
  template<class T>const T& get(entt::entity id){return w.objects.at(id);}
 };
 template<class... T>View view(){View v{*this,{}};for(auto& [id,cell]:objects)v.ids.push_back(id);return v;}
 void destroy(entt::entity id){assert(objects.erase(id)==1);}
};
struct ObjectService{World& m_world;void OnPlayerLeaveCellEvent(const PlayerLeaveCellEvent&) noexcept;};
'''+leave_cell+'''
int main(){
 Player a{{10}},b{{10}};World world{{&a,&b},{{1,{10}},{2,{10}},{3,{11}}}};
 ObjectService service{world};
 a.location.Cell=11;
 service.OnPlayerLeaveCellEvent({10});assert(world.objects.size()==3);
 b.location.Cell=11;
 service.OnPlayerLeaveCellEvent({10});
 assert(world.objects.size()==1&&world.objects.contains(3));
 service.OnPlayerLeaveCellEvent({10});assert(world.objects.size()==1);
 service.OnPlayerLeaveCellEvent({11});assert(world.objects.size()==1);
}
''')


# Native additions/consumption: exercise the changed actual hooks. The
# identity resolver is independently tested above; this mock controls whether
# a native stack is exact and how much the engine actually changes.
adds=extract('client/Games/Skyrim/TESObjectREFR.cpp','void TP_MAKE_THISCALL(HookAddInventoryItem,','// A native QF RemoveItem')
removes=extract('client/Games/Skyrim/TESObjectREFR.cpp','BSPointerHandle<TESObjectREFR>*\nTP_MAKE_THISCALL(HookRemoveInventoryItem,','void TP_MAKE_THISCALL(HookRotateX,')
run('confirmed native inventory deltas and nested pickup guard',headers+'''
#include <QuestPickupInventoryScope.h>
#include <HomeCityPurchase.h>
namespace CityHomeClient {uint32_t context{},waive{},paid{};uint32_t ChargeContext(){return context;}bool SkipCharge(uint32_t cell){return cell==waive;}void ObservedDebit(uint32_t cell,uint32_t count,uint64_t epoch){assert(cell==context&&epoch==1);paid+=count;}}
uint64_t ScriptedTravelEpoch(){return 1;}
#define TP_MAKE_THISCALL(name,cls,...) name(cls* apThis,__VA_ARGS__)
struct TESBoundObject{uint32_t formID=40;};
struct ExtraDataList{bool quest{};};
struct Inventory{struct Entry{uint32_t BaseId{};int32_t Count{};bool IsQuestItem{};};};
struct InventoryChangeEvent{
 uint32_t FormId;Inventory::Entry Item;uint32_t QuestId{},QuestRef{},QuestAlias{};uint64_t DropToken{};bool Drop{};
 // Match the real InventoryChangeEvent constructors: the third argument
 // sets Drop, not QuestId as aggregate initialization would.
 InventoryChangeEvent(uint32_t form,Inventory::Entry item,bool drop=false):FormId(form),Item(std::move(item)),Drop(drop){}
};
// The real ObserveLocal implementation is exercised by check_live_drop.py.
namespace LiveDropClient{
struct Observation{int32_t Count{};uint64_t Token{};bool Drop{};};
Observation ObserveLocal(uint32_t handle,uint32_t,int32_t requested,int64_t debit){
 if(debit<=0||debit>requested)return {};
 return {static_cast<int32_t>(debit),handle?1000+static_cast<uint64_t>(debit):0,handle!=0};
}}
struct TESObjectREFR{
 uint32_t formID=14;int64_t count{};int add{},remove{},calls{};bool exact{};
 int64_t GetItemCountInInventory(TESBoundObject*){return count;}
 void GetItemFromExtraData(Inventory::Entry& e,ExtraDataList* data){e.IsQuestItem=data->quest;}
};
struct PlayerCharacter:TESObjectREFR{static PlayerCharacter* Get(){static PlayerCharacter p;return &p;}};
template<class T>struct BSPointerHandle{struct{uint32_t iBits{};}handle;};
struct NiPoint3{};
enum class ITEM_REMOVE_REASON{kRemove,kDropping,kTransfer,kStoreInContainer};
struct ScopedInventoryOverride{static bool IsOverriden(){return false;}};
struct ScopedExtraDataOverride{};struct ScopedEquipOverride{};
namespace NativeTrade{bool BlockAdd(TESObjectREFR*,TESObjectREFR*){return false;}
bool BlockRemove(TESObjectREFR*,TESObjectREFR*,TESBoundObject*,int32_t,ExtraDataList*){return false;}}
namespace HomePlacementClient{bool InterceptDrop(TESObjectREFR*,TESBoundObject*,ExtraDataList*,int32_t,const NiPoint3*,const NiPoint3*){return false;}}
namespace spdlog{template<class...T>void debug(T&&...){}}
struct ModSystem{void GetServerModId(uint32_t a,uint32_t& b){b=a;}};
struct World{ModSystem mods;static World& Get(){static World w;return w;}ModSystem& GetModSystem(){return mods;}
 struct Runner{template<class F>void Queue(F f){f();}} runner;Runner& GetRunner(){return runner;}};
struct QuestRewardAddObservation{QuestRewardAddObservation(TESObjectREFR*,TESBoundObject*,ExtraDataList*,int32_t,TESObjectREFR*){}};
void QuestRewardInventoryTouched(TESObjectREFR*,uint32_t) noexcept {}
bool NativeQuestTransfer(TESObjectREFR*,ITEM_REMOVE_REASON,const InventoryChangeEvent&){return false;}
bool IdentifyQuestRemoval(TESObjectREFR& owner,TESBoundObject*,ExtraDataList*,InventoryChangeEvent& e){
 if(!owner.exact||owner.count!=1)return false;
 e.Item.IsQuestItem=true;e.Item.Count=-1;e.QuestId=100;e.QuestRef=200;e.QuestAlias=3;return true;
}
std::vector<InventoryChangeEvent> sent;
void QueueReferenceInventoryChange(InventoryChangeEvent e,TESObjectREFR*){sent.push_back(e);}
void RealAddInventoryItem(TESObjectREFR* o,TESBoundObject*,ExtraDataList*,int32_t,TESObjectREFR*){o->count+=o->add;++o->calls;}
BSPointerHandle<TESObjectREFR>* RealRemoveInventoryItem(TESObjectREFR* o,BSPointerHandle<TESObjectREFR>* out,TESBoundObject*,int32_t,ITEM_REMOVE_REASON reason,ExtraDataList*,TESObjectREFR*,const NiPoint3*,const NiPoint3*){o->count-=std::min<int64_t>(o->count,o->remove);++o->calls;if(out)out->handle.iBits=reason==ITEM_REMOVE_REASON::kDropping?42:0;return out;}
namespace TiltedPhoques{template<class F,class...A>auto ThisCall(F f,A... a){return f(a...);}}
'''+adds+removes+'''
int main(){
 auto* player=PlayerCharacter::Get();TESBoundObject item;BSPointerHandle<TESObjectREFR> out;
 auto add=[&]{HookAddInventoryItem(player,&item,nullptr,1,nullptr);};
 auto remove=[&](int count){return HookRemoveInventoryItem(player,&out,&item,count,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr,nullptr,nullptr);};
 player->add=0;add();assert(sent.empty());
 player->add=1;player->exact=true;add();assert(sent.size()==1&&sent.back().Item.Count==1&&sent.back().QuestRef==200);
 player->remove=1;assert(remove(1)==&out);assert(sent.size()==2&&sent.back().Item.Count==-1&&sent.back().QuestRef==200);
 player->exact=false;add();assert(sent.size()==3&&!sent.back().QuestRef);
 player->remove=1;remove(3);assert(sent.size()==4&&sent.back().Item.Count==-1);
 remove(3);assert(sent.size()==4);
 {QuestPickupInventory::Scope scope(player->formID,item.formID);add();assert(sent.size()==4);
   {QuestPickupInventory::Scope inner(17,99);assert(!QuestPickupInventory::IsNestedAdd(player->formID,item.formID));}
   assert(QuestPickupInventory::IsNestedAdd(player->formID,item.formID));}
 assert(!QuestPickupInventory::IsNestedAdd(player->formID,item.formID));
 player->remove=0;remove(2);assert(sent.size()==4&&player->count==1);
 // The actual removal hook must waive only the replay's scoped gold debit.
 item.formID=HomeCityPurchase::Gold;player->count=100;player->remove=20;
 CityHomeClient::context=HomeCityPurchase::Houses[0].Cell;CityHomeClient::waive=CityHomeClient::context;
 const int calls=player->calls;assert(remove(20)==&out);assert(player->count==100&&player->calls==calls&&CityHomeClient::paid==0&&sent.size()==4);
 CityHomeClient::waive=0;remove(20);assert(player->count==80&&CityHomeClient::paid==20&&sent.size()==5);
 CityHomeClient::context=0;remove(20);assert(player->count==60&&CityHomeClient::paid==20&&sent.size()==6);
 player->remove=2;HookRemoveInventoryItem(player,&out,&item,3,ITEM_REMOVE_REASON::kDropping,nullptr,nullptr,nullptr,nullptr);
 assert(player->count==58&&sent.size()==7&&sent.back().Item.Count==-2&&sent.back().Drop&&sent.back().DropToken==1002);
}
''',['-I'+str(code/'common')])
server_inventory=(code/'server/Services/InventoryService.cpp').read_text()
assert 'sharedOriginal=CampaignAccess::RecordQuestItemChange' in server_inventory
assert 'if (sharedOriginal&&message.Item.Count>0)' in server_inventory
assert 'snapshot.CurrentInventory=inventoryComponent.Content;' in server_inventory
quest_recovery=(code/'client/Services/Generic/QuestJournal.cpp').read_text()
assert quest_recovery.count('PublishReconciledQuestInventory(world,*player);')==2
print('PASS confirmed originals use existing snapshot route after acquisition and reconciliation',flush=True)

# Verify the old virtual command has no live write path. The historical
# row decoder is retained so old campaign journals remain readable.
physical_server=(code/'server/Services/QuestService.cpp').read_text()
assert 'if (receipt->Shared) return;' in physical_server
assert 'HasAvailableHolder(authority.Journal.Operations(),*claim,character)' in physical_server
physical_client=(code/'client/Services/Generic/QuestJournal.cpp').read_text()
assert 'QuestPickupPermit::PhysicalHolder(character,item.Character,item.Copies.contains(character),count)' in physical_client
assert 'ObserveSharedQuestRemoval' not in physical_client
print('PASS physical-holder quest turn-in policy wiring',flush=True)

# Historical named grants may be recovered, but cannot intercept new native rewards.
legacy_reward_capture=extract('client/Services/Generic/QuestJournal.cpp','bool CaptureUniqueQuestAward(', 'bool DeferSharedQuestTurnIn(')
assert 'return false;' in legacy_reward_capture and 'return true;' not in legacy_reward_capture
assert 'GetRunner().Queue' not in legacy_reward_capture
print('PASS superseded named reward capture stays disabled',flush=True)


# Dynamic keyword selection with arbitrary plugin forms and authoritative
# stage source. Compile the actual server handler with the real journal.
reward_handler=extract('server/Services/QuestService.cpp','static void OpenLiveRewardStage(', 'void CampaignAccess::ReplayQuestReceipt(')
run('Q-13 keyword policy and authenticated native-copy choice',headers+'''
#include <KeywordQuestReward.h>
#include <filesystem>
struct RequestQuestUpdate{
 enum {StageUpdate,Started,Stopped};uint32_t Id{},Stage{},Status{},ExpectedRun{};
 bool PhysicalStage{},UnconfirmedStage{},BindInstance{};
 std::string Targets,RewardCommand;uint64_t RewardToken{};
};
struct NotifyQuestUpdate{
 enum {StageUpdate,Started,Stopped};enum class DeliveryKind{History,Live,LiveWithoutHistory,LocalOnly};
 uint32_t Id{},Stage{},Status{},SharedRun{},Speaker{};DeliveryKind Delivery=DeliveryKind::History;
 uint64_t RewardToken{};std::string RewardState;
};
struct Player{uint32_t Id;uint64_t Character;std::vector<NotifyQuestUpdate> sent;uint32_t GetId()const{return Id;}
 void Send(const NotifyQuestUpdate& n){sent.push_back(n);}
};
struct PartyService{struct Party{std::vector<Player*> Members;std::map<std::string,KeywordQuestReward::LiveStage> LiveRewardStages;};};
using Party=PartyService::Party;
struct World{Party party;World& GetPartyService(){return *this;}
 Party* GetPlayerParty(Player* p){return std::find(party.Members.begin(),party.Members.end(),p)!=party.Members.end()?&party:nullptr;}
};
std::string QuestKey(World&,uint32_t id){return id==0x999?TradeProperties::FormKey{"testquest.esm",id}.Encode():std::string{};}
namespace CampaignIdentity{uint64_t RandomId(){static uint64_t n=900;return ++n;}}
namespace CampaignReplication{struct Link{enum class Mode{Ready,Disabled,Failed};Mode mode=Mode::Ready;CampaignJournal::Journal Journal;Mode State()const{return mode;}};}
namespace CampaignAccess{
 CampaignReplication::Link link;
 auto& Authority(){return link;}uint64_t Character(Player& p){return p.Character;}
}
namespace spdlog{template<class...T>void error(T&&...){}template<class...T>void warn(T&&...){}}
'''+reward_handler+'''
int main(){
 namespace R=KeywordQuestReward;using namespace CampaignJournal;
 assert(R::Classify(true,false,true,false,false)==R::Policy::Choice);
 assert(R::Classify(true,false,false,true,false)==R::Policy::Choice);
 assert(R::Classify(true,false,false,false,true)==R::Policy::Choice);
 assert(R::Classify(true,false,false,false,false)==R::Policy::Native);
 assert(R::Classify(true,true,true,true,true)==R::Policy::Protected);
 assert(R::Classify(false,false,true,true,true)==R::Policy::Native);
 R::Key k{TradeProperties::FormKey{"testquest.esm",0x999}.Encode(),TradeProperties::FormKey{"reward.esl",0xabc}.Encode(),55};
 auto root=std::filesystem::temp_directory_path()/("stm-keyword-reward-"+std::to_string(
   std::chrono::steady_clock::now().time_since_epoch().count()));
 assert(!std::filesystem::exists(root));
 auto& j=CampaignAccess::link.Journal;
 assert(j.Open(root,42,"test",true));
 Player a{1,101,{}},b{2,202,{}},outside{3,303,{}};World w{{{&a,&b},{}}};
 auto key=k.Encode();
 auto ready="reward-keyword-ready "+key,choice="reward-keyword-choice "+key+" 2",
      keep="reward-keyword-keep "+key,removed="reward-keyword-removed "+key;
 ApplyKeywordRewardCommand(w,a,ready);assert(j.Current().Revision==0);
 assert(j.Append(j.Current(),{"stage","quest-progress-v1",k.Quest+" 1 0 55 8 101"})==Result::Committed);
 auto before=j.Current();ApplyKeywordRewardCommand(w,outside,ready);assert(j.Current()==before);
 ApplyKeywordRewardCommand(w,b,ready);
 assert(!R::Read(j.Operations(),k)->BothReady());
 before=j.Current();ApplyKeywordRewardCommand(w,a,choice);assert(j.Current()==before);
 ApplyKeywordRewardCommand(w,a,ready);
 auto s=R::Read(j.Operations(),k);assert(s&&s->BothReady());
 before=j.Current();ApplyKeywordRewardCommand(w,a,ready);ApplyKeywordRewardCommand(w,b,choice);assert(j.Current()==before);
 ApplyKeywordRewardCommand(w,a,choice);
 s=R::Read(j.Operations(),k);assert(s&&s->Recipient==202&&!s->Kept);
 assert(!R::CanRemove(*s,101,0,true));
 before=j.Current();ApplyKeywordRewardCommand(w,a,keep);ApplyKeywordRewardCommand(w,a,removed);assert(j.Current()==before);
 ApplyKeywordRewardCommand(w,b,keep);
 s=R::Read(j.Operations(),k);assert(s&&s->Kept&&R::CanRemove(*s,101,0,true));
 assert(!R::CanRemove(*s,202,0,true)&&!R::CanRemove(*s,101,0,false));
 assert(!R::CanRemove(*s,101,s->ChoiceRevision,true));
 ApplyKeywordRewardCommand(w,a,removed);
 s=R::Read(j.Operations(),k);assert(s&&s->Removed&&!R::CanRemove(*s,101,0,true));
 before=j.Current();ApplyKeywordRewardCommand(w,a,removed);assert(j.Current()==before);
 CampaignJournal::Journal reopened;assert(reopened.Open(root,42,"test",false)&&reopened.Current()==before);
 assert(R::Read(reopened.Operations(),k)->Recipient==202);
 assert(R::Read(reopened.Operations(),k)->Removed);
 auto ops=j.Operations();ops.push_back({"restart","quest-progress-v1",k.Quest+" 2 0 55 8 202"});
 assert(!R::Read(ops,k));
 assert(!R::Decode("reward-keyword-choice "+key+" 0"));
 assert(!R::Decode("reward-keyword-ready "+key+" extra"));
 // Exercise the real direct server route independently of storage mode.
 RequestQuestUpdate msg{};msg.Id=0x999;msg.Stage=55;
 NotifyQuestUpdate accepted{};accepted.SharedRun=1;
 OpenLiveRewardStage(w,w.party,a,msg,accepted);assert(accepted.RewardToken);
 const auto token=accepted.RewardToken;
 NotifyQuestUpdate duplicate{};duplicate.SharedRun=1;
 OpenLiveRewardStage(w,w.party,a,msg,duplicate);assert(!duplicate.RewardToken);
 before=j.Current();ApplyKeywordRewardCommand(w,a,ready);assert(j.Current()==before);
 CampaignAccess::link.mode=CampaignReplication::Link::Mode::Failed;
 msg.RewardToken=token;
 auto send=[&](Player& who,const std::string& command){msg.RewardCommand=command;ApplyLiveKeywordCommand(w,who,msg);};
 auto current=[&](){assert(!a.sent.empty()&&!b.sent.empty());
   auto snapshot=R::DecodeLiveState(a.sent.back().RewardState);
   assert(snapshot&&a.sent.back().RewardToken==token&&b.sent.back().RewardState==a.sent.back().RewardState);
   return snapshot->Value;
 };
 send(outside,ready);assert(a.sent.empty());
 msg.RewardToken=token+1;send(a,ready);assert(a.sent.empty());msg.RewardToken=token;
 send(a,choice);assert(a.sent.empty());
 send(a,ready);assert(current().Ready.contains(1)&&!current().BothReady());
 send(a,choice);assert(!current().Recipient);
 send(b,ready);assert(current().BothReady());
 send(b,choice);assert(!current().Recipient);
 send(a,choice);assert(current().Recipient==2&&!current().Kept);
 send(a,removed);assert(!current().Removed);
 send(a,keep);assert(!current().Kept);
 send(b,keep);assert(current().Kept&&R::CanRemove(current(),1,0,true));
 send(a,removed);assert(current().Removed&&!R::CanRemove(current(),1,0,true));
 send(a,removed);assert(current().Removed&&j.Current()==before);
 // The old ticket cannot be exercised by a replacement connection.
 const auto count=a.sent.size();w.party.Members={&a,&outside};
 send(a,ready);assert(a.sent.size()==count);
 w.party.Members={&a,&b};w.party.LiveRewardStages.clear();
 send(a,ready);assert(a.sent.size()==count);
 msg.Stage=56;msg.RewardToken=0;msg.PhysicalStage=true;accepted.RewardToken=0;
 OpenLiveRewardStage(w,w.party,a,msg,accepted);assert(!accepted.RewardToken);
 assert(!R::DecodeLiveState(key+" 1 2 1 2 1 0"));
 assert(!R::DecodeLiveState(key+" 1 2 3 3 1 0"));
 assert(!R::DecodeLiveState(key+" 1 2 3 2 0 1"));
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
native=(code/'client/Games/Misc/BSScript.cpp').read_text()
assert 'UniqueQuestReward::FindSource' not in native
assert 'nativeUniqueRewardQuest=quest->formID;' in native
client=(code/'client/Services/Generic/QuestJournal.cpp').read_text()
assert 'QuestRewardAddObservation reward' in (code/'client/Games/Skyrim/Actor.cpp').read_text()
assert 'QuestRewardAddObservation reward' in (code/'client/Games/Skyrim/TESObjectREFR.cpp').read_text()
assert 'QuestRewardStageDone(questFormId,stage);' in (code/'client/Services/Generic/QuestService.cpp').read_text()
assert 'e->IsQuestObject()' in extract('client/Services/Generic/QuestJournal.cpp','bool CleanReward(', 'bool LiveReward(')
assert 'p->RemoveItem(item,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);' in extract('client/Services/Generic/QuestJournal.cpp','void UpdateKeywordRewards(', 'struct PendingQuestReceipt')
assert 'AddObjectToContainer' not in extract('client/Services/Generic/QuestJournal.cpp','void UpdateKeywordRewards(', 'struct PendingQuestReceipt')
assert 'if (!r.LegacyEligible||LiveRewardTicket(r.Key)) continue;' in client
assert 'try {PumpLiveKeywordRewards(m_world);}' in client
assert 'r.ReadyToken!=ticket->Token' in client
assert 'party.LiveRewardStages.clear();' in (code/'server/Services/PartyService.cpp').read_text()
print('PASS keyword reward native observation, direct live state without journal, stage barrier, protected/modified exclusion and no artificial grant',flush=True)

# Compile the shipping client session, direct sender and receiver.
# Only the game, UI and transport are substituted.
qr='client/Services/Generic/QuestJournal.cpp'
live_client=(extract(qr,'namespace KR=KeywordQuestReward;','bool HasRewardKeyword(')
    +extract(qr,'bool LiveReward(', 'void RememberKeywordReward(')
    +extract(qr,'void ResetKeywordRewards()\n{','void SendKeywordRewards(')
    +extract(qr,'void PumpLiveKeywordRewards(', 'struct PendingQuestReceipt')
    +extract(qr,'bool ReceiveLiveRewardNotice(', 'void QuestRewardInventoryTouched('))
run('live native reward client removes only the exact confirmed losing copy',headers+'''
#include <KeywordQuestReward.h>
#include <CampaignIdentity.h>
#include <mutex>
#include <atomic>
#include <tuple>
struct RequestQuestUpdate{uint32_t Id{};uint16_t Stage{};uint64_t RewardToken{};std::string RewardCommand;};
struct NotifyQuestUpdate{
 enum {StageUpdate,Started,Stopped};enum class DeliveryKind{History,Live,LiveWithoutHistory,LocalOnly};
 uint32_t Id{},SharedRun{},Speaker{};uint16_t Stage{};uint8_t Status=StageUpdate;
 DeliveryKind Delivery=DeliveryKind::Live;uint64_t RewardToken{};std::string RewardState;
};
struct TESForm{static TESForm* GetById(uint32_t);const char* GetName(){return "native";}};
struct TESQuest:TESForm{enum Flags{Completed=1,Failed=2};unsigned flags=Completed,currentInstanceID=17;
 bool IsStageReached(uint16_t s){return s==55;}} quest;
struct TESBoundObject:TESForm{} item;
TESForm* TESForm::GetById(uint32_t id){return id==10?static_cast<TESForm*>(&quest):id==20?static_cast<TESForm*>(&item):nullptr;}
template<class T>T* Cast(TESForm* f){return static_cast<T*>(f);}
enum class ITEM_REMOVE_REASON{kRemove};
struct PlayerCharacter{
 TESForm name;TESForm* baseForm=&name;int count=1,removed=0;
 static PlayerCharacter* Get(){static PlayerCharacter p;return &p;}
 int GetItemCountInInventory(TESBoundObject*){return count;}
 void RemoveItem(TESBoundObject*,int n,ITEM_REMOVE_REASON,void*,void*){assert(n==1&&count==1);--count;++removed;}
};
bool HasRewardKeyword(TESForm* f){return f==&item;}
bool CleanReward(PlayerCharacter& p,TESBoundObject* f){return f==&item&&p.count==1;}
struct World{
 struct Transport{bool online=true;uint32_t own=7;std::vector<RequestQuestUpdate> sent;
 bool IsOnline(){return online;}uint32_t GetLocalPlayerId(){return own;}
 bool Send(const RequestQuestUpdate& r){sent.push_back(r);return true;}} transport;
 struct Party{bool joined=true;std::vector<uint32_t> members{7,8};
 bool IsInParty(){return joined;}const auto& GetPartyMembers(){return members;}} party;
 struct Mods{uint32_t GetGameId(uint32_t id){return id;}
 bool GetServerModId(uint32_t id,uint32_t& out){out=id;return id!=0;}} mods;
 struct Overlay{
 std::function<void(bool)> answer;std::function<bool()> needed;
 void QueueRewardChoice(uint32_t,const char*,std::string,std::string,std::function<void(bool)> a,std::function<bool()> n)
 {answer=std::move(a);needed=std::move(n);}
 } overlay;
 static World& Get(){static World w;return w;}static bool Exists(){return true;}
 Transport& GetTransport(){return transport;}Party& GetPartyService(){return party;}
 Mods& GetModSystem(){return mods;}Overlay& GetOverlayService(){return overlay;}
 bool IsLoadingSave(){return false;}
};
std::atomic<uint64_t> dragonLoadEpoch{1},uniqueRewardEpoch{};
CampaignIdentity::Stamp authRequested{42,101,{}};
namespace CampaignAccess{bool Automatic(){return true;}}
namespace spdlog{template<class...T>void warn(T&&...){}}
bool SaveWorldReady(){return true;}
std::string RewardPeerName(World&,uint32_t){return "peer";}
const auto questKey=TradeProperties::FormKey{"testquest.esm",10}.Encode();
const auto itemKey=TradeProperties::FormKey{"reward.esl",20}.Encode();
std::string StablePickupKey(uint32_t id){return id==10?questKey:id==20?itemKey:"";}
'''+live_client+'''
int main(){
 auto& w=World::Get();auto* p=PlayerCharacter::Get();
 KR::Key reward{questKey,itemKey,55};const auto key=reward.Encode();
 auto setup=[&](uint64_t token){
    ResetLiveRewardClient();p->count=1;w.transport.sent.clear();
    NotifyQuestUpdate notice;notice.Id=10;notice.Stage=55;notice.SharedRun=1;notice.Speaker=7;notice.RewardToken=token;
    assert(ReceiveLiveRewardNotice(w,notice));
    assert(!HasLiveRewardStage(w,notice)); // source echo is never a replay
    w.transport.own=8;
    assert(RefreshLiveRewardSession(w)); // pair changed: old ticket no longer valid
    assert(!HasLiveRewardStage(w,notice));
    assert(!ReceiveLiveRewardNotice(w,notice)); // recipient registers new stage
    assert(HasLiveRewardStage(w,notice));
    auto wrong=notice;++wrong.RewardToken;assert(!HasLiveRewardStage(w,wrong));
    wrong=notice;wrong.Stage++;assert(!HasLiveRewardStage(w,wrong));
    wrong=notice;wrong.Speaker=8;assert(!HasLiveRewardStage(w,wrong));
    wrong=notice;wrong.RewardState="not a stage";assert(!HasLiveRewardStage(w,wrong));
    ResetLiveRewardClient();assert(!HasLiveRewardStage(w,notice));
    w.transport.own=7;assert(ReceiveLiveRewardNotice(w,notice));
    KeywordObservation observation{};observation.Key=reward;observation.Quest=10;observation.Item=20;
    observation.Instance=17;observation.Epoch=dragonLoadEpoch;observation.Version=TrackRewardVersion(20);
    observation.Character=101;observation.Campaign=42;observation.FragmentDone=true;
    keywordObservations.emplace(key,observation);return notice;
 };
 for(bool exact:{true,false}){
    auto notice=setup(exact?901:902);KR::LiveStage server{notice.RewardToken,7,8,{}};
    auto publish=[&](uint32_t who,const std::string& command){
        auto cmd=KR::Decode(command);assert(cmd);const auto* state=server.Apply(*cmd,who);assert(state);
        auto reply=notice;reply.RewardState=KR::EncodeLiveState(reward,server,*state);
        assert(ReceiveLiveRewardNotice(w,reply));return reply;
    };
    auto pump=[&]{keywordObservations.at(key).NextLiveSend={};PumpLiveKeywordRewards(w);};
    pump();assert(w.transport.sent.size()==1&&w.transport.sent.back().RewardToken==notice.RewardToken);
    assert(keywordObservations.at(key).ReadyToken==notice.RewardToken);
    auto stale=publish(7,w.transport.sent.back().RewardCommand);
    publish(8,"reward-keyword-ready "+key);
    pump();assert(w.overlay.needed&&w.overlay.needed());
    w.overlay.answer(false);pump();
    assert(w.transport.sent.back().RewardCommand=="reward-keyword-choice "+key+" 8");
    publish(7,w.transport.sent.back().RewardCommand);
    assert(ReceiveLiveRewardNotice(w,stale));
    assert(LiveRewardTicket(reward)->Items.at(key).Recipient==8);
    pump();assert(p->count==1);
    auto kept=publish(8,"reward-keyword-keep "+key);
    if (!exact) TrackRewardVersion(20);
    pump();
    if (exact){
        assert(p->count==0&&p->removed==1);
        assert(w.transport.sent.back().RewardCommand=="reward-keyword-removed "+key);
        publish(7,w.transport.sent.back().RewardCommand);pump();assert(p->removed==1);
    }else assert(p->count==1&&p->removed==1);
    ResetLiveRewardClient();assert(ReceiveLiveRewardNotice(w,kept));
    assert(!LiveRewardTicket(reward)&&p->removed==1);
 }
}
''',['-I'+str(code/'common')])



# Actor insertion owns a nested REFR insertion and publishes the actual
# alias-bearing unit only after Skyrim returns. Compile the production body.
actor_add=extract('client/Games/Skyrim/Actor.cpp','void TP_MAKE_THISCALL(HookAddInventoryItem, Actor','namespace\n{\n// Native SE layouts')
run('Q-04 actor direct insertion, nested pickup and exact inventory observation',headers+'''
#include <QuestPickupInventoryScope.h>
#define TP_MAKE_THISCALL(name,cls,...) name(cls* apThis,__VA_ARGS__)
struct TESForm{uint32_t formID=40;};struct TESBoundObject:TESForm{};
struct ExtraDataList{};
struct Inventory{struct Entry{uint32_t BaseId{};int32_t Count{};bool IsQuestItem{};};};
struct InventoryChangeEvent{uint32_t FormId;Inventory::Entry Item;uint32_t QuestId{},QuestRef{},QuestAlias{};};
struct TESObjectREFR{
 uint32_t formID=14;int64_t count{};int add{},calls{};bool exact{};
 int64_t GetItemCountInInventory(TESForm*){return count;}
 void GetItemFromExtraData(Inventory::Entry&,ExtraDataList*){}
};
struct Actor:TESObjectREFR{};struct PlayerCharacter:Actor{static PlayerCharacter* Get(){static PlayerCharacter p;return &p;}};
struct QuestRewardAddObservation{QuestRewardAddObservation(TESObjectREFR*,TESBoundObject*,ExtraDataList*,int32_t,TESObjectREFR*){}};
struct ScopedInventoryOverride{static bool IsOverriden(){return false;}};
namespace NativeTrade{bool BlockAdd(TESObjectREFR*,TESObjectREFR*){return false;}}
struct ModSystem{void GetServerModId(uint32_t a,uint32_t& b){b=a;}};
struct World{ModSystem mods;static World& Get(){static World w;return w;}ModSystem& GetModSystem(){return mods;}};
bool IdentifyQuestRemoval(TESObjectREFR& owner,TESForm*,ExtraDataList*,InventoryChangeEvent& e){
 if(!owner.exact||owner.count!=1)return false;
 e.Item.IsQuestItem=true;e.Item.Count=-1;e.QuestId=100;e.QuestRef=200;e.QuestAlias=3;return true;
}
std::vector<InventoryChangeEvent> sent;
void QueueActorInventoryChange(InventoryChangeEvent e,TESObjectREFR*){sent.push_back(e);}
void RealAddInventoryItem(Actor* o,TESBoundObject* item,ExtraDataList*,int32_t count,TESObjectREFR*){
 if(o==PlayerCharacter::Get()&&o->count==0&&count==1) assert(QuestPickupInventory::IsNestedAdd(o->formID,item->formID));
 o->count+=o->add;++o->calls;
}
namespace TiltedPhoques{template<class F,class...A>auto ThisCall(F f,A... a){return f(a...);}}
'''+actor_add+'''
int main(){
 auto* p=PlayerCharacter::Get();TESBoundObject item;
 auto add=[&]{HookAddInventoryItem(p,&item,nullptr,1,nullptr);};
 p->add=0;add();assert(sent.empty()&&p->calls==1);
 p->add=1;p->exact=true;add();assert(sent.size()==1&&sent.back().Item.Count==1&&sent.back().QuestRef==200);
 p->count=0;p->exact=false;add();assert(sent.size()==2&&!sent.back().QuestRef);
 p->count=0;
 {QuestPickupInventory::Scope scope(p->formID,item.formID);add();assert(sent.size()==2);}
 assert(!QuestPickupInventory::IsNestedAdd(p->formID,item.formID));
 Actor npc;npc.add=1;HookAddInventoryItem(&npc,&item,nullptr,1,nullptr);
 assert(sent.size()==3&&!sent.back().QuestRef);
}
''',['-I'+str(code/'common')])
reference=(code/'client/Games/Skyrim/TESObjectREFR.cpp').read_text()
assert 'CampaignAccess::Mode()==CampaignReplication::Link::Mode::Disabled' in reference
assert 'nativeQuestRemovalQuest=quest->formID' in (code/'client/Games/Misc/BSScript.cpp').read_text()
assert 'NativeQuestTransfer(apMoveToRef,aReason,change)' in reference
assert 'destinationBefore+1' in reference
assert 'QuestPickupPermit::AlreadyTaken(authority.Journal.Operations(),' in physical_server
receipt=extract('client/Services/Generic/QuestJournal.cpp','void QueueQuestItemReceipt(', 'void QuestRewardInventoryTouched(')
assert 'CampaignAccess::LocalIdentity(world)' in receipt
assert 'GetTransport().IsOnline()' not in receipt
send_receipt=extract('client/Services/Generic/QuestJournal.cpp','void SendQuestReceipt(', 'std::optional<DeferredQuestPickup> DescribeQuestPickup')
assert 'Acknowledged(' in send_receipt and 'Deadline' not in send_receipt
event=extract('client/Services/Generic/InventoryService.cpp','void InventoryService::OnInventoryChangeEvent(', 'void InventoryService::OnEquipmentChangeEvent(')
assert event.index('QueueQuestItemReceipt(m_world,request);')<event.index('if (!m_transport.IsConnected())')
print('PASS Q-04/09/10 receipt before transport lookup, native transfer evidence, no remote base-only quest copy',flush=True)


travel_native=(code/'client/Games/Misc/BSScript.cpp').read_text()
travel_client=(code/'client/Services/Generic/QuestJournal.cpp').read_text()
assert 'method("OnSleepStart")' not in travel_native
assert 'DispatchScriptedSleep' not in travel_client
assert 'script-sleep-move' not in travel_client
assert 'ApplyScriptedTravelCommand' not in (code/'server/Services/QuestService.cpp').read_text()
assert 'ReceiveQuestProgress(update)' in travel_client
print('PASS TRAVEL-01 personal sleep stays local and shared quest stages still replay',flush=True)


run('Q-14 physical fragment policy and journal barriers',headers+'''
#include <QuestPhysicalStage.h>
struct Row{std::string Kind,Payload;};
int main(){
 using namespace QuestPhysicalStage;
 Observation o{2};o.Seen(Effect::Geometry);o.Done();
 assert(o.Remaining==1&&o.Classify()==Disposition::Unconfirmed);
 o.Seen(Effect::PlayerTravel);o.Done();assert(o.Classify()==Disposition::Shared);
 Observation n{1};n.Seen(Effect::Geometry);n.Done();assert(n.Classify()==Disposition::Physical);
 std::vector<Row> rows{{"quest-progress-v1","irrelevant"},{"quest-physical-stage-v1","quest 1 40 101"}};
 auto r=Read(rows);assert(r&&Any(*r,"quest",1)&&!Any(*r,"quest",2));
 auto* physical=Find(*r,"quest",1,40);
 assert(physical&&physical->Participants.contains(101)&&!physical->RequiresBoth&&!Find(*r,"quest",1,20));
 assert(Blocks(physical,202,false,false)&&Blocks(physical,202,true,true));
 assert(!Blocks(physical,202,true,false)&&!Blocks(nullptr,202,false,false));
 const std::string scope=QuestRunMember::ScopeKey("quest","2:r:616263.1;");
 rows.push_back({std::string(LocalProgressKind),"quest~ 1 0 42 6 101 2:r:616263.1; @1"});
 rows.push_back({std::string(LocalAttainmentKind),Payload(scope,1,42,101)});
 r=Read(rows);assert(r);
 auto* local=Find(*r,scope,1,42);
 assert(local&&local->RequiresBoth&&Blocks(local,101,true,false)); // duplicate cannot release it
 assert(!Find(*r,"quest",1,42)&&!Find(*r,scope,2,42));
 rows.push_back({std::string(LocalAttainmentKind),Payload(scope,1,42,202)});
 r=Read(rows);assert(r);local=Find(*r,scope,1,42);
 assert(local&&!Blocks(local,101,true,false)&&!Blocks(local,202,true,false));
 assert(Blocks(local,202,false,false)&&Blocks(local,303,true,false));
 rows.push_back({"quest-physical-stage-v1","quest 1 99999 101"});
 assert(!Read(rows));
}
''',['-I'+str(code/'common')])
physical_native=(code/'client/Games/Misc/BSScript.cpp').read_text()
assert 'caller=caller->Previous' in physical_native and 'ObserveQuestPhysicalEffect(physical->Form' in physical_native
physical_client=(code/'client/Services/Generic/QuestService.cpp').read_text()
assert 'FinishPhysicalQuestStage(m_world,questFormId,*instance,stage)' in physical_client
assert 'QueuePhysicalQuestProgress(m_world,formId,instance,std::move(update),itemCount)' in physical_client
assert 'if(quest->GetStageItemCount(message.Stage)&&!classifiedStages.contains(key)) return;' in physical_client
physical_server=(code/'server/Services/QuestService.cpp').read_text()
assert physical_server.index('!RecordPhysicalStage(authority.Journal,key,next.Generation,message.Stage,character)')<physical_server.index('if (durable && !StoreQuestRun(authority.Journal, key, character, next')
assert 'if(durable&&(hasBarrier||message.PhysicalStage||message.UnconfirmedStage)&&!directTail) return;' in physical_server
assert 'QuestPhysicalStage::DirectTail(*physical,scopedKey,next.Generation,' in physical_server
assert 'pQuest->IsStageReached(stage)&&' in physical_client
assert 'SubmitObservedQuestStage(m_world,' in (code/'client/Services/Generic/InventoryService.cpp').read_text()
print('PASS Q-14 marker before stage, journal planner barrier, native source and alternate report wiring',flush=True)

early_start = extract(qs, 'using StageKey=', '}\nbool QuestPhysicalStagePending(')
run('native start is reannounced only for its observed miscellaneous quest instance',headers+'''
#include <deque>
#include <tuple>
#include <QuestPhysicalStage.h>
struct RequestQuestUpdate {
 enum {StageUpdate,Started,Stopped};
 uint8_t Status=Started,ClientQuestType=6;
 uint16_t Stage{};
 bool PhysicalStage{},UnconfirmedStage{},JournalObjective{},BindInstance{};
 std::string Targets;
};
struct TESForm{static TESForm* GetById(uint32_t);};
struct TESQuest:TESForm{enum class Type:uint8_t{Miscellaneous=6};uint32_t currentInstanceID{17};} quest;
TESForm* TESForm::GetById(uint32_t id){return id==2?&quest:nullptr;}
template<class T>T* Cast(TESForm* p){return static_cast<T*>(p);}
struct World{
 struct Party{bool IsInParty(){return true;}} party;
 struct Transport{
  std::vector<RequestQuestUpdate> messages;
  bool block{};bool IsConnected(){return true;}
  bool Send(const RequestQuestUpdate& m){if(block)return false;messages.push_back(m);return true;}
 } transport;
 bool IsLoadingSave(){return false;}
 Party& GetPartyService(){return party;}
 Transport& GetTransport(){return transport;}
};
namespace spdlog{template<class...T>void info(T&&...){}template<class...T>void warn(T&&...){}}
namespace CampaignReplication{struct Link{enum class Mode{Ready,Disabled,Failed};};}
namespace CampaignAccess{auto mode=CampaignReplication::Link::Mode::Ready;auto Mode(){return mode;}}
bool objective{};
bool InPlayerJournal(uint32_t){return objective;}
uint64_t epoch{1};
uint64_t ScriptedTravelEpoch(){return epoch;}
'''+early_start+'''
int main(){
 World world;
 auto& sent=world.transport.messages;
 RequestQuestUpdate start,stage;
 stage.Status=RequestQuestUpdate::StageUpdate;stage.Stage=10;
 QueuePhysicalQuestProgress(world,2,17,start,0);
 assert(sent.size()==1&&!sent[0].JournalObjective);
 QueuePhysicalQuestProgress(world,2,17,stage,1);
 assert(sent.size()==1);
 objective=true;world.transport.block=true;FinishPhysicalQuestStage(world,2,17,10);
 assert(sent.size()==1);
 world.transport.block=false;FlushPhysicalQuestStages(world);
 assert(sent.size()==3&&sent[1].Status==RequestQuestUpdate::Started&&sent[1].JournalObjective&&sent[1].Stage==0);
 assert(sent[2].Status==RequestQuestUpdate::StageUpdate&&sent[2].Stage==10&&sent[2].JournalObjective);
 sent.clear();objective=false;
 QueuePhysicalQuestProgress(world,2,17,start,0);
 ++quest.currentInstanceID;objective=true;
 QueuePhysicalQuestProgress(world,2,18,stage,0);
 assert(sent.size()==2&&sent.back().Status==RequestQuestUpdate::StageUpdate);
 sent.clear();objective=false;
 QueuePhysicalQuestProgress(world,2,18,start,0);
 ++epoch;objective=true;
 QueuePhysicalQuestProgress(world,2,18,stage,0);
 assert(sent.size()==2&&sent.back().Status==RequestQuestUpdate::StageUpdate);
 sent.clear();stage.Stage=11;
 QueuePhysicalQuestProgress(world,2,18,stage,2);
 FinishPhysicalQuestStage(world,2,17,11);
 assert(outgoingStages.at(2).front().Evidence.Remaining==2);
 assert(sent.empty());
 outgoingStages.at(2).front().Deadline={};
 FlushPhysicalQuestStages(world);
 assert(sent.size()==1&&sent[0].UnconfirmedStage&&!sent[0].PhysicalStage);
 QueuePhysicalQuestProgress(world,2,18,stage,2);
 assert(sent.size()==2&&sent[1].UnconfirmedStage); // a report can be retried without losing its disposition
 sent.clear();stage.Stage=12;
 CampaignAccess::mode=CampaignReplication::Link::Mode::Failed;
 QueuePhysicalQuestProgress(world,2,18,stage,1);
 assert(sent.empty());
 outgoingStages.at(2).front().Evidence.Geometry=true;
 FinishPhysicalQuestStage(world,2,18,12);
 assert(sent.size()==1&&sent[0].PhysicalStage&&!sent[0].UnconfirmedStage);
}
''',['-I'+str(code/'common')])



# HOME-01: do not replay HousePurchase's shared, repeatable location-
# conditional stage as an ordinary quest. The native local purchase remains
# unmodified. This does not implement ownership or charge reconciliation.
house_filter=extract('client/Services/Generic/QuestService.cpp',
    'static constexpr std::array kNonSyncableQuestIds', 'void QuestService::DebugDumpQuests(')
run('city house purchases excluded from generic campaign stage replay',headers+'''
namespace CampaignReplication{struct Link{enum class Mode{Disabled,Ready};};}
namespace CampaignAccess{
 CampaignReplication::Link::Mode current=CampaignReplication::Link::Mode::Disabled;
 auto Mode(){return current;}
}
namespace CityHomeClient{bool ManagedPlotQuest(uint32_t){return false;}}
struct TESQuest{uint32_t formID;struct Stages{bool empty=false;bool Empty()const{return empty;}} stages;};
struct QuestService{static bool IsNonSyncableQuest(TESQuest*);};
'''+house_filter+'''
int main(){
 TESQuest house{0xA7B33},other{0x010A7B33},ordinary{0x1234},follower{0x750BA},empty{0x5678,{true}};
 assert(!QuestService::IsNonSyncableQuest(&house));
 CampaignAccess::current=CampaignReplication::Link::Mode::Ready;
 assert(QuestService::IsNonSyncableQuest(&house));
 assert(!QuestService::IsNonSyncableQuest(&other)&&!QuestService::IsNonSyncableQuest(&ordinary));
 assert(QuestService::IsNonSyncableQuest(&follower)&&QuestService::IsNonSyncableQuest(&empty));
 CampaignAccess::current=CampaignReplication::Link::Mode::Disabled;
 assert(!QuestService::IsNonSyncableQuest(&house));
}
''')
home_server=extract('server/Services/QuestService.cpp',
    'void QuestService::OnQuestChanges(', 'auto* pPlayer = acMessage.pPlayer;')
assert 'message.Id.BaseId==0xA7B33' in home_server
assert 'TradeProperties::FormKey{"skyrim.esm",0xA7B33}.Encode()' in home_server
assert 'CampaignAccess::Authority().State()!=CampaignReplication::Link::Mode::Disabled' in home_server


# HOME-01: actual durable per-house authorization and confirmation.
# Real journal append/read/reopen; not a model of Papyrus execution.
run('city house purchase journal serializes one buyer per original house',headers+'''
#include <HomeRoomChoice.h>
#include <filesystem>
namespace City=HomeCityPurchase;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-city-house-check";
 std::filesystem::remove_all(root);
 CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& a=City::Houses[0];const auto& b=City::Houses[1];
 assert(City::FromInfo(a.Info)==&a&&City::FromInfo(0xC6E28)==&b);
 for(const auto& h:City::Houses)assert(City::FromKey(City::Key(h.Cell))==&h);
 assert(!City::FromInfo(0x1234)&&!City::FromKey("bad"));
 assert(City::Furniture.size()==26);
 std::set<std::string> keys;std::set<uint32_t> ids;
 for(const auto* op:City::All){assert(keys.insert(City::Key(op->Cell)).second);assert(ids.insert(op->Cell).second);assert(City::FromKey(City::Key(op->Cell))==op);}
 const auto& decor=City::Furniture[0];const auto& next=City::Furniture[1];
 assert(decor.Parent==a.Cell&&City::FromInfo(decor.Info)==&decor);
 const auto& dlc=City::Furniture[4];assert(!City::FromInfo(dlc.Info)&&City::FromInfo(dlc.Info,true)==&dlc);
 assert(!City::Publish(j,{decor.Cell,0,300,11,City::Action::Reserve}));
 assert(!City::NativeContainerRoute(j,a.Cell)&&!City::NativeContainerRoute(j,decor.Cell));
 assert(City::Publish(j,{a.Cell,0,5000,11,City::Action::Reserve}));
 assert(!City::NativeContainerRoute(j,a.Cell));
 auto s=City::Read(j,a.Cell);assert(s&&s->Status==City::Phase::Reserved&&s->Buyer==11);
 assert(!City::Publish(j,{a.Cell,s->Revision,5000,22,City::Action::Reserve}));
 assert(!City::Publish(j,{a.Cell,s->Revision,5000,22,City::Action::Confirm}));
 assert(!City::Publish(j,{a.Cell,s->Revision,1,11,City::Action::Confirm}));
 assert(City::Publish(j,{b.Cell,0,25000,22,City::Action::Reserve}));
 auto other=City::Read(j,b.Cell);assert(other&&other->Buyer==22);
 assert(City::Publish(j,{b.Cell,other->Revision,25000,22,City::Action::Cancel}));
 auto free=City::Read(j,b.Cell);assert(free&&free->Status==City::Phase::Free);
 assert(!City::Publish(j,{b.Cell,other->Revision,25000,22,City::Action::Reserve}));
 assert(City::Publish(j,{a.Cell,s->Revision,5000,11,City::Action::Confirm}));
 auto owned=City::Read(j,a.Cell);assert(owned&&owned->Status==City::Phase::Purchased&&owned->Buyer==11);
 assert(City::Publish(j,{decor.Cell,0,300,22,City::Action::Reserve}));
 assert(!City::Publish(j,{next.Cell,0,250,11,City::Action::Reserve}));
 auto d=City::Read(j,decor.Cell);assert(d&&d->Buyer==22&&d->Status==City::Phase::Reserved);
 assert(City::Publish(j,{decor.Cell,d->Revision,300,22,City::Action::Confirm}));
 assert(City::Publish(j,{next.Cell,0,250,11,City::Action::Reserve}));
 assert(!City::Publish(j,{decor.Cell,d->Revision,300,22,City::Action::Confirm}));
 assert(!City::Publish(j,{a.Cell,owned->Revision,5000,22,City::Action::Reserve}));
 assert(!City::Publish(j,{a.Cell,s->Revision,5000,11,City::Action::Confirm}));
 const auto& room=HomeRoomChoice::Rooms[0];
 assert(!HomeRoomChoice::Publish(j,HomeRoomChoice::Rooms[1],0,true));
 assert(HomeRoomChoice::Publish(j,room,0,true));
 const auto first=HomeRoomChoice::Read(j,room);
 assert(first.Child&&first.Revision);
 assert(HomeRoomChoice::Publish(j,room,first.Revision,false));
 const auto second=HomeRoomChoice::Read(j,room);
 assert(!second.Child&&second.Revision>first.Revision);
 assert(!HomeRoomChoice::Publish(j,room,first.Revision,true));
 assert(HomeRoomChoice::Publish(j,room,first.Revision,false));
 assert(j.Current().Revision==second.Revision);
 CampaignJournal::Journal reload;assert(reload.Open(root,17,"test",false));
 auto latest=HomeRoomChoice::Read(reload,room);
 assert(!latest.Child&&latest.Revision==second.Revision);
 auto restored=City::Read(reload,a.Cell);assert(restored&&restored->Status==City::Phase::Purchased&&restored->Buyer==11);
 assert(City::Read(reload,decor.Cell)->Status==City::Phase::Purchased&&City::Read(reload,decor.Cell)->Buyer==22);
 assert(City::Read(reload,next.Cell)->Status==City::Phase::Reserved);
 assert(City::NativeContainerRoute(reload,a.Cell));
 assert(!City::NativeContainerRoute(reload,b.Cell)&&!City::NativeContainerRoute(reload,decor.Cell));
 // A historical per-owner balance is not imported to the common route.
 assert(HomeRegistry::Register(reload,22,{"skyrim.esm",a.Cell}));
 assert(!City::NativeContainerRoute(reload,a.Cell));
 std::filesystem::remove_all(root);
}
''',('-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')))
city_client=(code/'client/Services/Generic/PartyHome.cpp').read_text()
city_vm=(code/'client/Games/Misc/BSScript.cpp').read_text()
city_inv=(code/'client/Games/Skyrim/TESObjectREFR.cpp').read_text()
assert 'CityHomeClient::DispatchNative(house.Cell)' in city_client
assert 'menu->ResumeCityHomePurchase(p.Target,p.Info)' in city_client
assert 'CityHomeClient::SkipCharge(city)' in city_inv and 'CityHomeClient::ObservedDebit(city,' in city_inv
assert 'vm->DispatchMethodCall2(handle,scope,method,args,callback)' in city_vm
print('PASS city house purchase wiring (native VM/game execution requires Skyrim)',flush=True)


# Actual exact marker readback and native effect calls for ordinary decorations.
# Not an engine or PEX test; simulate only Enable/Disable on original references.
decor_body=extract('client/Games/Misc/BSScript.cpp','struct DecorRefs','uint32_t StewardCharge(DragonFrameView* caller')
run('ordinary city furniture native marker actions and idempotence',headers+'''
#include <HomeCityPurchase.h>
namespace CityHomeClient{enum class Local:uint8_t{Unknown,Unowned,Owned,Partial};}
struct TESForm{uint32_t formID{};static TESForm* GetById(uint32_t);};
struct TESObjectREFR:TESForm{
 TESForm* baseForm{};bool disabled{},deleted{},temporary{};int calls{};
 bool IsDeleted()const{return deleted;}bool IsTemporary()const{return temporary;}
 bool IsDisabled()const{return disabled;}
 void Enable(){disabled=false;++calls;}void Disable(){disabled=true;++calls;}
};
template<class T>T* Cast(TESForm* p){return static_cast<T*>(p);}
TESForm base{0x3B};
std::map<uint32_t,TESObjectREFR> refs;
TESForm* TESForm::GetById(uint32_t id){auto it=refs.find(id);return it==refs.end()?nullptr:&it->second;}
'''+decor_body+'''
int main(){
 using namespace HomeCityPurchase;using L=CityHomeClient::Local;
 for(const auto& op:Furniture){
   refs.clear();refs[op.Marker]={{op.Marker},&base,!op.Hide,false,false,0};
   if(op.OldMarker)refs[op.OldMarker]={{op.OldMarker},&base,false,false,false,0};
   assert(ReadCityDecor(op)==L::Unowned);
   assert(ApplyCityDecor(op));assert(ReadCityDecor(op)==L::Owned);
   assert(!ApplyCityDecor(op)&&refs[op.Marker].calls==1);
   if(op.OldMarker){
      assert(refs[op.OldMarker].disabled&&refs[op.OldMarker].calls==1);
      refs[op.OldMarker].disabled=false;
      assert(ReadCityDecor(op)==L::Partial&&!ApplyCityDecor(op));
      assert(FinishCityDecor(op)&&ReadCityDecor(op)==L::Owned);
      assert(refs[op.Marker].calls==1&&refs[op.OldMarker].calls==2);
      assert(!FinishCityDecor(op));
   }
   refs[op.Marker].deleted=true;assert(ReadCityDecor(op)==L::Unknown&&!ApplyCityDecor(op));
 }
}
''',['-I'+str(code/'common')])


# Verify the actual TIF adapter's dispatch preconditions and one argument.
# Simulated VM cannot establish that Skyrim has bound a specific INFO in game.
tif_args=extract('client/Games/Misc/BSScript.cpp','struct CityTifArguments','bool FrameIsHouseQuest')
tif_dispatch=extract('client/Games/Misc/BSScript.cpp','CityHomeClient::TifDispatch CityHomeClient::TryTif','bool CityHomeClient::DispatchNative')
run('native TIF dispatch adapter: bound INFO, None argument, no fabricated binding',headers+'''
#include <HomeCityPurchase.h>
#include <cstdlib>
#include <cstddef>
#include <new>
struct TESForm{uint32_t formID{},formType{0x4C};static TESForm* GetById(uint32_t);};
TESForm info{HomeCityPurchase::Furniture[0].Info};
TESForm* TESForm::GetById(uint32_t id){return id==info.formID?&info:nullptr;}
struct BSFixedString{std::string value;explicit BSFixedString(const char* s):value(s){}};
namespace Memory{void* Allocate(size_t n){return std::malloc(n);}void Free(void* p){std::free(p);}}
namespace spdlog{template<class...T>void info(T&&...){}}
namespace BSScript{
 struct Object{uint64_t handle{123};uint64_t GetHandle(){return handle;}};
 struct Variable{bool none{};void Clear(){none=true;}};
 struct IFunctionArguments{
  struct Statement{uint8_t pad0[8];Variable* vars{};uint32_t capacity{},pad14{},size{},pad1C{};
   Variable storage[2];void SetSize(uint32_t n){size=n;capacity=2;vars=storage;}
  };
  virtual ~IFunctionArguments()=default;
  virtual bool Prepare(Statement&)const noexcept=0;
 };
 struct Policy{
  bool valid=true,available=true,matching=true;uint64_t handle=123;
  uint64_t GetHandleForObject(uint32_t t,const TESForm* f){assert(t==0x4C&&f==&info);return handle;}
  bool HandleIsType(uint32_t t,uint64_t h){return valid&&t==0x4C&&h==handle;}
  bool IsHandleObjectAvailable(uint64_t){return available;}
  void* GetObjectForHandle(uint32_t,uint64_t){return matching?&info:nullptr;}
 };
 struct IVirtualMachine{
  Policy policy;Object object;bool bound=true,accept=true;int calls=0;
  Policy* GetObjectHandlePolicy(){return &policy;}
  bool FindBoundObject(uint64_t h,const char* scope,Object*& out){
   assert(h==policy.handle&&std::string(scope)==HomeCityPurchase::Furniture[0].Variable);
   if(!bound)return false;
   out=&object;return true;
  }
  bool DispatchMethodCall2(uint64_t h,const BSFixedString& scope,const BSFixedString& method,
        IFunctionArguments* args,void*& callback){
   assert(h==policy.handle&&scope.value==HomeCityPurchase::Furniture[0].Variable&&
      method.value==HomeCityPurchase::Furniture[0].Fragment&&!callback);
   IFunctionArguments::Statement out;assert(args->Prepare(out)&&out.size==1&&out.vars[0].none);
   delete args;++calls;return accept;
  }
 };
}
struct GameVM{
 BSScript::IVirtualMachine* virtualMachine{};bool inactive{};
 static GameVM* Get();
};
BSScript::IVirtualMachine engine;GameVM game{&engine};
GameVM* GameVM::Get(){return &game;}
struct BoundScript{BSScript::Object* Value{};};
namespace CityHomeClient{
 enum class Local:uint8_t{Unknown,Unowned,Owned,Partial};
 enum class TifDispatch:uint8_t{Unavailable,Dispatched,Rejected};
 Local local=Local::Unowned;bool ready=true;
 Local ReadNative(uint32_t){return local;}
 bool NativeReady(){return ready;}
 uint32_t RuntimeInfo(uint32_t){return info.formID;}
 uint32_t OperationForInfo(uint32_t i){return i==info.formID?HomeCityPurchase::Furniture[0].Cell:0;}
 TifDispatch TryTif(uint32_t)noexcept;
}
'''+tif_args+tif_dispatch+'''
int main(){
 using namespace CityHomeClient;const auto id=HomeCityPurchase::Furniture[0].Cell;
 engine.bound=false;assert(TryTif(id)==TifDispatch::Unavailable&&engine.calls==0);
 engine.bound=true;engine.policy.matching=false;assert(TryTif(id)==TifDispatch::Unavailable&&engine.calls==0);
 engine.policy.matching=true;engine.object.handle=456;assert(TryTif(id)==TifDispatch::Unavailable&&engine.calls==0);
 engine.object.handle=123;info.formType=77;assert(TryTif(id)==TifDispatch::Unavailable&&engine.calls==0);
 info.formType=0x4C;local=Local::Owned;assert(TryTif(id)==TifDispatch::Rejected&&engine.calls==0);
 local=Local::Unowned;ready=false;assert(TryTif(id)==TifDispatch::Rejected&&engine.calls==0);
 ready=true;assert(TryTif(id)==TifDispatch::Dispatched&&engine.calls==1);
 engine.accept=false;assert(TryTif(id)==TifDispatch::Rejected&&engine.calls==2);
}
''',['-I'+str(code/'common')])
# Production ordering: accepted/rejected native dispatch both return before
# the old effect/debit path. Only an unbound preflight may fall back.
tif_path=city_client[city_client.index('const auto outcome=CityHomeClient::TryTif(house.Cell)'):]
assert tif_path.index('TifDispatch::Dispatched')<tif_path.index('TifDispatch::Rejected')<tif_path.index('p->RemoveItem(gold,')
assert 'ClearCityPending();return;' in tif_path[:tif_path.index('p->RemoveItem(gold,')]
assert 'if(waive)cityWaive.store(house.Cell,std::memory_order_release);' in city_client


# HOME-02: the same classification governs outgoing assignment and incoming
# inventory snapshots. Keep historical copied cells isolated and usable
# shared interiors on the ordinary route.
managed_home_cell=extract('client/Services/Generic/PartyHome.cpp',
    'bool HomeInstance::ManagedCell(', 'bool HomeInstance::SharedEstateInterior(')
run('shared acquired city homes use original STR container assignment route',headers+'''
#include <HomeCityPurchase.h>
namespace City=HomeCityPurchase;
namespace CampaignReplication{struct Link{enum class Mode{Disabled,Ready,Blocked};};}
namespace CampaignAccess{
 CampaignReplication::Link::Mode mode=CampaignReplication::Link::Mode::Ready;
 bool purchased=false,estatePurchased=false;auto Mode(){return mode;}
 bool NativeSharedCityHome(uint32_t){return purchased&&mode==CampaignReplication::Link::Mode::Ready;}
 bool NativeSharedEstateRoom(const TradeProperties::FormKey& key){return key.Plugin=="hearthfires.esm"&&key.Local==0x2FEC&&estatePurchased&&mode==CampaignReplication::Link::Mode::Ready;}
}
namespace HomeEstateConstruction{bool shared=true;bool SharedMode(){return shared;}}
namespace HomeInstance{
 bool ProjectionForm(uint32_t id){return id==91;}
 bool ManagedCell(uint32_t)noexcept;
}
const int catalog=1;
const int* CatalogCell(uint32_t id){return id==City::Houses[0].Cell||id==94||id==96?&catalog:nullptr;}
std::optional<TradeProperties::FormKey> NativeFormKey(uint32_t id)
{return id==96?std::optional{TradeProperties::FormKey{"hearthfires.esm",0x2FEC}}:std::nullopt;}
'''+managed_home_cell+'''
int main(){
 const auto a=City::Houses[0].Cell,b=City::Houses[1].Cell;
 assert(HomeInstance::ManagedCell(a)&&HomeInstance::ManagedCell(b));
 CampaignAccess::purchased=true;
 assert(!HomeInstance::ManagedCell(a)&&!HomeInstance::ManagedCell(b));
 assert(HomeInstance::ManagedCell(91)&&!HomeInstance::ManagedCell(92)&&!HomeInstance::ManagedCell(93));
 assert(HomeInstance::ManagedCell(94)&&!HomeInstance::ManagedCell(95));
 assert(HomeInstance::ManagedCell(96));
 CampaignAccess::estatePurchased=true;assert(!HomeInstance::ManagedCell(96));
 CampaignAccess::mode=CampaignReplication::Link::Mode::Blocked;
 assert(HomeInstance::ManagedCell(96));
 assert(HomeInstance::ManagedCell(a)&&HomeInstance::ManagedCell(b));
 CampaignAccess::mode=CampaignReplication::Link::Mode::Ready;
 HomeEstateConstruction::shared=false;
 assert(HomeInstance::ManagedCell(a)&&!HomeInstance::ManagedCell(b));
 CampaignAccess::mode=CampaignReplication::Link::Mode::Disabled;
 assert(!HomeInstance::ManagedCell(a)&&HomeInstance::ManagedCell(91));
}
''',['-I'+str(code/'common')])
shared_object_assign=extract('client/Services/Generic/ObjectService.cpp',
    'void ObjectService::OnCellChange(', 'void ObjectService::OnAssignObjectsResponse(')
assert 'if (HomeInstance::ManagedCell(pCell->formID)) return;' in shared_object_assign
assert 'if (!World::Get().GetServerSettings().SyncPlayerHomes && IsPlayerHome(pCell))' in shared_object_assign
assert 'HomeInstance::ManagedCell(cell->formID)) continue;' in (code/'client/Services/Generic/ObjectService.cpp').read_text()


# Existing trade cursor and journal, canonical original container rather
# than a legacy per-owner house instance. Exercise actual receipt code.
run('durable shared city storage: two players, one balance, restart and older cursor',headers+'''
#include <TradeLedger.h>
#include <filesystem>
int main(){
 namespace C=HomeCityPurchase;namespace S=HomeSharedStorage;
 const auto path=std::filesystem::temp_directory_path()/"stm-shared-city-stock";
 std::filesystem::remove_all(path);
 CampaignJournal::Journal j;assert(j.Open(path,71,"test",true));
 S::Address a{C::Houses[0].Cell,{"skyrim.esm",12345}};
 TradeProperties::FormKey sword{"skyrim.esm",400};
 HomeSnapshot::Ref r;r.Key=a.Ref;r.Base={"skyrim.esm",500};r.Type=28;r.Inventory=1;r.Scale=100;
 r.Items.push_back({sword,1,{}});
 HomeSnapshot::State seed;seed.Refs.push_back(r);
 assert(!S::Seed(j,a,seed.Encode()));
 assert(!S::NativeEstateRoute(j,C::Plots[0].Cell));
 assert(!S::NativeEstateRoute(j,a.Cell));
 assert(C::Publish(j,{a.Cell,0,5000,11,C::Action::Reserve}));
 auto reserved=C::Read(j,a.Cell);
 assert(reserved&&C::Publish(j,{a.Cell,reserved->Revision,5000,11,C::Action::Confirm}));
 assert(S::Seed(j,a,seed.Encode()));
 auto rev=j.Current();
 seed.Refs[0].Items[0].Count=99;assert(S::Seed(j,a,seed.Encode())&&j.Current()==rev);
 TradeLedger ledger(j,71);assert(ledger.Stream()==71);
 auto stock=ledger.SharedContainer(a);assert(stock&&stock->Items.size()==1&&stock->Items[0].Count==1);
 assert(ledger.CommitShared(11,a,sword,"",1,0,0));
 assert(!ledger.CommitShared(22,a,sword,"",1,0,0));
 assert(ledger.Ack("11",1));
 assert(ledger.CommitShared(22,a,sword,"",-1,3,0));
 assert(ledger.SharedContainer(a)->Items.empty()); // deposit not spendable before receipt ACK
 assert(ledger.Ack("22",1));
 assert(ledger.SharedContainer(a)->Items[0].Count==1);
 assert(!ledger.CommitShared(22,a,sword,"",-1,3,0)); // stale cursor
 CampaignJournal::Journal reload;assert(reload.Open(path,71,"test",false));
 TradeLedger after(reload,71);
 assert(after.Stream()==71&&after.AcceptCursor("11",71,0));
 assert(after.MatchesReceipt("11",71,0,1,"skyrim.esm",400,1,0));
 assert(after.Ack("11",1)&&after.SharedContainer(a)->Items[0].Count==1);
 assert(after.CommitShared(11,a,sword,"",1,1,1));
 assert(after.SharedContainer(a)->Items.empty());
 assert(!after.CommitShared(22,a,sword,"",1,2,1));
 std::filesystem::remove_all(path);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
shared_trade_client=(code/'client/Services/Generic/PartyTrade.cpp').read_text()
shared_trade_server=(code/'server/Services/PartyTrade.cpp').read_text()
assert 'object&&SetOriginalStock(*object,desired)' in shared_trade_client
assert 'open(object,0)' in shared_trade_client and 'auto* object=NativeTarget();' in shared_trade_client
assert 'ledger.CommitShared(h.Character' in shared_trade_server
common_publish=extract('server/Services/PartyTrade.cpp','void PublishCommonStock(', '\n}\n}\n\nvoid OverlayService::OnTrade')
assert 'HomeSharedStorage::Decode(account)' in common_publish
assert 'ledger.PersonalState(*address).Owner' in common_publish
assert 'h.SharedCell!=address->Cell' in common_publish and 'h.Ref.Encode()!=address->Ref.Encode()' in common_publish
assert 'HomeContainer(ledger,world,*recipient,h)' in common_publish
assert 'if(row.count<0) PublishCommonStock(ledger,m_world,row.peer,id);' in shared_trade_server
assert 'if(committed&&count>0&&h.SharedCell)' in shared_trade_server
assert 'HomeSharedStorage::Seed(j,address,bytes,&room)' in shared_trade_server
assert 'TradeOp::HomeStockNeeded' in shared_trade_client and 'TradeOp::HomeStockPart' in shared_trade_client
assert 'u.Data.Complete()' in shared_trade_server
assert 'NativeTrade::IsSharedContainer(pObject)) continue;' in (code/'client/Services/Generic/ObjectService.cpp').read_text()

# An authoritative invitation/open is not tied to the last idle wallet poll.
# The same actual local cursor and stream must still match, and a pending
# native mutation or uncertain receipt can never be bypassed.
adopt_peer_ready=extract('client/Services/Generic/PartyTrade.cpp',
    'bool AdoptPeerSessionReady(', 'bool SendPeerActivation(')
run('peer trade admission uses authoritative cursor without stale poll',headers+'''
struct Wallet {uint64_t stream{};uint32_t cursor{};uint64_t Stream()const{return stream;}uint32_t Cursor()const{return cursor;}};
struct PartyTrade {uint64_t Stream{};uint32_t Cursor{};};
bool receiptFailure{},nativeAwaiting{},walletReady{};
uint32_t readyCursor{},lastConflict{};
uint64_t readyStream{};
'''+adopt_peer_ready+'''
int main(){
 Wallet w{71,3};
 assert(AdoptPeerSessionReady(w,{71,3})&&walletReady&&readyCursor==3&&readyStream==71);
 walletReady=false;
 assert(!AdoptPeerSessionReady(w,{71,2})&&!walletReady);
 assert(!AdoptPeerSessionReady(w,{72,3})&&!walletReady);
 assert(!AdoptPeerSessionReady(w,{0,3})&&!walletReady);
 nativeAwaiting=true;assert(!AdoptPeerSessionReady(w,{71,3})&&!walletReady);
 nativeAwaiting=false;receiptFailure=true;assert(!AdoptPeerSessionReady(w,{71,3})&&!walletReady);
 receiptFailure=false;assert(AdoptPeerSessionReady({0,0},{71,0}));
}
''')
assert 'static_cast<uint32_t>(ledger.History(Name(*other)).size())' in shared_trade_server
assert 'static_cast<uint32_t>(ledger.History(Name(peer)).size())' in shared_trade_server
assert 'ledger.HasOutstanding(user)||ledger.HasOutstanding(Name(peer))' in shared_trade_server
assert 'peerActivation={form,id,fall,Clock::now()+5s}' in shared_trade_client
assert 'glm::distance(glm::vec3(player->position),glm::vec3(target->position))' in shared_trade_client
run('durable server receipt before asynchronous replica catch-up',headers+'''
#include <TradeLedger.h>
#include <filesystem>
int main(){
 const auto root=std::filesystem::temp_directory_path()/"stm-server-receipt-before-pull";
 std::filesystem::remove_all(root);
 CampaignJournal::Journal server,client;
 assert(server.Open(root/"server",99,"test",true));
 assert(client.Open(root/"client",99,"test",true));
 TradeLedger authority(server,99);assert(authority.Stream()==99);
 assert(authority.Commit({"11","22","skyrim.esm",400,-1,3},0));
 TradeLedger stale(client,99);
 assert(!stale.MatchesReceipt("11",0,0,1,"skyrim.esm",400,-1,3));
 assert(stale.AcceptServerReceipt("11",0,0,1,"skyrim.esm",400,-1,3,"",0));
 assert(!stale.AcceptServerReceipt("11",98,0,1,"skyrim.esm",400,-1,3,"",0));
 assert(!stale.AcceptServerReceipt("11",0,0,2,"skyrim.esm",400,-1,3,"",0));
 assert(!stale.AcceptServerReceipt("11",0,0,1,"skyrim.esm",400,-4,3,"",0));
 assert(!stale.AcceptServerReceipt("11",0,0,1,"skyrim.esm",400,-1,-1,"",0));
 assert(client.Append(client.Current(),server.Operations().back())==CampaignJournal::Result::Committed);
 TradeLedger caughtUp(client,99);
 assert(caughtUp.AcceptServerReceipt("11",0,0,1,"skyrim.esm",400,-1,3,"",0));
 assert(!caughtUp.AcceptServerReceipt("11",0,0,1,"skyrim.esm",401,-1,3,"",0));
 assert(!caughtUp.AcceptServerReceipt("11",0,0,1,"skyrim.esm",400,-1,4,"",0));
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])

witness_capture=extract('client/Services/Generic/QuestJournal.cpp',
    'void CampaignAccess::RememberRecoveryWitness(', 'uint32_t CampaignAccess::HomeScope(')
assert 'ReadSave(*credential)' in witness_capture and '*stamp!=authRequested' in witness_capture
assert 'LocalIdentity(world)' not in witness_capture



run('large initial shared stock: chunk assembly, interrupted publication, existing receipt and restart',headers+'''
#include <TradeLedger.h>
#include <filesystem>
int main(){
 namespace C=HomeCityPurchase;namespace S=HomeSharedStorage;namespace H=HomeSnapshot;
 const auto path=std::filesystem::temp_directory_path()/"stm-shared-large-stock";
 std::filesystem::remove_all(path);
 CampaignJournal::Journal j;assert(j.Open(path,73,"test",true));
 S::Address a{C::Houses[0].Cell,{"skyrim.esm",12345}};
 assert(C::Publish(j,{a.Cell,0,5000,11,C::Action::Reserve}));
 auto reserved=C::Read(j,a.Cell);
 assert(reserved&&C::Publish(j,{a.Cell,reserved->Revision,5000,11,C::Action::Confirm}));
 H::Ref r;r.Key=a.Ref;r.Base={"skyrim.esm",500};r.Type=28;r.Inventory=1;r.Scale=100;
 for(uint32_t n=10000;n<10200;++n)r.Items.push_back({{"skyrim.esm",n},3,{}});
 H::State seed;seed.Refs.push_back(r);assert(seed.Valid());
 const auto bytes=seed.Encode();
 assert(bytes.size()>1800&&bytes.size()<H::MaxBytes);
 const auto digest=H::Digest(bytes);
 const auto count=static_cast<uint32_t>((bytes.size()+H::PartBytes-1)/H::PartBytes);
 auto chunk=[&](uint32_t i){return std::string_view(bytes).substr(size_t(i)*H::PartBytes,H::PartBytes);};
 H::Upload upload;
 assert(!upload.Add(digest,count,1,chunk(1)));
 assert(upload.Add(digest,count,0,chunk(0))&&!upload.Complete());
 assert(!upload.Add(digest+1,count,1,chunk(1)));
 for(uint32_t n=1;n<count;++n)assert(upload.Add(digest,count,n,chunk(n)));
 assert(upload.Complete()&&upload.Bytes==bytes);
 // Simulate a crash after a durable part but before the final marker.
 const auto first=j.Current().Revision+1;
 assert(j.Append(j.Current(),{S::PartId(first,0),"home-shared-stock-part-v2",std::string(chunk(0))})==CampaignJournal::Result::Committed);
 assert(!S::Read(j,a));
 CampaignJournal::Journal resumed;assert(resumed.Open(path,73,"test",false));
 assert(!S::Read(resumed,a)&&S::Seed(resumed,a,upload.Bytes));
 const auto committed=resumed.Current();
 assert(S::Read(resumed,a)->Items.size()==200);
 assert(!S::Read(resumed,a,committed.Revision)); // marker not yet visible
 seed.Refs[0].Items[0].Count=99;
 assert(S::Seed(resumed,a,seed.Encode())&&resumed.Current()==committed);
 TradeLedger ledger(resumed,73);assert(ledger.Stream()==73);
 assert(ledger.CommitShared(11,a,r.Items[0].Base,"",1,0,0));
 assert(ledger.Ack("11",1));
 CampaignJournal::Journal restart;assert(restart.Open(path,73,"test",false));
 TradeLedger after(restart,73);assert(after.Stream()==73);
 const auto stock=after.SharedContainer(a);
 assert(stock&&stock->Items.size()==200&&stock->Items.front().Count==2);
 assert(after.MatchesReceipt("11",73,0,1,"skyrim.esm",10000,1,0));
 std::filesystem::remove_all(path);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])


run('personal access points: one account, explicit irreversible common discard, stale confirmation and recovery',headers+'''
#include <TradeLedger.h>
#include <filesystem>
int main(){
 namespace C=HomeCityPurchase;namespace S=HomeSharedStorage;
 const auto path=std::filesystem::temp_directory_path()/"stm-personal-stock";
 std::filesystem::remove_all(path);
 CampaignJournal::Journal j;assert(j.Open(path,79,"test",true));
 S::Address a{C::Houses[0].Cell,{"skyrim.esm",12345}}, other{a.Cell,{"skyrim.esm",12346}};
 S::Address b{C::Houses[1].Cell,{"skyrim.esm",12347}};
 TradeProperties::FormKey sword{"skyrim.esm",400},salt{"skyrim.esm",401};
 for(auto cell:{a.Cell,b.Cell}){
   assert(C::Publish(j,{cell,0,5000,11,C::Action::Reserve}));
   auto reserved=C::Read(j,cell);assert(reserved&&C::Publish(j,{cell,reserved->Revision,5000,11,C::Action::Confirm}));
 }
 auto seed=[&](const S::Address& address){
   HomeSnapshot::Ref r;r.Key=address.Ref;r.Base={"skyrim.esm",500};r.Type=28;r.Inventory=1;r.Scale=100;
   r.Items.push_back({sword,5,{}});HomeSnapshot::State s;s.Refs.push_back(r);assert(S::Seed(j,address,s.Encode()));
 };
 seed(a);seed(other);seed(b);
 TradeLedger ledger(j,79);assert(ledger.Stream()==79);
 assert(ledger.PersonalAction(11,a)==1&&ledger.SharedContainer(a)->Items[0].Count==5);
 auto version=ledger.HomeStockVersion();
 assert(ledger.CommitShared(22,a,sword,"",-1,3,0));
 assert(!ledger.SwitchPersonal(11,a,0,true,version)); // inventory changed since displayed
 assert(!ledger.SwitchPersonal(11,a,0,true,ledger.HomeStockVersion())); // pending deposit
 assert(ledger.Ack("22",1));
 assert(ledger.SharedContainer(a)->Items[0].Count==6);
 assert(ledger.SwitchPersonal(11,a,0,true,ledger.HomeStockVersion()));
 assert(!ledger.SharedContainer(a,22)&&ledger.SharedContainer(a,11)->Items.empty());
 assert(ledger.PersonalAction(11,a)==2&&!ledger.PersonalAction(22,a)&&!ledger.PersonalAction(11,other));
 assert(!ledger.SwitchPersonal(22,a,1,false,ledger.HomeStockVersion()));
 assert(!ledger.SwitchPersonal(11,other,0,true,ledger.HomeStockVersion()));
 assert(ledger.CommitShared(11,a,salt,"",-1,5,0));
 assert(!ledger.SwitchPersonal(11,a,1,false,ledger.HomeStockVersion()));
 assert(!ledger.SwitchPersonal(11,b,0,true,ledger.HomeStockVersion()));
 assert(ledger.Ack("11",1)&&ledger.SharedContainer(a,11)->Items[0].Count==1);
 assert(!ledger.SwitchPersonal(11,a,0,true,ledger.HomeStockVersion())); // replay cannot erase personal stock
 assert(ledger.SwitchPersonal(11,b,0,true,ledger.HomeStockVersion()));
 assert(ledger.SharedContainer(b,11)->Items[0].Base.Encode()==salt.Encode());
 assert(!ledger.CommitShared(22,b,salt,"",1,0,1));
 assert(ledger.SwitchPersonal(11,a,1,false,ledger.HomeStockVersion()));
 assert(ledger.SharedContainer(a,22)->Items.empty()&&ledger.SharedContainer(b,11)->Items[0].Count==1);
 assert(ledger.SwitchPersonal(11,b,1,false,ledger.HomeStockVersion()));
 assert(ledger.SharedContainer(b)->Items.empty()); // no access points but stock remains
 CampaignJournal::Journal restored;assert(restored.Open(path,79,"test",false));
 TradeLedger after(restored,79);assert(after.Stream()==79);
 assert(after.SharedContainer(a)->Items.empty()&&after.SharedContainer(b)->Items.empty());
 assert(after.MatchesReceipt("11",79,0,1,"skyrim.esm",401,-1,5));
 assert(after.MatchesReceipt("22",79,0,1,"skyrim.esm",400,-1,3));
 assert(!after.SwitchPersonal(11,a,0,true,after.HomeStockVersion()));
 assert(after.SwitchPersonal(11,other,0,true,after.HomeStockVersion()));
 assert(after.SharedContainer(other,11)->Items[0].Base.Encode()==salt.Encode());
 assert(after.SharedContainer(other,11)->Items[0].Count==1);
 assert(after.SwitchPersonal(22,a,2,true,after.HomeStockVersion()));
 assert(after.SharedContainer(a,22)->Items.empty()&&!after.SharedContainer(a,11));
 assert(after.CommitShared(22,a,sword,"",-1,2,1));
 assert(after.Ack("22",2)&&after.SharedContainer(a,22)->Items[0].Base.Encode()==sword.Encode());
 assert(after.SharedContainer(other,11)->Items[0].Base.Encode()==salt.Encode());
 std::filesystem::remove_all(path);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])

run('personal chest HUD native pointer capture: only matching press/release, modal and stale token',headers+'''
#include <HomeChestHud.h>
int main(){
 using namespace HomeChestHud;
 Press press;uint32_t action{};
 assert(!press.Down(1,Assign,{.2f,.5f}));
 assert(!press.Up(1,Assign,{.9f,.96f},action)&&action==None);
 assert(press.Down(1,Assign,{.9f,.96f}));
 assert(press.Up(1,Assign,{.9f,.96f},action)&&action==Ask);
 assert(press.Down(1,Assign,{.9f,.96f}));
 assert(press.Up(2,Assign,{.9f,.96f},action)&&action==None);
 assert(press.Down(1,Release,{.9f,.96f}));
 assert(press.Up(1,Release,{.2f,.5f},action)&&action==None);
 assert(press.Down(1,Confirm,{.44f,.57f}));
 assert(press.Up(1,Confirm,{.44f,.57f},action)&&action==Yes);
 assert(press.Down(1,Confirm,{.2f,.5f}));
 assert(press.Up(1,Confirm,{.56f,.57f},action)&&action==None);
 assert(press.Down(1,Confirm,{.56f,.57f}));
 assert(press.Up(1,Confirm,{.56f,.57f},action)&&action==No);
 assert(!press.Down(1,Hidden,{.9f,.96f}));
 assert(press.Down(1,Busy,{.2f,.5f}));
 assert(press.Up(1,Busy,{.2f,.5f},action)&&action==None);
 assert(Hit(Release,{.9f,.96f})==MakeShared);
}
''',['-I'+str(code/'common')])
assert 'ledger.SwitchPersonal(h.Character,address,e.Peer,e.Count==1,version)' in shared_trade_server
assert 'OtherHomeSession(e.Session,h)' in shared_trade_server
assert 'ledger.SharedContainer(address,h.Character)' in shared_trade_server
assert 'e.Peer!=h.AssignmentRevision' in shared_trade_server
assert 'sharedPromptVersion!=sharedStockVersion' in shared_trade_client
assert 'sharedSwitchPending&&sharedSwitchReply&&sharedRevision==sharedExpectedRevision' in shared_trade_client
projection=shared_trade_client.split('const bool projected=SetShadow(m_world,buffer,&refreshRequested);',1)[1].split('dirty=false;',1)[0]
assert 'if (!projected)' in projection
assert 'Send({TradeOp::Close,peer,session});ClearTrade();return;' in projection
assert 'ContainerChestMessage' in shared_trade_client and 'table[4]' in shared_trade_client
assert 'sharedControlsBlocked.load()' in shared_trade_client


run('inn access: two tenants, one physical reference, independent personal stock and old receipt replay',headers+'''
#include <TradeLedger.h>
#include <filesystem>
int main(){
 namespace I=HomeInn;namespace C=HomeCityPurchase;namespace S=HomeSharedStorage;
 const auto path=std::filesystem::temp_directory_path()/"stm-inn-stock";
 std::filesystem::remove_all(path);
 CampaignJournal::Journal j;assert(j.Open(path,81,"test",true));
 const auto& a=I::Rooms[0];const auto& b=I::Rooms[1];const auto& no=I::Rooms[6];
 assert(I::Storage(a.Plugin,a.Cell,a.Plugin,a.Container)==&a);
 assert(!I::Storage(a.Plugin,a.Cell,b.Plugin,b.Container));
 assert(!I::Storage(a.Plugin,a.Cell,"dragonborn.esm",a.Container));
 assert(I::Keeper(a.Plugin,a.KeeperA)&&!I::Keeper("dragonborn.esm",a.KeeperA));
 assert(!I::Keeper(a.Plugin,0)&&!I::Storage(no.Plugin,no.Cell,no.Plugin,0));
 assert(I::Near(a,a.X,a.Y,a.Z)&&!I::Near(a,a.X+421,a.Y,a.Z));
 const auto* guild=I::Storage("skyrim.esm",93136,"skyrim.esm",463155);
 assert(guild&&!guild->Rental&&guild->AlternateBed==954127);
 const auto* college=I::Storage("skyrim.esm",830353,"skyrim.esm",537037);
 assert(college&&!college->Rental);
 const auto* mod=I::Storage("alternate start - live another life.esp",201591,"alternate start - live another life.esp",201778);
 assert(mod&&mod->BaseKey().Plugin=="skyrim.esm");
 assert(I::Keeper("skyrim.esm",78438));
 std::istringstream bad("bad header");assert(!I::Read(bad));
 TradeLedger ledger(j,81);assert(ledger.Stream()==81);
 TradeProperties::FormKey sword{"skyrim.esm",400},salt{"skyrim.esm",401};
 assert(ledger.InnContainer(11,a)->Items.empty()&&ledger.InnContainer(22,a)->Items.empty());
 assert(!ledger.InnContainer(11,no));
 assert(ledger.CommitInn(11,a,sword,"",-1,3,0));
 assert(ledger.InnContainer(11,a)->Items.empty()); // pending deposit
 assert(ledger.CommitInn(22,a,salt,"",-1,3,0));
 assert(ledger.Ack("11",1)&&ledger.Ack("22",1));
 assert(ledger.InnContainer(11,b)->Items[0].Base.Encode()==sword.Encode());
 assert(ledger.InnContainer(11,*guild)->Items[0].Base.Encode()==sword.Encode());
 assert(ledger.InnContainer(22,*college)->Items[0].Base.Encode()==salt.Encode());
 assert(ledger.InnContainer(11,*mod)->Items[0].Base.Encode()==sword.Encode());
 assert(ledger.InnContainer(22,a)->Items[0].Base.Encode()==salt.Encode());
 assert(!ledger.CommitInn(22,a,sword,"",1,0,1));
 assert(!ledger.Commit({ "22",TradeLedger::PersonalAccount(11),"skyrim.esm",400,1,0,false,{}},1));
 const auto cell=C::Houses[0].Cell;
 S::Address city{cell,{"skyrim.esm",12345}};
 assert(C::Publish(j,{cell,0,5000,11,C::Action::Reserve}));
 auto reserved=C::Read(j,cell);assert(reserved&&C::Publish(j,{cell,reserved->Revision,5000,11,C::Action::Confirm}));
 HomeSnapshot::Ref r;r.Key=city.Ref;r.Base={"skyrim.esm",500};r.Type=28;r.Inventory=1;r.Scale=100;
 HomeSnapshot::State seed;seed.Refs.push_back(r);assert(S::Seed(j,city,seed.Encode()));
 assert(ledger.SwitchPersonal(11,city,0,true,ledger.HomeStockVersion()));
 assert(ledger.SharedContainer(city,11)->Items[0].Base.Encode()==sword.Encode());
 assert(ledger.SwitchPersonal(11,city,1,false,ledger.HomeStockVersion()));
 assert(ledger.SharedContainer(city)->Items.empty());
 CampaignJournal::Journal reload;assert(reload.Open(path,81,"test",false));
 TradeLedger after(reload,81);assert(after.Stream()==81&&after.AcceptCursor("11",81,0));
 assert(after.MatchesReceipt("11",81,0,1,"skyrim.esm",400,-1,3));
 assert(after.InnContainer(11,b)->Items[0].Count==1&&after.InnContainer(22,b)->Items[0].Base.Encode()==salt.Encode());
 assert(after.CommitInn(11,b,sword,"",1,0,1)&&after.Ack("11",2));
 assert(after.InnContainer(11,a)->Items.empty());
 std::filesystem::remove_all(path);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'ledger.CommitInn(h.Character,*h.Inn' in shared_trade_server
assert 'if(innPending){innTarget=form;sharedTarget.store(0);}' in shared_trade_client
assert 'PlayerOwns(ExplicitResidenceOwner(bed),*player)' in shared_trade_client
assert 'GrantedOwner(bedOwner,*player)' in shared_trade_client
assert 'NativeAllowed(bed)||!NativeAllowed(object)' in shared_trade_client
assert 'room->Binding()!=std::string(e.Text.data(),e.Text.size())' in shared_trade_server
assert 'if(innPending&&!InnRentalClient::RentedRoom' in shared_trade_client
assert 'if(innTarget&&!InnRentalClient::RentedRoom' in shared_trade_client
assert 'if(innPending||!sharedOpening' in shared_trade_client
assert 'InnRentalClient::LocalVariable(pActor)' in (code/'client/Services/Generic/ActorValueService.cpp').read_text()
assert 'InnRentalClient::LocalVariable(this)' in (code/'client/Games/Skyrim/Actor.cpp').read_text()

# Wire the gate to the actual registered OK callback, not a post-sleep event.
rest_client=(code/'client/Services/Generic/CalendarService.cpp').read_text()
assert 'std::strcmp(name,"OK")==0' in rest_client
assert 'inner.Process(method,&ConfirmRest)' in rest_client
assert 'TryConfirmRest())return;' in rest_client
assert 'return !s_gameClockLocked || (s_restMenuOpen&&s_restConfirmed);' in rest_client
assert 'if(!submitted)ReleaseRestAdmission();' in rest_client
assert 'm_restInvalidated=true;ReleaseRestAdmission();HideRestMenu();' in rest_client
assert 'request.Ticket=m_restTicket;' in rest_client
print('PASS rest admission native callback wiring and cancellation',flush=True)

# Shared sleep routes one targeted authoritative arrival before the general clock
# message and uses the actual native mode's own effect handler, never global sleep events.
sleep_server=(code/'server/Services/CalendarService.cpp').read_text()
sleep_vm=(code/'client/Games/Misc/BSScript.cpp').read_text()
sleep_client=(code/'client/Services/Generic/CalendarService.cpp').read_text()
assert 'notice.SleepPhase=2;notice.RestCompleted=true' in sleep_server
assert sleep_server.index('notice.SleepPhase=2;notice.RestCompleted=true') < sleep_server.index('SendTimeResync(true);')
assert 'm_generation==grant.Generation+1' in sleep_client
assert sleep_client.index('effect=PreparePersonalSleepBonus(grant.Hours)') < sleep_client.index('clock->GameDaysPassed->f += days;') < sleep_client.index('!DispatchPersonalSleepBonus(effect)')
assert 'OnTimeUpdate(arrival);' in sleep_client
assert 'ScriptPropertyHandle(vm,exhaustion,"PlayerAlias")' in sleep_vm
assert 'ScriptPropertyForm(vm,alias,"PlayerRef"' in sleep_vm
assert 'vm->SetPropertyValue(exhaustion.Value,"playerSleeping",sleeping)' in sleep_vm
assert 'BSFixedString method("DecreaseExhaustion");' in sleep_vm
assert 'survival?survivalScript:"PlayerSleepQuestScript"' in sleep_vm
print('PASS targeted shared sleep clock and native SurvivalMode bonus wiring',flush=True)


# HOME-01: original plot purchase records also define a single starter credit.
# This exercises the real durable reservation/confirmation and reopening, not
# native stage execution, the installed PEX, or subsequent log-stock mutations.
run('Hearthfire plot purchase and initial shared log credits',headers+'''
#include <HomeCityPurchase.h>
#include <filesystem>
namespace C=HomeCityPurchase;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-plot-purchase-check";
 std::filesystem::remove_all(root);CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& a=C::Plots[0];const auto& b=C::Plots[1];const auto& c=C::Plots[2];
 assert(C::PlotByQuest(0x305E)==&a&&C::PlotByQuest(0xBE09)==&b&&C::PlotByQuest(0x10BEE)==&c);
 assert(!C::PlotByQuest(0x0300305E)&&!C::PlotPurchaseInfo(0x1234)&&C::PlotPurchaseInfo(0x300A));
 assert(C::InitialLogs(j)==0);
 for(const auto& p:C::Plots){assert(C::FromKey(C::Key(p.Cell))==&p);assert(!C::NativeContainerRoute(j,p.Cell));}
 assert(C::Publish(j,{a.Cell,0,5000,11,C::Action::Reserve}));
 auto s=C::Read(j,a.Cell);assert(s&&C::InitialLogs(j)==0);
 assert(!C::Publish(j,{a.Cell,s->Revision,5000,22,C::Action::Reserve}));
 assert(!C::Publish(j,{a.Cell,s->Revision,5000,22,C::Action::Confirm}));
 assert(C::Publish(j,{a.Cell,s->Revision,5000,11,C::Action::Confirm}));
 assert(C::InitialLogs(j)==20&&!C::Publish(j,{a.Cell,s->Revision,5000,11,C::Action::Confirm}));
 assert(C::Publish(j,{b.Cell,0,5000,22,C::Action::Reserve}));
 auto t=C::Read(j,b.Cell);assert(t&&C::Publish(j,{b.Cell,t->Revision,5000,22,C::Action::Cancel}));
 assert(C::InitialLogs(j)==20);
 t=C::Read(j,b.Cell);assert(t&&C::Publish(j,{b.Cell,t->Revision,5000,22,C::Action::Reserve}));
 t=C::Read(j,b.Cell);assert(t&&C::Publish(j,{b.Cell,t->Revision,5000,22,C::Action::Confirm}));
 assert(C::InitialLogs(j)==40);
 CampaignJournal::Journal reload;assert(reload.Open(root,17,"test",false));assert(C::InitialLogs(reload)==40);
 assert(!C::NativeContainerRoute(reload,a.Cell)&&C::Read(reload,a.Cell)->Buyer==11&&C::Read(reload,b.Cell)->Buyer==22);
 std::filesystem::remove_all(root);
}
''',('-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')))
assert 'quest->ScriptSetStage(HomeCityPurchase::PlotPurchaseStage)' in city_vm
assert 'if(const auto plot=PlotCharge(caller,policy))return plot;' in city_vm
assert 'p.PlotDone&&p.LogsBefore>=0&&CityLogs()==p.LogsBefore+City::InitialPlotLogs' in city_client
assert 'CityHomeClient::PlotStageDone(questFormId,stage,epoch)' in (code/'client/Services/Generic/QuestService.cpp').read_text()
assert 'CityHomeClient::OperationForDialogue(opt->quest->formID,info,target)' in (code/'client/Games/Misc/MenuTopicManager.cpp').read_text()


# HOME-02: actual estate catalog admission + existing shared/personal ledger.
# The same plot account spans its original house and basement; a hidden or
# unlisted reference never becomes a network storage account.
run('Hearthfire ordinary storage: native binding, one shared stock, personal account and restart',headers+r'''
#include <TradeLedger.h>
#include <filesystem>
#include <cstdlib>
namespace C=HomeCityPurchase;namespace S=HomeSharedStorage;namespace E=HomeEstateCatalog;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-estate-stock-check";
 std::filesystem::remove_all(root);std::filesystem::create_directories(root);
 auto key=[](uint32_t id){return TradeProperties::FormKey{"hearthfires.esm",id};};
 const auto& plot=C::Plots[0];auto room=key(0x2FEC),basement=key(0x4849),ref=key(0x888),ref2=key(0x889),base=key(0x999);
 const auto q=C::Key(plot.Cell);std::ostringstream catalog;
 catalog<<"STM-ESTATE-INDEX 1\nE "<<q<<" "<<room.Encode()<<" "<<TradeProperties::FormKey{"skyrim.esm",0x3C}.Encode()<<" "<<key(0x3063).Encode()<<" "<<key(0x307B).Encode()<<"\n"
 <<"I "<<q<<" "<<room.Encode()<<"\nI "<<q<<" "<<basement.Encode()<<"\n"
 <<"S "<<q<<" "<<room.Encode()<<" "<<ref.Encode()<<" "<<base.Encode()<<"\n"
 <<"S "<<q<<" "<<basement.Encode()<<" "<<ref2.Encode()<<" "<<base.Encode()<<"\n";
 {std::ofstream f(root/"CoopEstateIndex.txt");f<<catalog.str();}
 assert(setenv("STM_CAMPAIGN_ROOT",root.c_str(),1)==0);
 const auto& cat=E::Host();assert(cat);
 auto a=S::FromRoom(room,ref,&*cat,&base),b=S::FromRoom(basement,ref2,&*cat,&base);
 assert(a&&b&&a->Cell==plot.Cell&&b->Cell==plot.Cell);
 auto wrong=key(0x998);
 assert(!S::FromRoom(room,ref2,&*cat)&&!S::FromRoom(basement,ref,&*cat)&&!S::FromRoom(room,ref,&*cat,&wrong));
 assert(S::FromRoom(room,key(0x777),&*cat)&&S::FromRoom(room,ref,nullptr));
 CampaignJournal::Journal j;assert(j.Open(root/"journal",17,"test",true));
 HomeSnapshot::Ref r;r.Key=ref;r.Base=base;r.Type=28;r.Inventory=1;r.Scale=100;
 const TradeProperties::FormKey clay{"hearthfires.esm",0x1234};
 r.Items.push_back({clay,2,{}});
 HomeSnapshot::State seed;seed.Refs.push_back(r);
 assert(!S::Seed(j,*a,seed.Encode()));
 assert(C::Publish(j,{plot.Cell,0,5000,11,C::Action::Reserve}));
 auto p=C::Read(j,plot.Cell);assert(p&&C::Publish(j,{plot.Cell,p->Revision,5000,11,C::Action::Confirm}));
 assert(S::Route(j,*a)&&!S::Route(j,{plot.Cell,key(0x777)}));
 seed.Refs[0].Base=wrong;assert(!S::Seed(j,*a,seed.Encode()));
 seed.Refs[0].Base=base;assert(S::Seed(j,*a,seed.Encode()));
 assert(S::InRoom(j,*a,room)&&!S::InRoom(j,*a,basement));
 seed.Refs[0].Key=ref2;seed.Refs[0].Items.clear();assert(S::Seed(j,*b,seed.Encode()));
 TradeLedger ledger(j,17);assert(ledger.Stream()==17);
 assert(ledger.CommitShared(11,*a,clay,"",1,0,0)&&ledger.Ack("11",1));
 assert(ledger.SharedContainer(*a,22)->Items[0].Count==1);
 assert(ledger.SwitchPersonal(11,*a,0,true,ledger.HomeStockVersion()));
 assert(!ledger.SharedContainer(*a,22)&&ledger.SharedContainer(*a,11)->Items.empty());
 assert(!ledger.SwitchPersonal(11,*b,0,true,ledger.HomeStockVersion())); // one personal point per estate
 assert(ledger.CommitShared(11,*a,clay,"",-1,1,1)&&ledger.Ack("11",2));
 CampaignJournal::Journal reload;assert(reload.Open(root/"journal",17,"test",false));
 TradeLedger after(reload,17);
 assert(after.Stream()==17&&after.SharedContainer(*a,11)->Items[0].Count==1&&!after.SharedContainer(*a,22));
 assert(after.SharedContainer(*b,22)->Items.empty());
 assert(HomeRegistry::Register(reload,22,basement));
 assert(!S::Route(reload,*a)&&!S::Route(reload,*b)); // never import old per-owner stock
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'CampaignAccess::NativeSharedStorage(*address)' in shared_trade_client
assert 'HomeSharedStorage::InRoom(CampaignAccess::Authority().Journal,address,room)' in shared_trade_server
assert 'HomeSharedStorage::CanOpen(j,*selected,room)' in shared_trade_server


# HOME-01: actual journal stock from purchased plots and signed receipts.
run('Hearthfire lumber: starter credit, concurrent gains, serialized debit, retries and reopen',headers+r'''
#include <HomeLumber.h>
#include <filesystem>
namespace C=HomeCityPurchase;namespace L=HomeLumber;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-lumber-check";
 std::filesystem::remove_all(root);CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& a=C::Plots[0];const auto& b=C::Plots[1];
 assert(L::Read(j)->Count==0&&!L::Publish(j,{11,1,10,0}));
 auto buy=[&](uint32_t plot,uint64_t buyer){
   assert(C::Publish(j,{plot,0,5000,buyer,C::Action::Reserve}));
   const auto s=C::Read(j,plot);assert(s&&C::Publish(j,{plot,s->Revision,5000,buyer,C::Action::Confirm}));
 };
 buy(a.Cell,11);assert(L::Read(j)->Count==20);
 const L::Change gain{11,1,20,0}, other{22,1,10,0};
 assert(L::Publish(j,gain)&&L::Publish(j,other));
 assert(L::Read(j)->Count==50&&L::Read(j)->Has(gain));
 assert(L::Publish(j,gain)&&L::Read(j)->Count==50);
 assert(!L::Publish(j,{11,1,21,0})&&!L::Publish(j,{11,3,1,0}));
 assert(!L::Publish(j,{11,2,-1,0})&&!L::Publish(j,{11,2,1,7}));
 const L::Change debit{11,2,-50,7};
 assert(L::Publish(j,debit)&&L::Read(j)->Count==0);
 assert(!L::Publish(j,{22,2,-1,8})&&L::Publish(j,debit));
 buy(b.Cell,22);assert(L::Read(j)->Count==20);
 assert(L::Publish(j,{22,2,-5,9})&&L::Read(j)->Count==15);
 CampaignJournal::Journal reopened;assert(reopened.Open(root,17,"test",false));
 auto state=L::Read(reopened);assert(state&&state->Count==15&&state->Plots==2&&state->Next(11)==3&&state->Next(22)==3);
 assert(L::Recorded(reopened,debit)&&L::Publish(reopened,debit)&&L::Read(reopened)->Count==15);
 assert(L::Decode(gain.Encode())==gain&&!L::Decode(gain.Encode()+" "));
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'lumber.Armed=false' in city_client
assert 'LumberGrant(static_cast<uint32_t>(e.SnapshotDigest),e.SnapshotPart)' in city_client
assert 'ScopedInventoryOverride suppress;' in city_client
assert 'CityLogs()==count&&Workbench::RefreshLumberCount()' in city_client
assert 'if(building)return;' in city_client
assert 'BSFixedString scope("BYOHHouseBuildingScript"),method("UpdateLogCount")' in city_vm
assert 'seats.HoldsConstruction' in (code/'server/Services/PartyHome.cpp').read_text()
assert 'Workbench::LumberBusy()' in (code/'client/Games/SaveLoad.cpp').read_text()


# Actual journal: a native exterior operation is not another resource debit.
run('Hearthfire exterior native receipt: plot admission, stable identity, duplicate and reopen',headers+r'''
#include <HomeLumber.h>
#include <filesystem>
namespace C=HomeCityPurchase;namespace L=HomeLumber;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-exterior-check";
 std::filesystem::remove_all(root);CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& plot=C::Plots[0];const auto& other=C::Plots[1];
 const L::Exterior e{11,7,plot.EstateQuest,0x100,2,0x200};
 assert(L::DecodeExterior(e.Encode())==e&&!L::DecodeExterior(e.Encode()+" "));
 assert(!L::PublishExterior(j,e));
 assert(C::Publish(j,{plot.Cell,0,5000,11,C::Action::Reserve}));
 auto p=C::Read(j,plot.Cell);assert(C::Publish(j,{plot.Cell,p->Revision,5000,11,C::Action::Confirm}));
 assert(L::Publish(j,{11,1,-2,7}));
 const auto before=j.Current();assert(L::PublishExterior(j,e));
 const auto after=j.Current();assert(after.Revision==before.Revision+1);
 // Even a build without a lumber debit changes the admission revision.
 assert(L::Read(j)->Revision==after.Revision&&L::Read(j)->Count==18);
 assert(L::PublishExterior(j,e)&&j.Current()==after&&L::RecordedExterior(j,e));
 auto bad=e;bad.Marker++;assert(!L::PublishExterior(j,bad));
 bad=e;bad.Token++;assert(!L::PublishExterior(j,bad)); // same native index
 bad=e;bad.Plot=other.EstateQuest;assert(!L::PublishExterior(j,bad));
 bad=e;bad.Index=128;assert(!L::Valid(bad));
 auto stock=L::Read(j);assert(stock&&stock->Count==18&&stock->ExteriorBuilds.size()==1&&*stock->FindExterior(e)==e);
 CampaignJournal::Journal reopened;assert(reopened.Open(root,17,"test",false));
 stock=L::Read(reopened);assert(stock&&stock->Count==18&&stock->Revision==after.Revision&&*stock->FindExterior(e)==e);
 assert(L::Publish(reopened,{11,2,-1,8})&&L::Read(reopened)->Count==17);
 assert(L::Read(reopened)->Revision==reopened.Current().Revision);
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'ObserveExteriorNative(apThis,stackArgument)' in city_vm
assert 'BSFixedString scope("BYOHHouseScript"),method("BuildHouseExteriorPart")' in city_vm
assert 'b.Holding->AddObjectToContainer(b.Token,nullptr,1,nullptr)' in city_vm
assert 'b.Holding->RemoveItem(b.Token,1,ITEM_REMOVE_REASON::kRemove,nullptr,player)' in city_vm
assert 'HomeLumber::PublishConstruction(CampaignAccess::Authority().Journal,*c)' in (code/'server/Services/PartyHome.cpp').read_text()
assert 'UpdateExterior(m_world)' in city_client


# Admission checks the real local readiness function, not merely a simulated
# balance. An asynchronously imported build can advance the stock revision
# before the native replay/readback catches up.
construction_ready=extract('client/Services/Generic/PartyHome.cpp',
    'bool LumberReady()\n{','bool ProjectLumber(')
run('construction admission requires applied effects at the exact stock revision',headers+'''
struct {uint64_t Epoch=1,Campaign=11,Character=22;uint32_t Revision=8,Balance=20;int64_t Last=20;bool Armed=true;} lumber;
struct {uint64_t Epoch=1,Campaign=11,Character=22;uint32_t Revision=8;bool Ready=true;} exterior;
struct {uint32_t Cell=0;} cityPending;
uint64_t ScriptedTravelEpoch(){return 1;}
bool lumberSettled=true,exteriorSettled=true;
bool LumberSettled(){return lumberSettled;}
bool ExteriorSettled(){return exteriorSettled;}
'''+construction_ready+'''
int main(){
 assert(LumberReady()&&LumberGrant(8,20));
 lumber.Revision=9; // remote construction cost no logs, but its effect is new
 assert(!LumberReady()&&!LumberGrant(9,20)&&!LumberGrant(8,20));
 exterior.Revision=9;exterior.Ready=false;
 assert(!LumberReady());
 exterior.Ready=true;assert(LumberReady()&&LumberGrant(9,20)&&!LumberGrant(8,20));
 exteriorSettled=false;assert(!LumberGrant(9,20));exteriorSettled=true;
 exterior.Character=33;assert(!LumberReady());exterior.Character=22;
 exterior.Epoch=2;assert(!LumberReady());exterior.Epoch=1;
 assert(LumberReady());
}
''')
assert 'exterior.Revision=stock->Revision;' in city_client


# Reuse the same journal/lease route for permanent structural pieces,
# including finishing a room. Old exterior encodings remain canonical.
run('Hearthfire structural receipt compatibility, identity and replay revision',headers+r'''
#include <HomeLumber.h>
#include <filesystem>
namespace C=HomeCityPurchase;namespace L=HomeLumber;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-structure-check";
 std::filesystem::remove_all(root);CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& plot=C::Plots[0];
 assert(C::Publish(j,{plot.Cell,0,5000,11,C::Action::Reserve}));
 auto p=C::Read(j,plot.Cell);assert(C::Publish(j,{plot.Cell,p->Revision,5000,11,C::Action::Confirm}));
 const L::Exterior old{11,7,plot.EstateQuest,0x100,2,0x200};
 const L::Exterior part{11,7,plot.EstateQuest,0x101,2,0x201,true,47,2,0};
 const L::Exterior later{11,7,plot.EstateQuest,0x102,154,0x202,true,80,0,3};
 assert(L::DecodeExterior(old.Encode())==old&&L::DecodeExterior(part.Encode())==part&&L::DecodeExterior(later.Encode())==later);
 assert(L::PublishExterior(j,old)&&L::PublishExterior(j,part)&&L::PublishExterior(j,later));
 auto head=j.Current();assert(L::PublishExterior(j,part)&&j.Current()==head);
 auto bad=part;bad.Token++;assert(!L::PublishExterior(j,bad));
 bad=part;bad.Finish=13;assert(!L::Valid(bad));
 bad=part;bad.Structure=false;assert(!L::Valid(bad));
 auto stock=L::Read(j);assert(stock&&stock->Count==20&&stock->Revision==head.Revision&&stock->ExteriorBuilds.size()==3);
 CampaignJournal::Journal reopened;assert(reopened.Open(root,17,"test",false));
 stock=L::Read(reopened);assert(stock&&stock->ExteriorBuilds[0]==old&&stock->ExteriorBuilds[1]==part&&stock->ExteriorBuilds[2]==later);
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'BSFixedString scope("BYOHHouseBuildingScript"),method("BuildHousePart")' in city_vm
assert 'out.vars[2].Clear();out.vars[3].Set(Finish);out.vars[4].Set(Start);out.vars[5].Set(Layout);' in city_vm
assert 'ObserveStructureNative(apThis,stackArgument)' in city_vm
assert 'ConstructionArrayEntry(vm,building,"HouseQuests",location,questFormType)!=quest' in city_vm
assert 'EmptyProperty(vm,recipe,"RemoveItem")&&EmptyProperty(vm,recipe,"RemoveItem2")' in city_vm
assert '(c.Structure||c.Interior()||c.Remodel||c.Trophy)&&exterior.StructureDone!=c.Id()' in city_client

# Execute actual readback and dispatch argument construction against small
# native stubs. This does not execute the game's scripts or VM ABI.
structure_stages=extract('client/Games/Misc/BSScript.cpp','bool StructureStages(', 'struct InteriorArguments')
interior_args=extract('client/Games/Misc/BSScript.cpp','struct InteriorArguments final', '// Only the native room-1')
structure_read=extract('client/Games/Misc/BSScript.cpp','Workbench::ExteriorState Workbench::ReadExterior(', 'bool Workbench::DispatchExterior(')
run('structural stage readback and original master argument order',headers+'''
namespace HomeLumber{struct Exterior{bool Structure=true;uint32_t PartId=47,Finish=2,Start=3,Room=0,LayoutSequence=0,ToggleSequence=0;bool Remodel=false,Disabled=false,Trophy=false;bool Interior()const{return Room!=0;}};}
namespace Workbench{enum class ExteriorState{Unknown,Missing,NeedsToken,Complete,Deferred};ExteriorState ReadExterior(const HomeLumber::Exterior&)noexcept;}
Workbench::ExteriorState ReadTrophy(const HomeLumber::Exterior&){return Workbench::ExteriorState::Unknown;}
struct TESQuest{std::set<uint16_t> stages;bool IsStageReached(uint16_t s){return stages.contains(s);}} quest;
int oppositeToken=0;
struct Ref{bool disabled=true;int count=0,otherCount=0;bool IsDisabled(){return disabled;}int GetItemCountInInventory(void* token){return token==&oppositeToken?otherCount:count;}} marker,holding,player;
struct PlayerCharacter{static Ref* Get(){return &player;}};
struct ExteriorBinding{TESQuest* Quest{};Ref* Marker{};Ref* Holding{};void* Token{};bool InTrigger{},Remodeled{};void* OtherToken{};};
bool resolved=true,inTrigger=false,remodeled=false;
bool ResolveExterior(const HomeLumber::Exterior&,ExteriorBinding& b){b={&quest,&marker,&holding,nullptr,inTrigger,remodeled,&oppositeToken};return resolved;}
namespace Memory{void Free(void* p){::operator delete(p);}}
namespace BSScript{
 struct Variable{int value=-1;bool none=false;void Set(int v){value=v;none=false;}void Clear(){none=true;}};
 struct IFunctionArguments{struct Statement{Variable values[6];Variable* vars=values;uint32_t size=0,capacity=6;void SetSize(uint32_t n){size=n;}};
 virtual ~IFunctionArguments()=default;virtual bool Prepare(Statement&)const noexcept=0;};
}
'''+structure_stages+interior_args+structure_read+'''
int main(){
 using E=Workbench::ExteriorState;HomeLumber::Exterior e;
 assert(Workbench::ReadExterior(e)==E::Missing);
 marker.disabled=false;assert(Workbench::ReadExterior(e)==E::Unknown);
 quest.stages={120,130,1020};assert(Workbench::ReadExterior(e)==E::NeedsToken);
 holding.count=1;assert(Workbench::ReadExterior(e)==E::Complete);
 marker.disabled=true;assert(Workbench::ReadExterior(e)==E::Complete); // later native replacement
 holding.count=0;assert(Workbench::ReadExterior(e)==E::Unknown); // never repeat a room finish
 inTrigger=true;player.count=1;assert(Workbench::ReadExterior(e)==E::Complete);
 resolved=false;assert(Workbench::ReadExterior(e)==E::Unknown);
 StructureArguments args(1,e);BSScript::IFunctionArguments::Statement out;
 assert(args.Prepare(out)&&out.size==6&&out.vars[0].value==1&&out.vars[1].value==47&&
        out.vars[2].none&&out.vars[3].value==2&&out.vars[4].value==3&&out.vars[5].value==0);
 resolved=true;e.Structure=false;e.Room=3;marker.disabled=true;holding.count=0;player.count=0;
 assert(Workbench::ReadExterior(e)==E::Missing);
 marker.disabled=false;assert(Workbench::ReadExterior(e)==E::NeedsToken);
 holding.count=1;assert(Workbench::ReadExterior(e)==E::Complete);
 marker.disabled=true;assert(Workbench::ReadExterior(e)==E::Unknown);
 InteriorArguments interior(2,e);assert(interior.Prepare(out)&&out.size==4&&out.vars[0].value==2&&
    out.vars[1].value==47&&out.vars[2].none&&out.vars[3].value==3);
 e.Room=0;e.Remodel=true;inTrigger=false;holding.count=0;marker.disabled=false;
 assert(Workbench::ReadExterior(e)==E::Missing);
 remodeled=true;assert(Workbench::ReadExterior(e)==E::Unknown); // flag alone is insufficient
 marker.disabled=true;assert(Workbench::ReadExterior(e)==E::NeedsToken);
 holding.count=1;assert(Workbench::ReadExterior(e)==E::Complete);
 remodeled=false;assert(Workbench::ReadExterior(e)==E::Unknown); // token alone is insufficient
 e.Remodel=false;e.Structure=true;e.LayoutSequence=1;e.Finish=0;e.Start=0;
 holding.count=0;marker.disabled=false;assert(Workbench::ReadExterior(e)==E::Missing);
 holding.count=1;assert(Workbench::ReadExterior(e)==E::Complete);
 marker.disabled=true;assert(Workbench::ReadExterior(e)==E::Complete); // selected native token persists
 holding.count=2;assert(Workbench::ReadExterior(e)==E::Unknown);
 holding.count=1;quest.stages.clear();assert(Workbench::ReadExterior(e)==E::Unknown);
 StructureArguments plan(1,e);assert(plan.Prepare(out)&&out.vars[3].value==0&&out.vars[4].value==0&&out.vars[5].value==1);
 e.LayoutSequence=0;e.ToggleSequence=1;e.Disabled=true;quest.stages={120};
 marker.disabled=false;holding.count=0;holding.otherCount=1;
 assert(Workbench::ReadExterior(e)==E::Missing);
 marker.disabled=true;assert(Workbench::ReadExterior(e)==E::NeedsToken);
 holding.count=1;assert(Workbench::ReadExterior(e)==E::NeedsToken);
 holding.otherCount=0;assert(Workbench::ReadExterior(e)==E::Complete);
 inTrigger=true;player.otherCount=1;assert(Workbench::ReadExterior(e)==E::NeedsToken);
 player.otherCount=0;player.count=1;assert(Workbench::ReadExterior(e)==E::Unknown); // duplicate
 player.count=0;e.Disabled=false;assert(Workbench::ReadExterior(e)==E::Missing);
 marker.disabled=false;assert(Workbench::ReadExterior(e)==E::Complete);
}
''')


# No per-furniture catalog: the room, variant, native list index and recipe
# determine identity. Receipts for other rooms may have the same token/index.
run('Hearthfire interior room/variant identity, shared revision and reopen',headers+r'''
#include <HomeLumber.h>
#include <filesystem>
namespace C=HomeCityPurchase;namespace L=HomeLumber;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-interior-check";
 std::filesystem::remove_all(root);CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& plot=C::Plots[0];
 assert(C::Publish(j,{plot.Cell,0,5000,11,C::Action::Reserve}));
 auto p=C::Read(j,plot.Cell);assert(C::Publish(j,{plot.Cell,p->Revision,5000,11,C::Action::Confirm}));
 const L::Exterior outside{11,7,plot.EstateQuest,0x100,2,0x200};
 const L::Exterior a{11,7,plot.EstateQuest,0x101,2,0x201,false,47,0,0,1,1};
 const L::Exterior b{11,7,plot.EstateQuest,0x101,2,0x202,false,47,0,0,1,2};
 const L::Exterior room{11,7,plot.EstateQuest,0x101,2,0x203,false,47,0,0,12,0};
 assert(L::DecodeExterior(outside.Encode())==outside&&L::DecodeExterior(a.Encode())==a&&L::DecodeExterior(b.Encode())==b&&L::DecodeExterior(room.Encode())==room);
 assert(a.RoomListIndex()==0&&b.RoomListIndex()==1&&room.RoomListIndex()==12);
 assert(a.RoomEnableProperty()=="Room01AEnableList"&&b.RoomEnableProperty()=="Room01BEnableList"&&room.RoomEnableProperty()=="Room12EnableList");
 assert(L::PublishExterior(j,outside)&&L::PublishExterior(j,a)&&L::PublishExterior(j,b)&&L::PublishExterior(j,room));
 auto head=j.Current();assert(L::PublishExterior(j,b)&&j.Current()==head);
 auto bad=a;bad.Token++;assert(!L::PublishExterior(j,bad));
 bad=room;bad.Variant=1;assert(!L::Valid(bad));
 bad=a;bad.Variant=0;assert(!L::Valid(bad));
 bad=room;bad.Room=13;assert(!L::Valid(bad));
 auto stock=L::Read(j);assert(stock&&stock->Count==20&&stock->Revision==head.Revision&&stock->ExteriorBuilds.size()==4&&*stock->FindExterior(b)==b);
 CampaignJournal::Journal reopened;assert(reopened.Open(root,17,"test",false));
 stock=L::Read(reopened);assert(stock&&*stock->FindExterior(a)==a&&*stock->FindExterior(room)==room);
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'BSFixedString scope("BYOHHouseBuildingScript"),method("BuildHouseInteriorPart")' in city_vm
assert 'ConstructionArrayEntry(vm,building,"RoomMasterLists",e.RoomListIndex(),0x5B)' in city_vm
assert 'ConstructionArrayEntry(vm,house,"RoomHoldingChests",e.RoomListIndex(),61)' in city_vm
assert 'ObserveInteriorNative(apThis,stackArgument)' in city_vm
assert 'else if(exterior.InteriorSeen==c.Id())exterior.StructureDone=c.Id();' in city_client
assert 'c.Interior()&&!exterior.InteriorDone.contains(c.Id())' in city_client
assert 'Workbench::FinishInteriorContext(c)' in city_client


# The same original marker can first be enabled by construction, then
# disabled by remodel. Journal identity is the one irreversible remodel
# of this plot, not another furniture or structural marker.
run('Hearthfire remodel ordered receipt, historical marker reuse and reopen',headers+r'''
#include <HomeLumber.h>
#include <filesystem>
namespace C=HomeCityPurchase;namespace L=HomeLumber;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-remodel-check";
 std::filesystem::remove_all(root);CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& plot=C::Plots[0];
 assert(C::Publish(j,{plot.Cell,0,5000,11,C::Action::Reserve}));
 auto p=C::Read(j,plot.Cell);assert(C::Publish(j,{plot.Cell,p->Revision,5000,11,C::Action::Confirm}));
 const L::Exterior structure{11,7,plot.EstateQuest,0x100,9,0x200,true,47,0,0};
 const L::Exterior a{11,7,plot.EstateQuest,0x101,2,0x201,false,47,0,0,1,1};
 const L::Exterior remodel{11,7,plot.EstateQuest,0x102,9,0x200,false,3,0,0,0,0,true};
 const L::Exterior b{11,8,plot.EstateQuest,0x103,3,0x202,false,48,0,0,1,2};
 assert(L::DecodeExterior(remodel.Encode())==remodel);
 assert(L::PublishExterior(j,structure)&&L::PublishExterior(j,a)&&L::PublishExterior(j,remodel));
 auto head=j.Current();assert(L::PublishExterior(j,remodel)&&j.Current()==head);
 auto bad=remodel;bad.Token++;assert(!L::PublishExterior(j,bad));
 bad=remodel;bad.Room=1;assert(!L::Valid(bad));
 bad=a;bad.Token++;bad.Index++;bad.Marker=0x203;assert(!L::PublishExterior(j,bad));
 assert(L::PublishExterior(j,b));
 CampaignJournal::Journal reopened;assert(reopened.Open(root,17,"test",false));
 auto stock=L::Read(reopened);assert(stock&&stock->ExteriorBuilds.size()==4&&stock->Count==20);
 assert(*stock->RemodelFor(plot.EstateQuest)==remodel&&*stock->FindExterior(a)==a&&*stock->FindExterior(b)==b);
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'BSFixedString scope("BYOHHouseScript"),method("RemodelEntryRoom")' in city_vm
assert 'ObserveRemodelNative(apThis,stackArgument)' in city_vm
assert 'if(e.Remodel&&e.Marker!=actual)return false;' in city_vm
assert 'stock->RemodelFor(c.Plot)' in city_client


# Actual journal: repeatable plan A -> B -> A, with independent plots and
# exact retries. No manually enumerated layout recipes.
run('Hearthfire repeatable native plan selections: order, retries, old receipts and restart',headers+r'''
#include <HomeLumber.h>
#include <filesystem>
namespace C=HomeCityPurchase;namespace L=HomeLumber;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-layout-check";
 std::filesystem::remove_all(root);CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& plot=C::Plots[0];const auto& other=C::Plots[1];
 for(const auto* p:{&plot,&other}){
  assert(C::Publish(j,{p->Cell,0,5000,11,C::Action::Reserve}));
  auto state=C::Read(j,p->Cell);assert(C::Publish(j,{p->Cell,state->Revision,5000,11,C::Action::Confirm}));
 }
 const L::Exterior permanent{11,7,plot.EstateQuest,0x100,9,0x200,true,47,0,0};
 const L::Exterior a{11,7,plot.EstateQuest,0x101,20,0x201,true,51,0,0,0,0,false,1};
 const L::Exterior b{11,7,plot.EstateQuest,0x102,21,0x202,true,52,0,0,0,0,false,2};
 auto again=a;again.LayoutSequence=3;again.Lease=8;
 auto independent=a;independent.Plot=other.EstateQuest;
 assert(L::DecodeExterior(a.Encode())==a&&L::DecodeExterior(permanent.Encode())==permanent);
 assert(L::PublishExterior(j,permanent));
 assert(!L::PublishExterior(j,b)); // missing earlier choice
 assert(L::PublishExterior(j,a)&&L::PublishExterior(j,b)&&L::PublishExterior(j,again));
 auto head=j.Current();
 assert(L::PublishExterior(j,a)&&L::PublishExterior(j,again)&&j.Current()==head);
 auto conflict=b;conflict.Token++;assert(!L::PublishExterior(j,conflict));
 conflict=again;conflict.LayoutSequence=4;conflict.Finish=1;assert(!L::Valid(conflict));
 assert(L::PublishExterior(j,independent));
 auto stock=L::Read(j);assert(stock&&stock->Count==40&&stock->NextLayout(plot.EstateQuest)==4&&
    *stock->LatestLayout(plot.EstateQuest)==again&&*stock->LatestLayout(other.EstateQuest)==independent);
 assert(*stock->FindExterior(a)==a&&*stock->FindExterior(permanent)==permanent);
 CampaignJournal::Journal reopened;assert(reopened.Open(root,17,"test",false));
 stock=L::Read(reopened);assert(stock&&stock->Revision==reopened.Current().Revision&&stock->Count==40&&
    *stock->LatestLayout(plot.EstateQuest)==again&&stock->ExteriorBuilds.size()==5);
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'BYOHHouseBuildingAdditionLayoutTOKENList' in city_vm
assert '(e.LayoutSequence||e.ToggleSequence)&&!LayoutReplayAvailable(e,b)' in city_vm
assert 'if(e.LayoutSequence)return false; // original master creates the selection token' in city_vm
assert 'latest->LayoutSequence!=c.LayoutSequence' in city_client
assert 'pending.LayoutSequence>evidence->LayoutSequence' in city_client


# Repeatable reciprocal workbench choices share a native marker but not a
# recipe ID. Independent benches and plots must not supersede each other.
run('Hearthfire reversible workbench receipts: independent pairs, exact retries, reopen',headers+r'''
#include <HomeLumber.h>
#include <filesystem>
namespace C=HomeCityPurchase;namespace L=HomeLumber;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-bench-toggle-check";
 std::filesystem::remove_all(root);CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& plot=C::Plots[0];const auto& other=C::Plots[1];
 for(const auto* p:{&plot,&other}){
  assert(C::Publish(j,{p->Cell,0,5000,11,C::Action::Reserve}));
  auto state=C::Read(j,p->Cell);assert(C::Publish(j,{p->Cell,state->Revision,5000,11,C::Action::Confirm}));
 }
 const L::Exterior on{11,7,plot.EstateQuest,0x101,20,0x201,true,51,0,0,0,0,false,0,1,0x102,false};
 const L::Exterior off{11,7,plot.EstateQuest,0x102,21,0x201,true,52,0,0,0,0,false,0,2,0x101,true};
 auto again=on;again.ToggleSequence=3;again.Lease=8;
 auto independent=on;independent.Plot=other.EstateQuest;
 auto second=on;second.Marker=0x202;second.Token=0x103;second.OtherToken=0x104;second.Index=22;second.PartId=53;
 assert(L::DecodeExterior(on.Encode())==on&&L::DecodeExterior(off.Encode())==off);
 assert(!L::PublishExterior(j,off));
 assert(L::PublishExterior(j,on)&&L::PublishExterior(j,off)&&L::PublishExterior(j,again));
 auto head=j.Current();assert(L::PublishExterior(j,off)&&j.Current()==head);
 auto bad=again;bad.ToggleSequence=4;bad.OtherToken=0x109;assert(!L::PublishExterior(j,bad));
 bad=again;bad.ToggleSequence=4;bad.Disabled=true;assert(!L::PublishExterior(j,bad));
 bad=again;bad.OtherToken=bad.Token;assert(!L::Valid(bad));
 bad=again;bad.Finish=1;assert(!L::Valid(bad));
 assert(L::PublishExterior(j,independent)&&L::PublishExterior(j,second));
 CampaignJournal::Journal reopened;assert(reopened.Open(root,17,"test",false));
 auto stock=L::Read(reopened);assert(stock&&stock->Count==40&&stock->ExteriorBuilds.size()==5&&
    *stock->LatestToggle(plot.EstateQuest,on.Marker)==again&&
    *stock->LatestToggle(other.EstateQuest,on.Marker)==independent&&
    *stock->LatestToggle(plot.EstateQuest,second.Marker)==second&&
    stock->NextToggle(plot.EstateQuest,on.Marker)==4&&*stock->FindExterior(off)==off);
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'ToggleOther(vm,opposite)!=form' in city_vm
assert 'ToggleEffect(vm,house,index,oppositeDisabled)!=marker' in city_vm
assert 'latest->ToggleSequence!=c.ToggleSequence' in city_client
assert 'b.Holding->RemoveItem(b.OtherToken,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr)' in city_vm


# Compile the actual overlay declaration with the pinned STR constructor.
# A default-constructed Papyrus output variable may be destroyed after a
# failed lookup, or Reset() by a successful lookup. It must start as None,
# even in stack memory containing stale nonzero bytes.
variable_decl=extract('client/Games/Skyrim/Misc/BSScript.h','    struct Variable\n','    // https://github.com/Ryan-rsm-McKenzie')
variable_ctor=extract('client/Games/Skyrim/Misc/BSScript.cpp','BSScript::Variable::Variable()','BSScript::Variable::~Variable()')
run('Papyrus output variable starts as valid None on reused storage',headers+'''
#include <cstddef>
#include <cstring>
#include <new>
struct BSScript{
 struct Object{};
'''+variable_decl+'''
};
'''+variable_ctor+'''
BSScript::Variable::~Variable()noexcept{Reset();}
void BSScript::Variable::Reset()noexcept{
 // Model only the required native Reset precondition. Do not execute VM code.
 assert(type==kEmpty||type==kInteger);
 type=kEmpty;data.pObj=nullptr;
}
int main(){
 using V=BSScript::Variable;
 alignas(V) unsigned char storage[sizeof(V)];
 for(unsigned char pattern:{0xA5,0xFF,0x01}){
  std::memset(storage,pattern,sizeof(storage));
  auto* value=::new(static_cast<void*>(storage)) V;
  assert(value->type==V::kEmpty&&value->data.pObj==nullptr);
  value->~V(); // failed GetPropertyValue
  std::memset(storage,pattern,sizeof(storage));
  value=::new(static_cast<void*>(storage)) V;
  value->Reset(); // successful native assignment first cleans old value
  value->type=V::kInteger;value->data.i=7;
  value->~V();
 }
}
''')


# The same trophy recipe can be used at different original bases. The
# journal records one build per base, never a save-local dynamic FormID.
run('Hearthfire trophy base identity, conflicting choices and reopen',headers+r'''
#include <HomeLumber.h>
#include <filesystem>
namespace C=HomeCityPurchase;namespace L=HomeLumber;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-trophy-check";
 std::filesystem::remove_all(root);CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& plot=C::Plots[0];const auto& other=C::Plots[1];
 for(const auto* p:{&plot,&other}){
  assert(C::Publish(j,{p->Cell,0,5000,11,C::Action::Reserve}));
  auto state=C::Read(j,p->Cell);assert(C::Publish(j,{p->Cell,state->Revision,5000,11,C::Action::Confirm}));
 }
 assert(C::PlotByInteriorCell(0x2FEC)==plot.EstateQuest&&C::PlotByInteriorCell(0x4849)==plot.EstateQuest);
 assert(C::PlotByInteriorCell(0x11CB3)==other.EstateQuest&&C::PlotByInteriorCell(0)==0);
 L::Exterior a{11,7,plot.EstateQuest,0x101,20,0x201};
 a.Trophy=true;a.PartId=51;a.BuildMarker=0x301;a.IdleMarker=0x401;
 auto b=a;b.Marker=0x202;b.BuildMarker=0x302;b.IdleMarker=0;
 auto independent=a;independent.Plot=other.EstateQuest;
 assert(L::DecodeExterior(a.Encode())==a&&L::DecodeExterior(b.Encode())==b);
 assert(L::PublishExterior(j,a)&&L::PublishExterior(j,b)&&L::PublishExterior(j,independent));
 auto head=j.Current();assert(L::PublishExterior(j,a)&&j.Current()==head);
 auto bad=a;bad.Token++;assert(!L::PublishExterior(j,bad));
 bad=b;bad.Marker++;bad.BuildMarker=a.BuildMarker;assert(!L::PublishExterior(j,bad));
 bad=a;bad.BuildMarker=bad.Marker;assert(!L::Valid(bad));
 bad=a;bad.IdleMarker=bad.BuildMarker;assert(!L::Valid(bad));
 bad=a;bad.Structure=true;assert(!L::Valid(bad));
 bad=a;bad.BuildMarker=0xFF000001;assert(!L::Valid(bad));
 const L::Exterior ordinary{11,7,plot.EstateQuest,0x102,20,0x210};
 assert(L::PublishExterior(j,ordinary));
 CampaignJournal::Journal reopened;assert(reopened.Open(root,17,"test",false));
 auto stock=L::Read(reopened);assert(stock&&stock->Count==40&&stock->ExteriorBuilds.size()==4&&
    *stock->FindExterior(a)==a&&*stock->FindExterior(b)==b&&*stock->FindExterior(independent)==independent&&
    *stock->FindExterior(ordinary)==ordinary);
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
trophy_state=extract('client/Games/Misc/BSScript.cpp','Workbench::ExteriorState TrophyReadback(', 'Workbench::ExteriorState ReadTrophy(')
run('trophy actual state classifier: no duplicate spawn after partial native result',headers+'''
namespace Workbench{enum class ExteriorState{Unknown,Missing,NeedsToken,Complete,Deferred};}
'''+trophy_state+'''
int main(){
 using E=Workbench::ExteriorState;
 assert(TrophyReadback(true,false,false,true,0,0)==E::Missing);
 assert(TrophyReadback(false,false,false,true,0,0)==E::Unknown);
 assert(TrophyReadback(true,true,true,false,1,0)==E::Complete);
 assert(TrophyReadback(false,true,true,false,1,0)==E::Complete);
 assert(TrophyReadback(false,true,true,false,0,0)==E::Deferred);
 assert(TrophyReadback(false,true,false,true,0,0)==E::Unknown);
 assert(TrophyReadback(true,true,true,false,0,0)==E::Unknown);
 assert(TrophyReadback(true,false,true,false,1,0)==E::Unknown);
 assert(TrophyReadback(true,true,false,true,1,0)==E::Unknown);
 assert(TrophyReadback(true,true,true,false,2,0)==E::Unknown);
 assert(TrophyReadback(true,false,false,true,0,1)==E::Unknown);
}
''')
run('trophy lease belongs to the actual original base',headers+r'''
#include <HomeSeatLeases.h>
int main(){
 namespace L=HomeSeatLeases;
 L::Table table;L::Claim c{1,2,3,4,5,L::ConstructionScope,6,"hearthfires.esm:001234",0,7,8};
 auto now=L::Clock::now();
 assert(table.Change(1,c,now));
 assert(table.HoldsConstruction(8,5,3,4,7,now,c.Ref));
 assert(!table.HoldsConstruction(8,5,3,4,7,now,"wrong base"));
 assert(table.HoldsConstruction(8,5,3,4,7,now));
 assert(!table.HoldsConstruction(8,5,3,4,7,now+std::chrono::seconds(31),c.Ref));
}
''',['-I'+str(code/'common')])
assert 'BSFixedString scope("BYOHHouseBuildingScript"),method("BuildTrophy")' in city_vm
assert 'ObserveTrophyNative(apThis,stackArgument)' in city_vm
assert 'TrophyLink(vm,base,nullptr)!=build||TrophyLink(vm,base,keyword)!=idle' in city_vm
assert 'if(e.Trophy)return false; // native base is destroyed' in city_vm
assert 'workbench.Ref!=TradeProperties::FormKey{"hearthfires.esm",base}.Encode()' in city_client

assert 'exterior.TrophyApplied.contains(c.Id())' in city_client
assert 'exterior={};exterior.Epoch=epoch' in city_client


# Steward orders extend the existing durable purchase state machine, not a
# separate payment or furniture ledger. The exact native room flag replay
# is intentionally independent from the later shared-arrival admission.
run('Hearthfire steward room order: one payer, plot ownership, canonical keys, reload',headers+'''
#include <HomeLumber.h>
#include <filesystem>
namespace C=HomeCityPurchase;namespace L=HomeLumber;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-steward-order-check";
 std::filesystem::remove_all(root);CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& plot=C::Plots[0];const auto& other=C::Plots[1];
 std::set<std::string> keys;std::set<uint32_t> ids;
 for(const auto* op:C::All){assert(keys.insert(C::Key(op->Cell)).second);assert(ids.insert(op->Cell).second);assert(C::FromKey(C::Key(op->Cell))==op);}
 assert(C::StewardRooms.size()==36);
 for(const auto& p:C::Plots)for(uint32_t r=0;r<C::StewardRoomCount;++r){
   const auto* op=C::StewardOrder(p.EstateQuest,r);
   assert(op&&op->Parent==p.Cell&&op->StewardRoom==r+1);
   assert(C::FromKey(C::Key(op->Cell))==op);
   assert(!C::FromKey(C::Key(op->Cell)+"x")); // canonical keys only
   assert(!C::NativeContainerRoute(j,op->Cell));
 }
 assert(!C::StewardOrder(plot.EstateQuest,12)&&!C::StewardOrder(123,0));
 assert(C::StewardRoomForInfo(0x15D49)==0&&C::StewardRoomForInfo(0x15D4B)==1);
 assert(C::StewardRoomForInfo(0xB0A3)==2&&C::StewardRoomForInfo(0x15D36)==11);
 assert(!C::StewardRoomForInfo(0x1234));
 const auto& a=*C::StewardOrder(plot.EstateQuest,0);
 const auto& b=*C::StewardOrder(plot.EstateQuest,2);
 const auto& c=*C::StewardOrder(other.EstateQuest,0);
 assert(!C::Publish(j,{a.Cell,0,500,11,C::Action::Reserve}));
 auto buy=[&](const C::House& p,uint64_t author){
   assert(C::Publish(j,{p.Cell,0,5000,author,C::Action::Reserve}));
   const auto s=C::Read(j,p.Cell);assert(s&&C::Publish(j,{p.Cell,s->Revision,5000,author,C::Action::Confirm}));
 };
 buy(plot,11);buy(other,22);
 assert(C::Publish(j,{a.Cell,0,500,11,C::Action::Reserve}));
 auto s=C::Read(j,a.Cell);assert(s&&s->Buyer==11&&s->Status==C::Phase::Reserved);
 assert(!C::Publish(j,{a.Cell,s->Revision,500,22,C::Action::Reserve}));
 assert(!C::Publish(j,{a.Cell,s->Revision,500,22,C::Action::Confirm}));
 assert(!C::Publish(j,{b.Cell,0,500,22,C::Action::Reserve}));
 assert(C::Publish(j,{c.Cell,0,500,22,C::Action::Reserve}));
 assert(C::Publish(j,{a.Cell,s->Revision,500,11,C::Action::Confirm}));
 assert(!C::Publish(j,{a.Cell,s->Revision,500,11,C::Action::Confirm}));
 assert(C::Publish(j,{b.Cell,0,500,22,C::Action::Reserve}));
 CampaignJournal::Journal reload;assert(reload.Open(root,17,"test",false));
 assert(C::Read(reload,a.Cell)->Status==C::Phase::Purchased&&C::Read(reload,a.Cell)->Buyer==11);
 assert(C::Read(reload,b.Cell)->Status==C::Phase::Reserved);
 assert(C::Read(reload,c.Cell)->Status==C::Phase::Reserved);
 const auto stock=L::Read(reload);assert(stock&&stock->Plots==2&&stock->Count==40&&stock->ExteriorBuilds.empty());
 std::filesystem::remove_all(root);
}
''',('-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')))
assert 'StewardOperation(target,*room)' in city_client
assert 'StewardCharge(caller,policy)' in city_vm
assert 'ConstructionArrayEntry(b.Vm,b.Script,"HouseStewards",i,140)' in city_vm
assert 'b.Flag,2.f' in city_vm and 'ApplyStewardOrder(*house)' in city_vm
assert 'if(op->StewardRoom)return TifDispatch::Unavailable;' in city_vm
print('PASS steward order admission and exact native flag wiring (engine not executed)',flush=True)


run('Hearthfire steward shared absence and two individual returns',headers+'''
#include <HomeStewardArrival.h>
using namespace HomeStewardArrival;
using namespace std::chrono_literals;
int main(){
 Cycle c;
 assert(!c.Observe(0,10)&&!c.Number);
 assert(!c.Observe(3,11)&&!c.Number);
 assert(!c.Observe(2,12)&&!c.Number);
 assert(!c.Observe(0,13)&&c.Away&&c.Number==1&&c.Left==13);
 assert(c.Observe(1,15)==1&&c.Elapsed==2&&!c.Away);
 assert(c.Observe(3,18)==2&&c.Elapsed==2&&c.Returned==3);
 assert(!c.Observe(2,19)&&!c.Observe(3,20)&&c.Elapsed==2);
 assert(!c.Observe(0,21)&&c.Number==2&&c.Away);
 assert(c.Observe(3,23)==3&&c.Elapsed==2);
 assert(!c.Observe(0,5)&&!c.Number&&!c.Away);
 Cohort pair;const auto t=Clock::now();
 const std::array<uint32_t,3> plots{0x305E,0xBE09,0x10BEE};
 pair.Report(0,{true,true,1,1,plots[0],t},t);
 assert(!pair.Ready({1,1},t));
 pair.Report(1,{true,true,1,1,plots[1],t},t);
 assert(pair.Ready({1,1},t));pair.Observe(plots,1);
 pair.Report(0,{true,true,1,2,0,t+1s},t+1s);
 assert(!pair.Ready({2,2},t+1s));
 pair.Report(1,{true,true,1,2,plots[1],t+1s},t+1s);
 assert(pair.Ready({2,2},t+1s));pair.Observe(plots,2);
 assert(pair.Plots[0].Away&&!pair.Plots[1].Away&&!pair.Plots[2].Number);
 pair.Report(0,{true,true,1,3,plots[0],t+2s},t+2s);
 auto returns=pair.Observe(plots,3);assert(returns[0]==1&&!returns[1]&&!returns[2]);
 pair.Report(1,{true,true,1,3,plots[0],t+3s},t+3s);
 returns=pair.Observe(plots,4);assert(returns[0]==2&&pair.Plots[0].Elapsed==1&&pair.Plots[1].Away);
 pair.Report(0,{true,false,1,4,0,t+4s},t+4s);
 assert(!pair.Ready({4,3},t+4s)&&!pair.Plots[0].Number);
 pair.Report(0,{true,true,2,4,0,t+5s},t+5s);
 assert(!pair.Ready({4,3},t+5s));
 pair.Report(1,{true,true,1,4,0,t+5s},t+5s);
 assert(pair.Ready({4,4},t+5s));pair.Observe(plots,6);
 assert(!pair.Plots[0].Number);
 pair.Report(0,{true,true,2,5,plots[0],t+11s},t+11s);
 assert(!pair.Ready({5,4},t+11s)&&!pair.Plots[0].Number);
}
''',['-I'+str(code/'common')])
assert 'ConstructionArrayEntry(master.Vm,master.Script,"HouseLocations",i,0x68)' in city_vm
assert 'e.AccessGuest=plot.value_or(0);e.AccessRight=plot?0:1' in city_client
steward_server=(code/'server/Services/PartyHome.cpp').read_text()
assert 'cohort.Ready({players[0]->LocationEpoch(),players[1]->LocationEpoch()},now)' in steward_server
assert 'world.GetCalendarService().StewardDays()' in steward_server
print('PASS steward presence uses native locations and existing server calendar',flush=True)


run('steward returns: journal native invocation, paid-order snapshot and ordering',headers+'''
#include <HomeLumber.h>
#include <filesystem>
namespace S=HomeStewardArrival;namespace C=HomeCityPurchase;namespace L=HomeLumber;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-native-steward-returns";std::filesystem::remove_all(root);
 CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& plot=C::Plots[0];const auto& a=*C::StewardOrder(plot.EstateQuest,0);
 const auto& b=*C::StewardOrder(plot.EstateQuest,2);
 auto buy=[&](const C::House& p,uint64_t author){
   assert(C::Publish(j,{p.Cell,0,500,author,C::Action::Reserve}));
   const auto state=C::Read(j,p.Cell);assert(state&&C::Publish(j,{p.Cell,state->Revision,500,author,C::Action::Confirm}));
 };
 assert(L::PaidStewardRooms(j,plot.EstateQuest)==0);buy(plot,11);buy(a,11);
 assert(L::PaidStewardRooms(j,plot.EstateQuest)==1);
 S::Cycle cycle;cycle.Observe(3,10);cycle.Observe(0,11);
 assert(cycle.Observe(1,13)==1&&cycle.Pending==1&&cycle.Elapsed==2);
 S::Step first{1,plot.EstateQuest,std::bit_cast<uint32_t>(float(cycle.Elapsed)),1,11};
 assert(first.Valid()&&S::Decode(first.Encode())==first);
 auto invalid=first;invalid.Rooms=5;assert(!L::PublishSteward(j,invalid));
 invalid=first;invalid.Sequence=2;assert(!L::PublishSteward(j,invalid));
 assert(L::PublishSteward(j,first));auto head=j.Current();assert(L::PublishSteward(j,first)&&j.Current()==head);
 cycle.Pending=0;assert(!cycle.Observe(1,14)&&!cycle.Pending);
 // A later order belongs only to subsequent calls, not earlier replay.
 buy(b,22);assert(L::PaidStewardRooms(j,plot.EstateQuest)==5);
 assert(cycle.Observe(3,15)==2&&cycle.Pending==2&&cycle.Elapsed==2);
 S::Step second{2,plot.EstateQuest,first.DaysBits,5,22};assert(L::PublishSteward(j,second));
 auto stock=L::Read(j);assert(stock&&stock->Count==20&&stock->NextSteward()==3&&stock->StewardSteps.size()==2);
 assert(stock->StewardSteps[0].second==first&&stock->StewardSteps[1].second==second);
 CampaignJournal::Journal reload;assert(reload.Open(root,17,"test",false));stock=L::Read(reload);
 assert(stock&&stock->StewardSteps[0].second.Rooms==1&&stock->StewardSteps[1].second.Rooms==5);
 assert(stock->Revision==reload.Current().Revision&&stock->Count==20);
 cycle.Observe(0,16);assert(!cycle.Pending);
 assert(cycle.Observe(3,17)==3&&cycle.Pending==3&&cycle.Elapsed==1);
 std::filesystem::remove_all(root);
}
''',('-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')))
assert 'HomeLumber::PublishSteward(journal,step)' in steward_server
assert 'e.SnapshotParts=1;' in city_client
assert 'CityHomeClient::DispatchSteward(step)' in city_client
assert 'STMCoopStewardRevision' in city_vm and 'method("STMCoopEnableRoomFurniture")' in city_vm
print('PASS steward admission and original-script dispatch wiring; runtime PEX/VM acceptance still required',flush=True)


run('Hearthfire discovery without estate index: original room, immutable stock and personal account',headers+r'''
#include <TradeLedger.h>
#include <filesystem>
#include <cstdlib>
namespace C=HomeCityPurchase;namespace S=HomeSharedStorage;namespace E=HomeEstateCatalog;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-native-estate-stock";
 std::filesystem::remove_all(root);std::filesystem::create_directories(root);
 assert(setenv("STM_CAMPAIGN_ROOT",root.c_str(),1)==0);
 assert(!std::filesystem::exists(root/"CoopEstateIndex.txt"));
 const auto& catalog=E::Host();assert(catalog&&catalog->Estates.empty()&&catalog->RoomEstate.empty());
 auto key=[](uint32_t id){return TradeProperties::FormKey{"hearthfires.esm",id};};
 const auto& plot=C::Plots[0];auto room=key(0x2FEC),basement=key(0x4849),ref=key(0x888),base=key(0x999);
 const auto a=S::FromRoom(room,ref,nullptr,&base);assert(a&&a->Cell==plot.Cell);
 assert(!S::FromRoom(key(0x777),ref,nullptr)&&!S::FromRoom(room,{"skyrimcoophomeinstances.esp",1},nullptr));
 CampaignJournal::Journal j;assert(j.Open(root/"journal",17,"test",true));
 HomeSnapshot::Ref row;row.Key=ref;row.Base=base;row.Type=28;row.Inventory=1;row.Scale=100;auto clay=key(0x1234);
 row.Items.push_back({clay,2,{}});HomeSnapshot::State seed;seed.Refs.push_back(row);
 assert(!S::CanOpen(j,*a,room)&&!S::Seed(j,*a,seed.Encode(),&room));
 assert(C::Publish(j,{plot.Cell,0,5000,11,C::Action::Reserve}));
 auto p=C::Read(j,plot.Cell);assert(p&&C::Publish(j,{plot.Cell,p->Revision,5000,11,C::Action::Confirm}));
 assert(S::CanOpen(j,*a,room,&base)&&!S::Route(j,*a)&&!S::Recorded(j,*a));
 assert(!S::Seed(j,*a,seed.Encode())); // no unbound publication
 assert(S::Seed(j,*a,seed.Encode(),&room)&&S::Route(j,*a)&&S::Recorded(j,*a));
 assert(S::InRoom(j,*a,room)&&!S::InRoom(j,*a,basement));
 auto wrong=key(0x998);
 assert(!S::CanOpen(j,*a,room,&wrong)&&!S::CanOpen(j,*a,basement));
 const auto head=j.Current();assert(S::Seed(j,*a,seed.Encode(),&room)&&j.Current()==head);
 assert(!S::Seed(j,*a,seed.Encode(),&basement));
 auto otherRoom=key(0x11CB3);const auto& other=C::Plots[1];auto moved=S::FromRoom(otherRoom,ref,nullptr);
 assert(moved&&C::Publish(j,{other.Cell,0,5000,11,C::Action::Reserve}));
 p=C::Read(j,other.Cell);assert(p&&C::Publish(j,{other.Cell,p->Revision,5000,11,C::Action::Confirm}));
 assert(!S::CanOpen(j,*moved,otherRoom)&&!S::Seed(j,*moved,seed.Encode(),&otherRoom));
 TradeLedger ledger(j,17);
 assert(ledger.CommitShared(11,*a,clay,"",1,0,0)&&ledger.Ack("11",1));
 assert(ledger.SharedContainer(*a,22)->Items[0].Count==1);
 assert(ledger.SwitchPersonal(11,*a,0,true,ledger.HomeStockVersion()));
 assert(!ledger.SharedContainer(*a,22)&&ledger.SharedContainer(*a,11)->Items.empty());
 assert(ledger.CommitShared(11,*a,clay,"",-1,1,1)&&ledger.Ack("11",2));
 CampaignJournal::Journal reload;assert(reload.Open(root/"journal",17,"test",false));TradeLedger after(reload,17);
 assert(S::InRoom(reload,*a,room)&&!S::InRoom(reload,*a,basement)&&after.SharedContainer(*a,11)->Items[0].Count==1);
 assert(HomeRegistry::Register(reload,22,basement));assert(!S::CanOpen(reload,*a,room)&&!S::Route(reload,*a));
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'CityHomeClient::EstateStorageCandidate(plot->EstateQuest,object)' in shared_trade_client
assert 'RoomHoldingChests",object' in city_vm and 'Room01RemodelDisableList",object' in city_vm
assert 'vm->ForEachBoundObject(handle,&probe)' in city_vm
assert 'NativeTrade::EstateInteriorContainer(pObject)' in (code/'client/Services/Generic/ObjectService.cpp').read_text()
print('PASS native estate admission and existing shared ledger binding (actual game VM not executed)',flush=True)


run('atomic Hearthfire session: complete commit, partial journal, retry, conflict, concurrent credit and restart',headers+r'''
#include <HomeLumber.h>
#include <filesystem>
namespace L=HomeLumber;namespace C=HomeCityPurchase;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-atomic-build";
 std::filesystem::remove_all(root);
 CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& p=C::Plots[0];assert(C::Publish(j,{p.Cell,0,5000,11,C::Action::Reserve}));
 auto owned=C::Read(j,p.Cell);assert(owned&&C::Publish(j,{p.Cell,owned->Revision,5000,11,C::Action::Confirm}));
 const auto base=L::Read(j);assert(base&&base->Count==20);
 L::Exterior one{11,99,p.EstateQuest,0x100,0,0x200};
 L::Exterior two{11,99,p.EstateQuest,0x101,1,0x201};
 L::Construction c{11,99,base->Revision,1,-7,{one,two}};
 auto decoded=L::DecodeConstruction(c.Encode());assert(c.Valid()&&decoded&&decoded->Encode()==c.Encode());
 auto bad=c;bad.Builds.clear();assert(!L::PublishConstruction(j,bad));
 bad=c;bad.Builds[1].Marker=one.Marker;assert(!L::PublishConstruction(j,bad));
 // Fragments persisted before a crash are not a debit or a build.
 auto head=j.Current();auto bytes=c.Encode();
 assert(j.Append(head,{L::ConstructionPart(head.Revision+1,0),"home-construction-part-v1",bytes})==CampaignJournal::Result::Committed);
 auto state=L::Read(j);assert(state&&state->Count==20&&state->ExteriorBuilds.empty());
 CampaignJournal::Journal resumed;assert(resumed.Open(root,17,"test",false));
 assert(L::Publish(resumed,{22,1,5,0})); // peer bought logs while menu was open
 assert(L::PublishConstruction(resumed,c));state=L::Read(resumed);
 assert(state&&state->Count==18&&state->ExteriorBuilds.size()==2&&state->Has({11,1,-7,99}));
 const auto committed=resumed.Current();assert(L::PublishConstruction(resumed,c)&&resumed.Current()==committed);
 bad=c;bad.Delta=-8;assert(!L::PublishConstruction(resumed,bad));
 bad=c;bad.Lease=100;for(auto& build:bad.Builds)build.Lease=100;
 assert(!L::PublishConstruction(resumed,bad)); // old base cannot admit a second batch
 CampaignJournal::Journal reload;assert(reload.Open(root,17,"test",false));
 state=L::Read(reload);assert(state&&state->Count==18&&state->ExteriorBuilds.size()==2&&
    state->ConstructionReceipts.at(c.Id())==HomeSnapshot::Digest(c.Encode()));
 L::Exterior third{22,100,p.EstateQuest,0x102,2,0x202};
 L::Construction zero{22,100,state->Revision,0,0,{third}};
 assert(L::PublishConstruction(reload,zero));state=L::Read(reload);
 assert(state&&state->Count==18&&state->ExteriorBuilds.size()==3&&state->Next(22)==2);
 // A real multi-part commit retains the full order, including zero-log furniture.
 L::Construction many{22,101,state->Revision,2,-1,{}};
 for(uint32_t n=3;n<100;++n)
    many.Builds.push_back({22,101,p.EstateQuest,0x100+n,n,0x200+n});
 assert(many.Encode().size()>HomeSnapshot::PartBytes&&L::PublishConstruction(reload,many));
 state=L::Read(reload);assert(state&&state->Count==17&&state->ExteriorBuilds.size()==100);
 CampaignJournal::Journal again;assert(again.Open(root,17,"test",false));
 state=L::Read(again);assert(state&&state->Count==17&&state->ExteriorBuilds.back()==many.Builds.back());
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
assert 'if(c->Delta<0)return; // construction debits require the atomic batch' in (code/'server/Services/PartyHome.cpp').read_text()
assert 'if(e.AccessOp==HomeLumber::ExteriorOperation)return;' in (code/'server/Services/PartyHome.cpp').read_text()
assert 'stock->ConstructionReceipts.find(c.Id())' in city_client
assert 'workbench.Interrupted=true;workbench.Closing=true;' in city_client
print('PASS atomic construction journal and interrupted-session protection (native completion still requires game test)',flush=True)


run('personal construction materials: canonical atomic receipts, author scope, legacy and restart',headers+r'''
#include <HomeLumber.h>
#include <filesystem>
namespace L=HomeLumber;namespace C=HomeCityPurchase;
int main(){
 auto root=std::filesystem::temp_directory_path()/"stm-native-craft-materials";std::filesystem::remove_all(root);
 CampaignJournal::Journal j;assert(j.Open(root,17,"test",true));
 const auto& p=C::Plots[0];assert(C::Publish(j,{p.Cell,0,5000,11,C::Action::Reserve}));
 auto owned=C::Read(j,p.Cell);assert(owned&&C::Publish(j,{p.Cell,owned->Revision,5000,11,C::Action::Confirm}));
 auto base=L::Read(j);assert(base&&base->Count==20);
 L::Exterior one{11,99,p.EstateQuest,0x100,0,0x200};
 L::Construction old{11,99,base->Revision,1,-1,{one}};
 assert(L::PublishConstruction(j,old));
 base=L::Read(j);assert(base&&base->Count==19&&base->PersonalCount(11)==0);
 L::Exterior two{11,100,p.EstateQuest,0x101,1,0x201};
 L::Construction paid{11,100,base->Revision,2,-2,{two}};
 paid.Materials=std::vector<HomeSnapshot::Item>{{{"example.esp",2},7,{}},{{"skyrim.esm",4},3,{}}};
 const auto decoded=L::DecodeConstruction(paid.Encode());
 assert(decoded&&decoded->Materials&&decoded->Materials->size()==2&&decoded->Encode()==paid.Encode());
 auto bad=paid;bad.Materials->push_back(bad.Materials->front());
 assert(!bad.Valid()&&!L::PublishConstruction(j,bad));
 bad=paid;bad.Materials=std::vector<HomeSnapshot::Item>{{{"hearthfires.esm",C::Logs},1,{}}};
 assert(!bad.Valid()&&!L::PublishConstruction(j,bad));
 bad=paid;bad.Materials->front().Count=0;assert(!bad.Valid());
 assert(L::PublishConstruction(j,paid));
 const auto head=j.Current();assert(L::PublishConstruction(j,paid)&&j.Current()==head);
 bad=paid;bad.Materials->front().Count=8;assert(!L::PublishConstruction(j,bad));
 base=L::Read(j);assert(base&&base->Count==17&&base->PersonalCount(11)==1&&base->PersonalCount(22)==0);
 assert(base->PersonalReceipts.at(11)[0].Id==paid.Id());
 L::Exterior three{22,101,p.EstateQuest,0x102,2,0x202};
 L::Construction free{22,101,base->Revision,0,0,{three}};
 free.Materials.emplace();assert(L::PublishConstruction(j,free));
 L::Exterior four{11,102,p.EstateQuest,0x103,3,0x203};
 base=L::Read(j);L::Construction next{11,102,base->Revision,0,0,{four}};next.Materials=paid.Materials;
 // Unfinished multipart publication must not create personal debts.
 const auto partial=j.Current();assert(j.Append(partial,{L::ConstructionPart(partial.Revision+1,0),
    "home-construction-part-v1",next.Encode()})==CampaignJournal::Result::Committed);
 base=L::Read(j);assert(base&&base->PersonalCount(11)==1&&base->PersonalCount(22)==1);
 assert(L::PublishConstruction(j,next));
 CampaignJournal::Journal restarted;assert(restarted.Open(root,17,"test",false));
 base=L::Read(restarted);
 assert(base&&base->Count==17&&base->ExteriorBuilds.size()==4&&base->PersonalCount(11)==2&&base->PersonalCount(22)==1);
 assert(base->PersonalReceipts.at(22)[0].Items.empty());
 assert(base->PersonalReceipts.at(11)[0].Items[0].Count==7&&base->PersonalReceipts.at(11)[1].Id==next.Id());
 std::filesystem::remove_all(root);
}
''',['-I'+str(code/'common'),str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])

material_replay=extract('client/Services/Generic/PartyTrade.cpp',
    'Workbench::MaterialRecovery RecoverCraftMaterials(', '\n}\n')+'\n}\n'
run('actual personal material recovery preflights all stacks before any mutation',headers+r'''
#include <HomeLumber.h>
#include <atomic>
namespace Workbench {enum class MaterialRecovery{Waiting,Applied,Failed};}
enum class ITEM_REMOVE_REASON{kRemove};
struct TESBoundObject{uint32_t formID;};
TESBoundObject a{2},b{4};
using LocalItem=std::pair<uint32_t,std::string>;
std::map<LocalItem,int64_t> backpack;
uint32_t failForm{};
int mutations{};
struct PlayerCharacter {
 static PlayerCharacter* Get(){static PlayerCharacter p;return &p;}
 bool IsDead(){return false;}void* GetNiNode(){return this;}
 int64_t GetItemCountInInventory(TESBoundObject* f){int64_t sum=0;for(auto& [key,n]:backpack)if(key.first==f->formID)sum+=n;return sum;}
 void RemoveItem(TESBoundObject* f,int32_t count,ITEM_REMOVE_REASON,void*,void*){
   ++mutations;if(f->formID!=failForm)backpack[{f->formID,{}}]-=count;
 }
};
struct World{static bool Exists(){return true;}static World& Get(){static World w;return w;}bool IsLoadingSave(){return false;}};
namespace CampaignAccess{bool GameReady(){return true;}}
std::atomic_uint32_t nativeToken{};uint32_t session{};
TESBoundObject* ResolvePropertyForm(const TradeProperties::FormKey& key){return key.Local==2?&a:key.Local==4?&b:nullptr;}
template<class T>T* Cast(TESBoundObject* f){return static_cast<T*>(f);}
std::optional<int64_t> ReceiptCount(World&,PlayerCharacter&,const LocalItem& key,bool){return backpack[key];}
bool ChangeVariant(PlayerCharacter&,const LocalItem& key,int count){++mutations;backpack[key]+=count;return true;}
'''+material_replay+r'''
int main(){
 using R=Workbench::MaterialRecovery;
 const LocalItem first{2,{}},second{4,{}};
 const std::vector<HomeSnapshot::Item> rows{{{"example.esp",2},7,{}},{{"skyrim.esm",4},3,{}}};
 backpack[first]=9;backpack[second]=2;
 assert(RecoverCraftMaterials(rows)==R::Waiting&&mutations==0&&backpack[first]==9);
 backpack[second]=3;
 assert(RecoverCraftMaterials(rows)==R::Applied&&mutations==2&&backpack[first]==2&&backpack[second]==0);
 assert(RecoverCraftMaterials(rows)==R::Waiting&&mutations==2);
 backpack[first]=9;backpack[second]=3;failForm=4;
 assert(RecoverCraftMaterials(rows)==R::Failed&&mutations==4&&backpack[first]==2&&backpack[second]==3);
 assert(RecoverCraftMaterials({})==R::Applied);
}
''',['-I'+str(code/'common')])
assert 'WritePersonalMaterialCursor(world,index,index+1)' in city_client
assert 'RecoverMaterials(receipt.Items)' in city_client
assert 'stock->PersonalCount(exterior.Character)' in city_client
assert 'InNativeConstructionCraft()' in shared_trade_client
assert 'c&&c->Materials&&c->Character==character' in (code/'server/Services/PartyHome.cpp').read_text()
print('PASS construction material journal and exact debit preflight; actual game craft observer requires runtime validation',flush=True)


# Compile the production ESS cursor writer, not a string-only assertion:
# a chained temporary call can be parsed as a declaration by C++.
material_cursor_write=extract('client/Services/Generic/PartyHome.cpp',
    'bool WritePersonalMaterialCursor(World& world,uint32_t expected,uint32_t next)\n{', '\n}\n')+'\n}\n'
run('actual personal material cursor writer requires sequential verified ESS update',headers+r'''
namespace HomeLumber {constexpr uint32_t MaxPersonalCursor=16777214u;}
struct TESGlobal {float f{};} global;
bool haveField=true,haveSetter=true,mutate=true;
int calls{};
TESGlobal* PersonalMaterialGlobal(){return haveField?&global:nullptr;}
std::optional<uint32_t> PersonalMaterialCursor(){
 if(!haveField)return {};
 return static_cast<uint32_t>(global.f);
}
struct PapyrusService{
 const void* Get(const char*,const char*){return haveSetter?this:nullptr;}
};
struct World{
 struct Context{PapyrusService service;template<class T>T& at(){return service;}} context;
 Context& ctx(){return context;}
};
template<class R,class O,class V>struct PapyrusFunction{
 explicit PapyrusFunction(const void* ptr){assert(ptr);}
 R operator()(O* object,V value){++calls;if(mutate)object->f=value;}
};
'''+material_cursor_write+r'''
int main(){
 World world;
 assert(!WritePersonalMaterialCursor(world,1,2)&&calls==0);
 assert(!WritePersonalMaterialCursor(world,0,2)&&calls==0);
 haveSetter=false;
 assert(!WritePersonalMaterialCursor(world,0,1)&&calls==0);
 haveSetter=true;haveField=false;
 assert(!WritePersonalMaterialCursor(world,0,1)&&calls==0);
 haveField=true;
 assert(WritePersonalMaterialCursor(world,0,1)&&global.f==1&&calls==1);
 assert(!WritePersonalMaterialCursor(world,0,1)&&calls==1);
 mutate=false;
 assert(!WritePersonalMaterialCursor(world,1,2)&&global.f==1&&calls==2);
 mutate=true;global.f=float(HomeLumber::MaxPersonalCursor);
 assert(!WritePersonalMaterialCursor(world,HomeLumber::MaxPersonalCursor,HomeLumber::MaxPersonalCursor+1)&&calls==2);
}
''')


object_delta=extract('server/Services/InventoryService.cpp',
    'int32_t BoundObjectInventoryDelta(', '\n}\n')+'\n}\n'
run('ordinary container debit relays only server-accepted quantity',headers+r'''
namespace TiltedPhoques {
struct Buffer { struct Reader; struct Writer; };
using String=std::string;
template<class T> using Vector=std::vector<T>;
}
#include <Structs/Inventory.h>
'''+game_id+inventory+object_delta+r'''
int main(){
 Inventory inv;
 Inventory::Entry plain;plain.BaseId={0,10};plain.Count=2;
 auto special=plain;special.ExtraHealth=1.5f;special.Count=7;
 inv.Entries={plain,special};
 auto debit=plain;debit.Count=-3;
 auto applied=debit;
 applied.Count=BoundObjectInventoryDelta(inv,debit);
 assert(applied.Count==-2);
 inv.AddOrRemoveEntry(applied);
 assert(inv.Entries.size()==1&&inv.Entries.front().CanBeMerged(special)&&inv.Entries.front().Count==7);
 assert(BoundObjectInventoryDelta(inv,debit)==0);
 auto deposit=plain;deposit.Count=4;
 assert(BoundObjectInventoryDelta(inv,deposit)==4);
 inv.AddOrRemoveEntry(deposit);
 debit.Count=-1;assert(BoundObjectInventoryDelta(inv,debit)==-1);
 debit.Count=INT32_MIN;assert(BoundObjectInventoryDelta(inv,debit)==0);
 debit.Count=0;assert(BoundObjectInventoryDelta(inv,debit)==0);
 plain.Count=INT32_MAX;inv.Entries={plain,plain,special};
 debit.Count=-INT32_MAX;assert(BoundObjectInventoryDelta(inv,debit)==-INT32_MAX);
}
''',['-I'+str(code/'encoding')])
object_server=(code/'server/Services/InventoryService.cpp').read_text()
assert 'if(!pOwnerComponent&&m_world.try_get<ObjectComponent>(*it))' in object_server
assert 'inventoryComponent.Content.AddOrRemoveEntry(appliedItem);' in object_server
assert 'notify.Item = appliedItem;' in object_server


drop_hook=extract('client/Games/Skyrim/Actor.cpp','void* TP_MAKE_THISCALL(HookDropObject,','uint32_t Actor::DropOrPickUpObject(')
run('local native drop relays only actual removal and native reference',headers+r'''
#define TP_MAKE_THISCALL(name,cls,...) name(cls* apThis, __VA_ARGS__)
struct TESBoundObject{uint32_t formID=10;};
struct TESObjectREFR{};
struct ExtraDataList{};
struct NiPoint3{};
template<class T> struct BSPointerHandle{struct {uint32_t iBits{};} handle;};
struct Inventory{struct Entry{uint32_t BaseId{};int32_t Count{};};};
struct Actor{uint32_t formID=20;int64_t count=10;int actual=0,calls=0;uint32_t dropRef=0;
 int64_t GetItemCountInInventory(TESBoundObject*){return count;}
 void GetItemFromExtraData(Inventory::Entry&,ExtraDataList*){}};
struct PlayerCharacter:Actor{static PlayerCharacter* Get(){static PlayerCharacter p;return &p;}};
namespace HomeActorProtection{bool Resident(Actor*){return false;}}
namespace HomePlacementClient{bool block=false;bool InterceptDrop(Actor*,TESBoundObject*,ExtraDataList*,int32_t,NiPoint3*,NiPoint3*){return block;}}
struct ScopedInventoryOverride{inline static int depth=0;ScopedInventoryOverride(){++depth;}~ScopedInventoryOverride(){--depth;}
 static bool IsOverriden(){return depth!=0;}};
struct ModSystem{void GetServerModId(uint32_t id,uint32_t& out){out=id;}};
struct World{static World& Get(){static World w;return w;}ModSystem mods;ModSystem& GetModSystem(){return mods;}};
struct InventoryChangeEvent{uint32_t id;Inventory::Entry Item;bool Drop;uint64_t DropToken{};};
// The real ObserveLocal implementation is exercised by check_live_drop.py.
namespace LiveDropClient{
struct Observation{int32_t Count{};uint64_t Token{};bool Drop{};};
Observation ObserveLocal(uint32_t handle,uint32_t,int32_t requested,int64_t debit){
 if(debit<=0||debit>requested)return {};
 return {static_cast<int32_t>(debit),handle?1000+static_cast<uint64_t>(debit):0,handle!=0};
}}
std::vector<InventoryChangeEvent> sent;
void QuestRewardInventoryTouched(Actor*,uint32_t){}
void QueueActorInventoryChange(InventoryChangeEvent e){sent.push_back(e);}
void* RealDropObject(Actor* a,void* out,TESBoundObject*,ExtraDataList*,int32_t,NiPoint3*,NiPoint3*){
 assert(ScopedInventoryOverride::IsOverriden());++a->calls;a->count-=a->actual;
 static_cast<BSPointerHandle<TESObjectREFR>*>(out)->handle.iBits=a->dropRef;return out;}
namespace TiltedPhoques{template<class F,class... A>auto ThisCall(F f,A... a){return f(a...);}}
'''+drop_hook+r'''
int main(){
 auto* p=PlayerCharacter::Get();TESBoundObject item;BSPointerHandle<TESObjectREFR> out{};
 auto drop=[&](int n){return HookDropObject(p,&out,&item,nullptr,n,nullptr,nullptr);};
 assert(drop(3)==&out&&sent.empty());
 p->actual=2;p->dropRef=12;drop(3);
 assert(sent.size()==1&&sent.back().Item.Count==-2&&sent.back().Drop&&sent.back().DropToken==1002);
 p->actual=1;p->dropRef=0;drop(1);
 assert(sent.size()==2&&sent.back().Item.Count==-1&&!sent.back().Drop);
 {ScopedInventoryOverride guard;drop(1);}
 assert(sent.size()==2&&p->calls==4);
 HomePlacementClient::block=true;out.handle.iBits=10;drop(1);
 assert(p->calls==4&&!out.handle.iBits&&sent.size()==2);
 HomePlacementClient::block=false;
 assert(!HookDropObject(p,nullptr,&item,nullptr,1,nullptr,nullptr));
 assert(HookDropObject(p,&out,nullptr,nullptr,1,nullptr,nullptr)==&out);
 drop(INT32_MIN);drop(0);assert(p->calls==4&&sent.size()==2);
 Actor npc;npc.actual=1;npc.dropRef=10;
 HookDropObject(&npc,&out,&item,nullptr,1,nullptr,nullptr);
 assert(sent.size()==3&&sent.back().Item.Count==-1&&sent.back().Drop);
}
''')

apply_inventory=extract('client/Games/Skyrim/TESObjectREFR.cpp','void TESObjectREFR::AddOrRemoveItem(','void TESObjectREFR::UpdateItemList(')
run('native inventory application never equips a non-actor or negates INT32_MIN',headers+r'''
struct Inventory{struct Entry{
 struct Id{uint32_t ModId{},BaseId{10};} BaseId;int32_t Count{};
 bool Worn{},Left{},IsQuestItem{};};};
struct TESForm{virtual ~TESForm()=default;uint32_t formID=10;static TESForm* GetById(uint32_t);};
struct TESBoundObject:TESForm{} item;
TESForm* TESForm::GetById(uint32_t id){return id==10?&item:nullptr;}
template<class T,class U>T* Cast(U* f){return dynamic_cast<T*>(f);}
enum class ExtraDataType{Worn,WornLeft};
struct ExtraDataList{bool right{},left{};bool Contains(ExtraDataType t){return t==ExtraDataType::Worn?right:left;}};
enum class ITEM_REMOVE_REASON{kRemove};
struct TESObjectREFR:TESForm{
 int added{},removed{},updates{},extraCalls{};ExtraDataList extra;
 void AddOrRemoveItem(const Inventory::Entry&,bool=false) noexcept;
 ExtraDataList* GetExtraDataFromItem(const Inventory::Entry& e){++extraCalls;extra={e.Worn,e.Left};return &extra;}
 void AddObjectToContainer(TESBoundObject*,ExtraDataList*,int32_t n,TESObjectREFR*){added+=n;}
 void RemoveItem(TESBoundObject*,int32_t n,ITEM_REMOVE_REASON,ExtraDataList*,TESObjectREFR*){removed+=n;}
 bool IsItemInInventory(uint32_t){return false;}
 void UpdateItemList(TESForm*){++updates;}
};
struct Actor:TESObjectREFR{struct Extension{bool remote{};bool IsRemotePlayer(){return remote;}} extension;Extension* GetExtension(){return &extension;}};
struct PlayerCharacter:Actor{static PlayerCharacter* Get(){static PlayerCharacter p;return &p;}};
struct EquipManager{int calls=0,slot=0;static EquipManager* Get(){static EquipManager m;return &m;}
 void Equip(Actor* a,TESBoundObject*,void*,int32_t,int s,bool,bool,bool,bool){assert(a);++calls;slot=s;}};
struct DefaultObjectManager{int rightEquipSlot=1,leftEquipSlot=2;static DefaultObjectManager& Get(){static DefaultObjectManager d;return d;}};
struct ModSystem{uint32_t GetGameId(Inventory::Entry::Id id){return id.BaseId;}};
struct World{static World& Get(){static World w;return w;}ModSystem mods;ModSystem& GetModSystem(){return mods;}};
namespace CampaignReplication{struct Link{enum class Mode{Ready,Disabled,Failed};};}
namespace CampaignAccess{auto mode=CampaignReplication::Link::Mode::Ready;auto Mode(){return mode;}}
namespace spdlog{template<class... A>void warn(A...){}template<class... A>void debug(A...){}}
'''+apply_inventory+r'''
int main(){
 TESObjectREFR container;Actor actor;Inventory::Entry e;e.Count=1;e.Worn=true;
 container.AddOrRemoveItem(e);
 assert(container.added==1&&container.updates==1&&EquipManager::Get()->calls==0);
 actor.AddOrRemoveItem(e);
 assert(actor.added==1&&EquipManager::Get()->calls==1&&EquipManager::Get()->slot==1);
 e.Worn=false;e.Left=true;actor.AddOrRemoveItem(e);
 assert(EquipManager::Get()->calls==2&&EquipManager::Get()->slot==2);
 e.Count=INT32_MIN;container.AddOrRemoveItem(e);
 e.Count=0;container.AddOrRemoveItem(e);
 assert(container.extraCalls==1&&container.updates==1&&!container.removed);
 e.Count=-1;container.AddOrRemoveItem(e);assert(container.removed==1&&container.updates==2);
 actor.extension.remote=true;e.Count=1;e.Left=false;e.IsQuestItem=true;
 auto* player=PlayerCharacter::Get();
 const auto before=player->added;
 actor.AddOrRemoveItem(e);assert(player->added==before);
 CampaignAccess::mode=CampaignReplication::Link::Mode::Failed;
 actor.AddOrRemoveItem(e);assert(player->added==before);
 CampaignAccess::mode=CampaignReplication::Link::Mode::Disabled;
 actor.AddOrRemoveItem(e);assert(player->added==before+1);
}
''')


# Compile the production live-event decision beside the existing STR run transition.
live=extract('server/Services/QuestService.cpp','bool ObserveLiveOnlyStage(', '\n}\n\nstatic QuestPickupPermit::TurnInLeases')
run('fresh one-shot and bound repeat stages without campaign history preserve barriers and deduplication',headers+'''
#include <map>
#include <set>
#include <QuestRunMember.h>
struct NotifyQuestUpdate{enum {StageUpdate,Started,Stopped};uint16_t Stage{};uint8_t Status{};std::string Targets{};
    enum class DeliveryKind{History,Live,LiveWithoutHistory,LocalOnly};DeliveryKind Delivery=DeliveryKind::History;
    std::vector<uint16_t> RequiredLocalStages;};
struct RequestQuestUpdate{enum {StageUpdate,Started,Stopped,LocalStageReached};uint16_t Stage{};uint8_t Status{};std::string Targets{};bool BindInstance{},CompletedRunOnce{},PhysicalStage{},UnconfirmedStage{};uint32_t ExpectedRun{},Instance{};};
struct QuestRun{
    unsigned Generation{1};std::set<uint16_t> Stages;std::vector<uint16_t> OrderedStages;
    bool Stopped=false,Started=false,CompletedRunOnce=false;std::string Targets;
    std::map<uint64_t,std::map<uint32_t,uint32_t>> Members;
    std::set<uint16_t> LiveLocalStages;
};
bool ValidQuestTargets(std::string_view value){return value.empty()||value=="2:r:616263.1;"||value=="2:r:616263.2;";}
'''+server+live+'''
int main(){
    QuestRun r;
    const std::set<uint64_t> pair{101,202};
    using D=NotifyQuestUpdate::DeliveryKind;
    D delivery=D::History;
    uint16_t deliveredStage{};
    std::vector<uint16_t> required;
    auto event=[&](uint16_t stage,uint8_t status,uint64_t who,bool physical=false,bool unconfirmed=false){
        RequestQuestUpdate m{};m.Stage=stage;m.Status=status;m.PhysicalStage=physical;m.UnconfirmedStage=unconfirmed;
        NotifyQuestUpdate n{stage,status};
        const auto send=ObserveLiveOnlyStage(r,m,n,who,pair);delivery=n.Delivery;deliveredStage=n.Stage;required=n.RequiredLocalStages;return send;
    };
    assert(event(100,RequestQuestUpdate::Started,101)&&r.Started&&delivery==D::LiveWithoutHistory&&deliveredStage==0);
    assert(!event(0,RequestQuestUpdate::Started,202));
    assert(event(10,RequestQuestUpdate::StageUpdate,101)&&delivery==D::LiveWithoutHistory&&required.empty());
    assert(!event(10,RequestQuestUpdate::StageUpdate,202));
    assert(event(20,RequestQuestUpdate::StageUpdate,101,true)&&delivery==D::LocalOnly);
    assert(event(30,RequestQuestUpdate::StageUpdate,101)&&delivery==D::LiveWithoutHistory);
    assert((required==std::vector<uint16_t>{20}));
    assert(!event(20,RequestQuestUpdate::StageUpdate,202));
    assert(!event(30,RequestQuestUpdate::StageUpdate,202));
    assert(event(40,RequestQuestUpdate::StageUpdate,101,false,true)&&delivery==D::LocalOnly);
    assert(event(50,RequestQuestUpdate::StageUpdate,202)&&delivery==D::LiveWithoutHistory);
    assert((required==std::vector<uint16_t>{20,40}));
    assert(!event(40,RequestQuestUpdate::StageUpdate,202,false,true));
    assert(!event(50,RequestQuestUpdate::StageUpdate,101));
    assert(!event(60,RequestQuestUpdate::StageUpdate,303));
    // A readable prefix can already carry prerequisites; merge without duplicates.
    QuestRun merged=r;
    RequestQuestUpdate tail{};tail.Stage=60;tail.Status=RequestQuestUpdate::StageUpdate;
    NotifyQuestUpdate prior{60,RequestQuestUpdate::StageUpdate};prior.RequiredLocalStages={5,20};
    assert(ObserveLiveOnlyStage(merged,tail,prior,101,pair));
    assert((prior.RequiredLocalStages==std::vector<uint16_t>{5,20,40}));
    QuestRun bounded=r;
    NotifyQuestUpdate full{60,RequestQuestUpdate::StageUpdate};full.RequiredLocalStages.assign(255,5);
    assert(!ObserveLiveOnlyStage(bounded,tail,full,101,pair)&&!bounded.Stages.contains(60));
    RequestQuestUpdate scoped{};scoped.Stage=60;scoped.BindInstance=true;
    NotifyQuestUpdate n{60,0};
    assert(!ObserveLiveOnlyStage(r,scoped,n,101,pair));
    assert(!event(50,RequestQuestUpdate::Stopped,101));
    assert(!event(60,RequestQuestUpdate::StageUpdate,202));
    QuestRun repeat,other;
    auto bound=[&](QuestRun& run,uint64_t who,uint32_t instance,uint16_t stage,uint8_t status,
        std::string targets="2:r:616263.1;",bool physical=false,uint32_t expected=0){
        RequestQuestUpdate m{};m.BindInstance=true;m.Instance=instance;m.Stage=stage;m.Status=status;
        m.Targets=targets;m.PhysicalStage=physical;m.ExpectedRun=expected;
        NotifyQuestUpdate n{stage,status,targets};
        const auto send=ObserveLiveOnlyStage(run,m,n,who,pair);required=n.RequiredLocalStages;return send;
    };
    using R=RequestQuestUpdate;
    assert(!bound(repeat,101,17,10,R::StageUpdate)&&repeat.Stages.empty());
    assert(!bound(repeat,101,17,0,R::Started)&&repeat.Started);
    assert(!bound(repeat,101,17,10,R::StageUpdate)&&repeat.Stages.contains(10));
    assert(!bound(other,202,83,0,R::Started,"2:r:616263.2;")&&other.Started);
    assert(!bound(repeat,202,83,0,R::Started,"2:r:616263.2;"));
    assert(!QuestRunMember::Instance(repeat.Members,202,1));
    assert(!bound(repeat,202,84,0,R::Started)&&QuestRunMember::Bound(repeat.Members,202,1,84));
    assert(bound(repeat,101,17,20,R::StageUpdate)&&required==std::vector<uint16_t>{10});
    assert(!bound(repeat,202,83,30,R::StageUpdate)&&!repeat.Stages.contains(30));
    assert(!bound(repeat,202,84,20,R::StageUpdate));
    assert(bound(repeat,202,84,30,R::StageUpdate,"2:r:616263.1;",true));
    assert(!bound(repeat,101,17,30,R::Stopped)&&repeat.Stopped);
    assert(!bound(repeat,101,17,0,R::Started)&&repeat.Stopped);
    assert(!bound(repeat,101,18,0,R::Started)&&repeat.Generation==2&&!repeat.Stopped);
    assert(repeat.LiveLocalStages.empty()&&repeat.Stages.empty());
    assert(!bound(repeat,202,84,0,R::Started)&&!QuestRunMember::Instance(repeat.Members,202,2));
    assert(!bound(repeat,202,85,0,R::Started)&&QuestRunMember::Bound(repeat.Members,202,2,85));
    assert(!bound(repeat,202,85,40,R::StageUpdate,"2:r:616263.1;",false,1));
    assert(bound(repeat,202,85,40,R::StageUpdate)&&required.empty());
    assert(other.Generation==1&&!other.Stopped&&other.Stages.empty());
}
''', ['-I'+str(code/'common')])
assert 'NotifyQuestUpdate::DeliveryKind::LocalOnly:NotifyQuestUpdate::DeliveryKind::LiveWithoutHistory;' in physical_server
assert 'notify.Delivery=NotifyQuestUpdate::DeliveryKind::Live;' in physical_server
print('PASS live quest delivery is separate from historical offers; actual script-free receiver and local barrier guards',flush=True)


# Compile the production direct permit and observed inventory result. The
# native quest run reader is substituted; campaign journal and claims are real.
quest_server='server/Services/QuestService.cpp'
direct_claim=(extract(quest_server,'bool CanRecordQuestPickup(', '// A player who has independently accepted')
    +extract(quest_server,'static QuestPickupPermit::TurnInLeases sharedTurnIns;', 'void ApplyUniqueRewardCommand(')
    +extract(quest_server,'bool CampaignAccess::RecordQuestItemChange(', 'QuestService::QuestService('))
run('direct quest permits and real inventory evidence without a history flush',headers+'''
#include <QuestPickupPermit.h>
#include <CampaignReplication.h>
#include <fstream>
#include <filesystem>
#include <thread>
struct GameId {uint32_t Value{};explicit operator bool()const{return Value!=0;}uint32_t LogFormat()const{return Value;}};
struct QuestRun {uint32_t Generation=1;bool Stopped{},CompletedRunOnce{},Started=true;std::vector<uint16_t> OrderedStages;};
bool RestoreQuestRun(const CampaignJournal::Journal& j,const std::string&,QuestRun& r){assert(j.Ready());r=QuestRun{};return true;}
struct ModsComponent {
 std::map<std::string,int> standard{{"Skyrim.esm",1}},lite;
 const auto& GetStandardMods()const{return standard;}
 const auto& GetLiteMods()const{return lite;}
};
struct Player{uint32_t Id;uint64_t Character;uint32_t GetId()const{return Id;}};
struct World{
 ModsComponent mods;std::set<uint32_t> members{1,2};
 World& ctx(){return *this;}template<class T> T& at(){return mods;}
 World& GetPartyService(){return *this;}
 World* GetPlayerParty(Player* p){return members.contains(p->Id)?this:nullptr;}
};
std::string QuestKey(World&,GameId id){return id?TradeProperties::FormKey{"skyrim.esm",id.Value}.Encode():std::string{};}
struct RequestInventoryChanges{
 GameId QuestId{},QuestRef{};uint32_t QuestAlias{};bool Drop{},QuestInitialEvidence{};
 struct Entry{GameId BaseId{};int32_t Count{};bool IsQuestItem{};} Item;
};
namespace CampaignAccess{
 CampaignReplication::Link link;
 auto& Authority(){return link;}uint64_t Character(const Player& p){return p.Character;}
 bool ReserveQuestPickup(World&,Player&,std::string_view,uint64_t) noexcept;
 bool RecordQuestItemChange(World&,Player&,const RequestInventoryChanges&,bool=true) noexcept;
}
namespace spdlog{template<class...T>void warn(T&&...){}template<class...T>void error(T&&...){}}
'''+direct_claim+'''
int main(){
 namespace C=CampaignAccess;namespace P=QuestPickupPermit;
 World w;Player a{1,101},b{2,202},outside{3,303};
 auto msg=[](uint32_t reference,uint32_t alias,int32_t count){
    RequestInventoryChanges m{};m.QuestId={0x123};m.QuestRef={reference};m.QuestAlias=alias;
    m.Item={{0x789},count,true};m.QuestInitialEvidence=count==1;return m;
 };
 auto key=[&](uint32_t reference,uint32_t alias){
    return P::Claim{QuestKey(w,{0x123}),QuestKey(w,{reference}),QuestKey(w,{0x789}),alias};
 };
 assert(C::link.OpenLiveOnly(42));
 auto c=key(0x456,3);auto m=msg(0x456,3,1);
 assert(!C::ReserveQuestPickup(w,outside,c.Encode(),1));
 assert(C::ReserveQuestPickup(w,a,c.Encode(),1));
 assert(!C::ReserveQuestPickup(w,b,c.Encode(),2));
 assert(!C::RecordQuestItemChange(w,b,m));
 assert(!C::RecordQuestItemChange(w,a,m,false)); // no replay into live facts
 assert(!liveQuestOriginals.Find(c));
 assert(C::RecordQuestItemChange(w,a,m));
 assert(C::RecordQuestItemChange(w,a,m)&&!C::ReserveQuestPickup(w,b,c.Encode(),3));
 assert(!C::ReserveQuestPickup(w,b,"turnin "+c.Encode(),4));
 assert(C::ReserveQuestPickup(w,a,"turnin "+c.Encode(),5));
 assert(!C::RecordQuestItemChange(w,b,msg(0x456,3,-1)));
 assert(C::RecordQuestItemChange(w,a,msg(0x456,3,-1)));
 assert(!C::ReserveQuestPickup(w,a,"turnin "+c.Encode(),6));
 assert(!C::ReserveQuestPickup(w,b,c.Encode(),7));
 // A surviving exact native holder may turn in an old item without a
 // journal acquisition; it is only a present-session claim.
 auto old=key(0x457,4);
 assert(C::ReserveQuestPickup(w,b,"turnin "+old.Encode(),8));
 assert(C::RecordQuestItemChange(w,b,msg(0x457,4,-1)));
 assert(!C::link.Journal.Ready());
 // Healthy history: stop disk publication, but continue the accepted live
 // permit and native observation. The durable head is never fabricated.
 namespace fs=std::filesystem;
 const auto root=fs::temp_directory_path()/("stm-direct-claim-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
 C::link=CampaignReplication::Link{};assert(C::link.OpenAutomatic(root,true,43,true));
 auto& journal=C::link.Journal;
 const auto genesis=journal.DurableCurrent();
 const auto blocked=root/"43"/"authority"/"43"/"2.tsv";
 {std::ofstream out(blocked);out<<"conflict";}
 assert(C::ReserveQuestPickup(w,a,c.Encode(),9));
 assert(C::RecordQuestItemChange(w,a,m));
 assert(journal.Current().Revision==1&&journal.DurableCurrent()==genesis);
 assert(!C::ReserveQuestPickup(w,b,c.Encode(),10));
 assert(C::ReserveQuestPickup(w,a,"turnin "+c.Encode(),11));
 assert(C::RecordQuestItemChange(w,a,msg(0x456,3,-1)));
 assert(journal.Current().Revision==2&&journal.DurableCurrent()==genesis);
 assert(!C::ReserveQuestPickup(w,a,"turnin "+c.Encode(),12));
 assert(!journal.FlushPending()&&journal.PendingStorageError());
 fs::remove(blocked);
 for(int i=0;i<80&&journal.DurableCurrent()!=journal.Current();++i)
     std::this_thread::sleep_for(std::chrono::milliseconds(25));
 assert(journal.FlushPending()&&journal.DurableCurrent()==journal.Current());
 assert(P::Acknowledged(journal.Operations(),{c,-1,false},101));
 C::link=CampaignReplication::Link{};
 fs::remove_all(root);
}
''',['-I'+str(code/'common'),'-pthread',str(code/'common/CampaignReplication.cpp'),
     str(code/'common/CampaignJournal.cpp'),str(code/'common/QuestJournalDisk.cpp')])
