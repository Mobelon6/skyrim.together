#include <set>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <vector>
#include <TiltedOnlinePCH.h>

#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/PartyLeftEvent.h>
#include <Events/UpdateEvent.h>
#include <Events/InventoryChangeEvent.h>

#include <Services/QuestService.h>
#include <Services/ImguiService.h>
#include <Services/OverlayService.h>
#include <Services/TransportService.h>

#include <OverlayApp.hpp>

#include <PlayerCharacter.h>
#include <Forms/TESQuest.h>
#include <Games/TES.h>
#include <Games/Overrides.h>
#include <Services/PapyrusService.h>
#include <map>
#include <string_view>
#include <Services/QuestRewardClient.h>
#include <Services/NativeHomePurchase.h>
#include <CityHouseBinding.h>
#include <QuestRecovery.h>
#include <StoryTravel.h>
#include <LumberSync.h>
#include <Components/BGSKeywordForm.h>
#include <Forms/BGSKeyword.h>
#include <Forms/TESBoundObject.h>
#include <ExtraData/ExtraCount.h>
#include <ExtraData/ExtraContainerChanges.h>
#include <Utils.h>
#include <mutex>
#include <atomic>
#include <tuple>
#include <chrono>
#include <cmath>

#include <Events/EventDispatcher.h>

#include <Messages/RequestQuestUpdate.h>
#include <Messages/NotifyQuestUpdate.h>

static TESQuest* FindQuestByNameId(const String& name)
{
    auto& questRegistry = ModManager::Get()->quests;
    auto it = std::find_if(questRegistry.begin(), questRegistry.end(), [name](auto* it) { return std::strcmp(it->idName.AsAscii(), name.c_str()); });

    return it != questRegistry.end() ? *it : nullptr;
}

// Read-only native alias layout used by the donor for Skyrim 1.6.1170.
// Do not fill or replace aliases to make an independently started quest match.
struct NativeQuestAlias
{
    virtual ~NativeQuestAlias() = default;
    virtual bool Load(void*) = 0;
    virtual void InitItem(TESForm*) = 0;
    virtual const BSFixedString& QType() const = 0;
    BSFixedString Name;
    TESQuest* Owner;
    uint32_t Id, Flags;
    uint16_t FillType, Pad22;
    uint32_t Pad24;
};
static_assert(offsetof(NativeQuestAlias, Id)==0x18);
static_assert(sizeof(NativeQuestAlias)==0x28);

static bool InPlayerJournal(uint32_t form)
{
    if (auto* player=PlayerCharacter::Get())
        for (const auto& entry:player->objectives)
            if (entry.instance && entry.instance->quest && entry.instance->quest->formID==form)
                return true;
    return false;
}

// An empty result is deliberately not a cross-player identity. Only
// nonempty, fully resolved native target tuples can pair repeatable runs.
static String CaptureRepeatTargets(World& world,TESQuest* quest)
{
    if (!quest || quest->IsStopped()) return {};
    const auto& aliases=quest->aliases;
    if (!aliases.data || aliases.length>aliases.capacity || aliases.length>128) return {};
    std::map<uint32_t,std::string> targets;
    bool hasRunTarget=false;
    for (auto* raw:aliases)
    {
        auto* alias=static_cast<NativeQuestAlias*>(raw);
        if (!alias || alias->Owner!=quest) return {};
        const auto* type=alias->QType().AsAscii();
        if (!type) return {};
        TESForm* form=nullptr;
        char kind{};
        bool assigned=false;
        if (std::string_view(type)=="Ref")
        {
            kind='r';
            // Even a forced-fill alias may have been cleared or changed
            // by the native quest. Read the actual assignment, not its
            // definition. An unresolved handle is not an empty alias.
            const auto* nullHandle=TESObjectREFR::GetNullHandle();
            if(!nullHandle)return {};
            const auto handle=quest->GetAliasedHandle(alias->Id);
            assigned=handle&&handle!=*nullHandle;
            if(assigned)form=TESObjectREFR::GetByHandle(handle);
        }
        else if (std::string_view(type)=="Loc")
        {
            kind='l';
            const auto method=world.ctx().at<PapyrusService>().Get("LocationAlias","GetLocation");
            auto* vm=GameVM::Get();
            if (!method || !vm || !vm->virtualMachine) return {};
            form=PapyrusFunction<TESForm*,NativeQuestAlias>(method)(alias);
            assigned=form!=nullptr;
        }
        else return {};
        if (!form)
        {
            if (!QuestRecovery::CanOmitAlias((alias->Flags&2u)!=0,assigned)) return {};
            continue;
        }
        if (kind=='r' && form->formID==0x14) continue;
        GameId id{};
        auto& mods=world.GetModSystem();
        if (form->formID>=0xff000000 || !mods.GetServerModId(form->formID,id) || !id ||
            id.ModId==0xffffffffu || mods.GetGameId(id)!=form->formID)
            return {};
        if (!targets.emplace(alias->Id,std::string(1,kind)+":"+std::to_string(id.LogFormat())).second)
            return {};
        // Fixed reference definitions alone cannot establish that two
        // independently started repeatable encounters share a run.
        hasRunTarget|=kind=='l'||alias->FillType!=1;
    }
    if(!hasRunTarget)return {};
    std::string result;
    for (const auto& [id,value]:targets)
    {
        result+=std::to_string(id)+":"+value+";";
        if (result.size()>2048) return {};
    }
    return result.c_str();
}

static bool IsNativeStageDefined(TESQuest* quest,uint16_t stage) noexcept
{
    for (auto* entry:quest->stages)
        if (entry&&entry->stageIndex==stage) return true;
    return false;
}

static bool IsRepeatQuest(const TESQuest* quest)
{
    return !(quest->flags & TESQuest::RunOnce);
}
bool QuestService::IsLocalPassageActivation(TESObjectREFR* ref) noexcept
{
    if (!ref||ref->IsTemporary()||ref->IsDeleted()) return false;
    auto* quest=Cast<TESQuest>(TESForm::GetById(QuestRecovery::Saarthal));
    if (!quest||quest->IsStopped()||(quest->flags&(TESQuest::Completed|TESQuest::Failed))) return false;
    const auto& aliases=quest->aliases;
    if (!aliases.data||aliases.length>aliases.capacity||aliases.length>128) return false;
    // The trigger and its required amulet are original native aliases.
    // The amulet must remain available for each player's local trigger,
    // not be removed by the peer's confirmed quest-original pickup.
    for (auto* raw:aliases)
    {
        const auto* alias=static_cast<NativeQuestAlias*>(raw);
        if (!alias||alias->Owner!=quest) continue;
        const auto* name=alias->Name.AsAscii();
        const auto* type=alias->QType().AsAscii();
        if (name&&type&&!_stricmp(type,"Ref")&&
            (!_stricmp(name,"MG02AmuletTriggerAlias")||!_stricmp(name,"MG02AmuletAlias"))&&
            quest->GetAliasedRef(alias->Id)==ref) return true;
    }
    return false;
}
static bool CanMirrorPassage(TESQuest* quest,uint16_t stage)
{
    const auto form=quest->formID;
    return QuestRecovery::CanMirrorPassage(form,stage,
        !QuestRecovery::RequiresLocalPassage(form,stage)||QuestService::SaarthalPassageOpen(quest));
}

// No speculative quest history and no numerical stage comparison. Use
// the actual native reached-stage set plus the existing resolved alias
// identity, with the single candidate omitted. A missing stage entry,
// unknown alias tuple or fragment-bearing stage cannot authorize recovery.
static bool ActiveRecoveryQuest(TESQuest* quest)
{
    return quest&&!quest->IsStopped()&&!IsRepeatQuest(quest)&&
        !(quest->flags&(TESQuest::Completed|TESQuest::Failed|TESQuest::AllowRepeatStages))&&
        !QuestService::IsNonSyncableQuest(quest)&&InPlayerJournal(quest->formID)&&
        !NativeHomePurchase::IsPlotQuest(quest->formID);
}
static String CaptureRecoveryPrefix(World& world,TESQuest* quest,uint16_t stage)
{
    if (!stage||!ActiveRecoveryQuest(quest)||StoryTravel::EarlyFallback(quest->formID,stage)||
        !CanMirrorPassage(quest,stage)) return {};
    const auto targets=CaptureRepeatTargets(world,quest);
    if (targets.empty()) return {}; // no trustworthy matching target identity
    std::set<uint16_t> reached;
    unsigned visited=0;
    bool found=false;
    for (auto* entry:quest->stages)
    {
        if (++visited>1024||!entry) return {};
        if (entry->stageIndex==stage)
        {
            if (found||quest->GetStageItemCount(stage)!=0) return {};
            found=true;
        }
        else if (quest->IsStageReached(entry->stageIndex))
            reached.insert(entry->stageIndex);
    }
    if (!found||reached.empty()) return {};
    // The local current stage must be one of the known predecessor states
    // (or the current reported result on the source).
    if (quest->currentStage!=stage&&!reached.count(quest->currentStage)) return {};
    std::string prefix;
    for (auto value:reached)
    {
        prefix+=std::to_string(value)+";";
        if (prefix.size()>QuestRecovery::MaxPrefix) return {};
    }
    prefix+="|";
    prefix+=targets.c_str();
    if (prefix.size()>QuestRecovery::MaxPrefix) return {};
    return prefix.c_str();
}

static void ReportNativeQuestState(World& world)
{
    auto* player=PlayerCharacter::Get();
    if (!player) return;
    std::set<uint32_t> visited;
    for (const auto& entry:player->objectives)
    {
        auto* quest=entry.instance?entry.instance->quest:nullptr;
        if (!quest||quest->IsStopped()||(quest->flags&(TESQuest::Completed|TESQuest::Failed))||
            QuestService::IsNonSyncableQuest(quest)||!visited.insert(quest->formID).second) continue;
        RequestQuestUpdate packet{};
        if (!world.GetModSystem().GetServerModId(quest->formID,packet.Id)||!packet.Id) continue;
        packet.Stage=quest->currentStage;
        packet.ClientQuestType=static_cast<uint8_t>(quest->type);
        packet.JournalQuest=true;
        if (IsRepeatQuest(quest))
        {
            // Re-register the actual loaded run, not a remote start or
            // stage replay. The existing server checks matching targets
            // and the receiver checks its own actual instance and aliases.
            packet.Targets=CaptureRepeatTargets(world,quest);
            // Register even when native aliases are not filled yet.
            // An empty tuple cannot pair the run.
            packet.Status=RequestQuestUpdate::Started;
            packet.Repeat=true;
            packet.Instance=quest->currentInstanceID;
        }
        else
        {
            if (!quest->IsStageReached(packet.Stage)) continue;
            packet.Targets=CaptureRecoveryPrefix(world,quest,packet.Stage);
            if (!QuestRecovery::ValidReport(packet.Stage,packet.Targets.c_str(),false,false,false)) continue;
            packet.Status=RequestQuestUpdate::QuestStateReport;
        }
        world.GetTransport().Send(packet);
    }
}

namespace
{
using RewardClock=std::chrono::steady_clock;
using StageKey=std::pair<uint32_t,uint16_t>;
using CopyKey=std::tuple<uint32_t,uint16_t,uint32_t>;
struct RewardCopy
{
    NativeRewardContext Context{};
    uint32_t Item{},ReportedToken{};
    uint64_t Version{},Generation{},WorldTicket{};
    RewardClock::time_point Deadline{};
};
struct RewardTicket
{
    uint32_t Token{},Source{};
    RewardClock::time_point Deadline{};
};
struct RewardDone {uint32_t Instance{};RewardClock::time_point Deadline{};};
std::map<CopyKey,RewardCopy> s_rewardCopies;
std::map<StageKey,RewardTicket> s_rewardTickets;
std::map<StageKey,RewardDone> s_rewardDone;
std::mutex s_rewardMutex;
std::map<uint32_t,uint64_t> s_rewardVersions;
uint64_t s_nextRewardVersion{};
std::atomic<uint64_t> s_rewardGeneration{1};
std::atomic_bool s_rewardEnabled{};
thread_local unsigned s_rewardDepth{};
uint64_t s_rewardWorld{};
uint32_t s_rewardOwn{},s_rewardPeer{};
struct RewardPrompt
{
    uint32_t Token{},Peer{};
    CopyKey Copy{};
};
RewardPrompt s_rewardPrompt{};

bool HasRewardKeyword(TESForm* item)
{
    if (!item||item->IsTemporary()) return false;
    const auto* form=Cast<BGSKeywordForm>(item);
    if (!form) return false;
    // Keyword form IDs, not an item or quest catalog.
    for (auto id:{0xA8668u,0x917E8u,0xC27BDu})
        if (auto* keyword=Cast<BGSKeyword>(TESForm::GetById(id)); keyword&&form->Contains(keyword)) return true;
    return false;
}
bool CleanReward(PlayerCharacter& player,TESBoundObject* item)
{
    if (!item||item->IsDeleted()||player.GetItemCountInInventory(item)!=1) return false;
    if (const auto* base=player.GetContainer())
    {
        if (base->count&&!base->entries) return false;
        for (uint32_t i=0;i<base->count;++i)
        {
            const auto* e=base->entries[i];
            if (e&&e->form==item&&e->data) return false;
        }
    }
    const auto* changes=player.GetContainerChanges();
    if (!changes||!changes->entries) return false;
    bool found=false;
    for (auto* e:*changes->entries)
    {
        if (!e||!e->form||e->form!=item) continue;
        // A base-form count alone is not proof of the particular native
        // reward stack. Missing or multiple matching entries are unknown.
        if (found||e->IsQuestObject()) return false;
        found=true;
        if (!e->dataList) continue;
        for (auto* list:*e->dataList)
        {
            if (!list) continue;
            list->lock.LockForRead();
            bool special=false;
            for (auto* x=list->data;x;x=x->next)
                if (x->GetType()!=ExtraDataType::Count) {special=true;break;}
            list->lock.UnlockRead();
            if (special) return false;
        }
    }
    return found;
}
bool RewardVersionMatches(uint32_t item,uint64_t version)
{
    std::lock_guard lock(s_rewardMutex);
    const auto it=s_rewardVersions.find(item);
    return it!=s_rewardVersions.end()&&it->second==version;
}
void HideRewardPrompt(World& world)
{
    if (!s_rewardPrompt.Token) return;
    s_rewardPrompt={};
    if (auto* overlay=world.GetOverlayService().GetOverlayApp())
    {
        auto args=CefListValue::Create();
        args->SetInt(0,0); args->SetString(1,""); args->SetString(2,""); args->SetString(3,"");
        args->SetInt(4,0); args->SetInt(5,0);
        overlay->ExecuteAsync("rewardOffer",args);
    }
}
void ResetRewards(World& world)
{
    s_rewardEnabled.store(false,std::memory_order_release);
    s_rewardGeneration.fetch_add(1,std::memory_order_acq_rel);
    HideRewardPrompt(world);
    s_rewardCopies.clear(); s_rewardTickets.clear(); s_rewardDone.clear();
    {std::lock_guard lock(s_rewardMutex);s_rewardVersions.clear();}
    s_rewardOwn=s_rewardPeer=0;
}
bool RefreshRewardPair(World& world)
{
    uint32_t own{},peer{};
    if (world.GetTransport().IsOnline()&&world.GetPartyService().IsInParty()&&!world.IsLoadingSave())
    {
        const auto& members=world.GetPartyService().GetPartyMembers();
        if (members.size()==2)
        {
            own=world.GetTransport().GetLocalPlayerId();
            for (auto id:members) if (id!=own) peer=id;
            if (std::find(members.begin(),members.end(),own)==members.end()) own=0;
        }
    }
    const auto ticket=world.GetRunner().WorldTicket();
    if (own!=s_rewardOwn||peer!=s_rewardPeer||ticket!=s_rewardWorld)
    {
        ResetRewards(world);
        s_rewardOwn=own; s_rewardPeer=peer; s_rewardWorld=ticket;
    }
    const bool ready=own&&peer&&world.GetRunner().AllowsWorldTicket(ticket);
    s_rewardEnabled.store(ready,std::memory_order_release);
    return ready;
}
bool ValidCopy(World& world,const RewardCopy& copy)
{
    if (!s_rewardEnabled.load(std::memory_order_acquire)||
        copy.Generation!=s_rewardGeneration.load(std::memory_order_acquire)||
        !world.GetRunner().AllowsWorldTicket(copy.WorldTicket)||
        RewardClock::now()>=copy.Deadline||!RewardVersionMatches(copy.Item,copy.Version)) return false;
    auto* player=PlayerCharacter::Get();
    auto* quest=Cast<TESQuest>(TESForm::GetById(copy.Context.Quest));
    auto* item=Cast<TESBoundObject>(TESForm::GetById(copy.Item));
    const auto done=s_rewardDone.find({copy.Context.Quest,copy.Context.Stage});
    return player&&quest&&item&&done!=s_rewardDone.end()&&done->second.Instance==copy.Context.Instance&&
        RewardClock::now()<done->second.Deadline&&
        quest->currentInstanceID==copy.Context.Instance&&quest->IsStageReached(copy.Context.Stage)&&
        (quest->flags&TESQuest::RunOnce)&&!(quest->flags&TESQuest::AllowRepeatStages)&&
        (quest->flags&TESQuest::Completed)&&!(quest->flags&TESQuest::Failed)&&
        quest->GetStageItemCount(copy.Context.Stage)==1&&!QuestService::IsNonSyncableQuest(quest)&&
        HasRewardKeyword(item)&&CleanReward(*player,item);
}
bool SendReward(World& world,const RewardCopy& copy,uint8_t status,uint32_t token,uint32_t recipient=0)
{
    RequestQuestUpdate request{};
    if (!world.GetModSystem().GetServerModId(copy.Context.Quest,request.Id)||
        !world.GetModSystem().GetServerModId(copy.Item,request.RewardItem)) return false;
    request.Status=status; request.Stage=copy.Context.Stage;
    request.RewardToken=token; request.RewardPlayer=recipient;
    return world.GetTransport().Send(request);
}
void RewardFragmentDone(uint32_t quest,uint16_t stage,uint32_t instance)
{
    if (!s_rewardEnabled.load(std::memory_order_acquire)) return;
    auto* q=Cast<TESQuest>(TESForm::GetById(quest));
    if (!q||q->currentInstanceID!=instance||!(q->flags&TESQuest::RunOnce)||
        (q->flags&TESQuest::AllowRepeatStages)||q->GetStageItemCount(stage)!=1) return;
    s_rewardDone[{quest,stage}]={instance,RewardClock::now()+std::chrono::seconds(90)};
}
void PumpRewards(World& world)
{
    if (!RefreshRewardPair(world)) return;
    const auto now=RewardClock::now();
    std::erase_if(s_rewardTickets,[&](const auto& p){return now>=p.second.Deadline;});
    std::erase_if(s_rewardDone,[&](const auto& p){return now>=p.second.Deadline;});
    for (auto it=s_rewardCopies.begin();it!=s_rewardCopies.end();)
    {
        auto& copy=it->second;
        if (now>=copy.Deadline||!RewardVersionMatches(copy.Item,copy.Version))
        {
            {std::lock_guard lock(s_rewardMutex);
                auto v=s_rewardVersions.find(copy.Item);
                if (v!=s_rewardVersions.end()&&v->second==copy.Version) s_rewardVersions.erase(v);}
            it=s_rewardCopies.erase(it);
            continue;
        }
        const auto ticket=s_rewardTickets.find({copy.Context.Quest,copy.Context.Stage});
        if (!copy.ReportedToken&&ticket!=s_rewardTickets.end()&&ValidCopy(world,copy))
            if (SendReward(world,copy,RequestQuestUpdate::RewardObserved,ticket->second.Token))
                copy.ReportedToken=ticket->second.Token;
        ++it;
    }
    if (s_rewardPrompt.Token)
    {
        const auto it=s_rewardCopies.find(s_rewardPrompt.Copy);
        if (it==s_rewardCopies.end()||!ValidCopy(world,it->second)||
            !s_rewardTickets.contains({it->second.Context.Quest,it->second.Context.Stage}))
            HideRewardPrompt(world);
    }
}
bool ReceiveReward(World& world,const NotifyQuestUpdate& msg)
{
    if (msg.Status<=NotifyQuestUpdate::Stopped) return false;
    if (!RefreshRewardPair(world)||!msg.RewardToken||!msg.Id||!msg.Stage) return true;
    const auto quest=world.GetModSystem().GetGameId(msg.Id);
    if (!quest) return true;
    const StageKey key{quest,msg.Stage};
    const auto now=RewardClock::now();
    if (msg.Status==NotifyQuestUpdate::RewardStage)
    {
        if (msg.RewardPlayer==s_rewardOwn||msg.RewardPlayer==s_rewardPeer)
            s_rewardTickets.try_emplace(key,RewardTicket{msg.RewardToken,msg.RewardPlayer,now+std::chrono::seconds(90)});
        return true;
    }
    const auto ticket=s_rewardTickets.find(key);
    if (ticket==s_rewardTickets.end()||ticket->second.Token!=msg.RewardToken||now>=ticket->second.Deadline) return true;
    const auto item=world.GetModSystem().GetGameId(msg.RewardItem);
    const CopyKey copyKey{quest,msg.Stage,item};
    auto it=s_rewardCopies.find(copyKey);
    if (!item||it==s_rewardCopies.end()||it->second.ReportedToken!=msg.RewardToken||!ValidCopy(world,it->second)) return true;
    auto& copy=it->second;
    if (msg.Status==NotifyQuestUpdate::RewardOffer&&ticket->second.Source==s_rewardOwn&&
        msg.RewardPlayer==s_rewardPeer&&!s_rewardPrompt.Token)
    {
        auto* overlay=world.GetOverlayService().GetOverlayApp();
        auto* player=PlayerCharacter::Get();
        auto* form=TESForm::GetById(item);
        if (!overlay||!player||!form) return true;
        const auto& players=world.GetPartyService().GetPlayers();
        const auto peer=players.find(s_rewardPeer);
        const auto* self=player->baseForm?player->baseForm->GetName():nullptr;
        auto args=CefListValue::Create();
        args->SetInt(0,msg.RewardToken);
        args->SetString(1,form->GetName()?form->GetName():"Уникальная награда");
        args->SetString(2,self&&*self?self:"Ваш персонаж");
        args->SetString(3,peer!=players.end()?peer->second.c_str():"Напарник");
        args->SetInt(4,s_rewardOwn); args->SetInt(5,s_rewardPeer);
        s_rewardPrompt={msg.RewardToken,s_rewardPeer,copyKey};
        overlay->ExecuteAsync("rewardOffer",args);
        Utils::ShowHudMessage("Выберите получателя награды в меню кооператива.");
    }
    else if (msg.Status==NotifyQuestUpdate::RewardKeep&&msg.RewardPlayer==s_rewardOwn)
    {
        // The selected player really holds their native copy; do not grant
        // another copy or infer it from the server state.
        if(SendReward(world,copy,RequestQuestUpdate::RewardKept,msg.RewardToken,s_rewardOwn))
            s_rewardCopies.erase(it);
    }
    else if (msg.Status==NotifyQuestUpdate::RewardRemove&&msg.RewardPlayer==s_rewardPeer)
    {
        auto* player=PlayerCharacter::Get();
        auto* form=Cast<TESBoundObject>(TESForm::GetById(item));
        if (player&&form&&ValidCopy(world,copy))
        {
            // Publish only the actual native debit. An attempted removal
            // rejected by Skyrim must not change the peer's inventory view.
            {
                ScopedInventoryOverride inventory;
                player->RemoveItem(form,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
            }
            const auto remaining=player->GetItemCountInInventory(form);
            RuntimeDiagnostics::RecordLazy("quest_unique_reward_debit",[&]{return fmt::format(
                "token={} quest={} stage={} item={} remaining={}",msg.RewardToken,quest,msg.Stage,item,remaining);});
            if(remaining==0)
            {
                Inventory::Entry debit{};
                debit.BaseId=msg.RewardItem;
                debit.Count=-1;
                world.GetRunner().Trigger(InventoryChangeEvent(player->formID,std::move(debit)));
            }
            else spdlog::warn("STM unique reward {:X}: native removal not confirmed; retaining local result",item);
        }
        s_rewardCopies.erase(it);
    }
    return true;
}
}
void QuestRewardInventoryTouched(TESObjectREFR* owner,uint32_t item) noexcept
{
    if (!owner||owner!=PlayerCharacter::Get()||!item) return;
    std::lock_guard lock(s_rewardMutex);
    auto it=s_rewardVersions.find(item);
    if (it!=s_rewardVersions.end()) it->second=++s_nextRewardVersion;
}
QuestRewardObservation::QuestRewardObservation(TESObjectREFR* owner,TESBoundObject* item,ExtraDataList* extra,
    int32_t count,TESObjectREFR* oldOwner) noexcept
{
    if (!owner||owner!=PlayerCharacter::Get()||!item) return;
    Local=true;
    if (s_rewardDepth++!=0) return;
    QuestRewardInventoryTouched(owner,item->formID);
    const auto context=CurrentNativeReward();
    if (!context.Quest||!context.Stage||count!=1||oldOwner||extra||
        ScopedInventoryOverride::IsOverriden()||!s_rewardEnabled.load(std::memory_order_acquire)||
        !World::Exists()||World::Get().IsLoadingSave()||!HasRewardKeyword(item)||
        owner->GetItemCountInInventory(item)!=0) return;
    Generation=s_rewardGeneration.load(std::memory_order_acquire);
    WorldTicket=World::Get().GetRunner().WorldTicket();
    Context=context; Item=item->formID;
    std::lock_guard lock(s_rewardMutex);
    Version=++s_nextRewardVersion;
    s_rewardVersions[Item]=Version;
}
QuestRewardObservation::~QuestRewardObservation() noexcept
{
    if (!Local) return;
    --s_rewardDepth;
    if (!Item||!World::Exists()||!RewardVersionMatches(Item,Version)||
        Generation!=s_rewardGeneration.load(std::memory_order_acquire)||
        !World::Get().GetRunner().AllowsWorldTicket(WorldTicket)) return;
    const RewardCopy copy{Context,Item,0,Version,Generation,WorldTicket,RewardClock::now()+std::chrono::seconds(90)};
    World::Get().GetRunner().Queue([copy]{
        auto& world=World::Get();
        if (!RefreshRewardPair(world)||copy.Generation!=s_rewardGeneration.load(std::memory_order_acquire)||
            !world.GetRunner().AllowsWorldTicket(copy.WorldTicket)||!RewardVersionMatches(copy.Item,copy.Version)) return;
        auto* q=Cast<TESQuest>(TESForm::GetById(copy.Context.Quest));
        auto* player=PlayerCharacter::Get();
        auto* form=Cast<TESBoundObject>(TESForm::GetById(copy.Item));
        if (!q||!player||!form||q->currentInstanceID!=copy.Context.Instance||
            q->GetStageItemCount(copy.Context.Stage)!=1||!CleanReward(*player,form)) return;
        const CopyKey key{copy.Context.Quest,copy.Context.Stage,copy.Item};
        if (!s_rewardCopies.try_emplace(key,copy).second) s_rewardCopies.erase(key);
    });
}
void AnswerQuestReward(uint32_t token,uint32_t player) noexcept
{
    if (!World::Exists()) return;
    auto& world=World::Get();
    if (!RefreshRewardPair(world)||!token||s_rewardPrompt.Token!=token) return;
    const auto key=s_rewardPrompt.Copy;
    const auto it=s_rewardCopies.find(key);
    const auto ticket=s_rewardTickets.find({std::get<0>(key),std::get<1>(key)});
    if ((player!=s_rewardOwn&&player!=s_rewardPeer)||it==s_rewardCopies.end()||
        ticket==s_rewardTickets.end()||ticket->second.Token!=token||
        ticket->second.Source!=s_rewardOwn||RewardClock::now()>=ticket->second.Deadline||
        !ValidCopy(world,it->second)||it->second.ReportedToken!=token)
    {
        HideRewardPrompt(world);
        return;
    }
    if(SendReward(world,it->second,RequestQuestUpdate::RewardChoose,token,player))
        HideRewardPrompt(world);
    else Utils::ShowHudMessage("Не удалось передать выбор получателя награды.");
}

namespace
{
using StageClock=std::chrono::steady_clock;
uint64_t s_stageWorldTicket{};
uint32_t s_stageOwn{},s_stagePeer{};
struct PaidHouse { bool FragmentDone{}; StageClock::time_point Deadline{}; };
struct IncomingHouse { bool Dispatched{}; StageClock::time_point Deadline{}; bool Recovery{}; };
bool s_homeStateRequested{},s_homeStatePending{};
uint32_t s_homeTrophyCell{};
std::map<uint32_t,PaidHouse> s_paidHouses;
std::map<uint32_t,IncomingHouse> s_incomingHouses;
struct RoomChange {uint16_t Choice{};bool Dispatched{};StageClock::time_point Deadline{};};
std::map<uint32_t,RoomChange> s_observedRooms,s_incomingRooms;
std::map<std::pair<uint32_t,uint16_t>,StageClock::time_point> s_incomingSteward,s_incomingStewardDone;
struct PendingStewardPiece {NativeHomePurchase::StewardPiece Piece;StageClock::time_point Deadline;};
std::map<std::tuple<uint32_t,uint16_t,uint16_t>,PendingStewardPiece> s_incomingPieces;
// Only current-session deferred native trophy results, keyed by the
// original base. No permanent history or arbitrary dynamic-ref map.
std::map<uint32_t,NativeHomePurchase::Trophy> s_incomingTrophies;
struct PendingResident {NativeHomePurchase::ResidentPurchase Purchase;StageClock::time_point Deadline;};
std::map<std::pair<uint32_t,uint16_t>,PendingResident> s_incomingResidents;
struct PendingStewardAlias {NativeHomePurchase::StewardChange Change;StageClock::time_point Deadline;};
std::map<uint32_t,PendingStewardAlias> s_observedAliases,s_incomingAliases;
struct PendingBuildPiece {NativeHomePurchase::BuildPiece Piece;StageClock::time_point Deadline;bool Dispatched{},Recovery{};};
std::vector<PendingBuildPiece> s_observedBuilds,s_incomingBuilds;
std::atomic<uint64_t> s_homeGeneration{1};
std::atomic_bool s_homeEnabled{};
std::atomic_bool s_lumberDirty{true},s_lumberSynchronized{};
struct LumberNotice {uint32_t Balance{},Sequence{};bool BothKnown{};};
struct LocalLumber
{
    uint32_t Ticket{},Sequence{};
    bool Reported{},Known{},HaveBalance{};
    std::optional<uint32_t> LastNative;
    int64_t Pending{},InFlight{};
    std::optional<LumberNotice> Notice;
};
LocalLumber s_lumber;
uint32_t s_nextLumberTicket{};

void ClearNativeStages()
{
    s_stageOwn=s_stagePeer=0;
    s_homeEnabled.store(false,std::memory_order_release);
    s_homeGeneration.fetch_add(1,std::memory_order_acq_rel);
    s_paidHouses.clear(); s_incomingHouses.clear();
    s_homeStateRequested=s_homeStatePending=false;
    s_homeTrophyCell=0;
    s_observedRooms.clear(); s_incomingRooms.clear(); s_incomingSteward.clear();s_incomingPieces.clear();
    s_incomingStewardDone.clear();s_incomingTrophies.clear();s_incomingResidents.clear();
    s_observedAliases.clear();s_incomingAliases.clear();
    s_observedBuilds.clear();s_incomingBuilds.clear();
    s_lumberSynchronized.store(false,std::memory_order_release);
    s_lumberDirty.store(true,std::memory_order_release);
    s_lumber={};
    if (!++s_nextLumberTicket) ++s_nextLumberTicket;
    s_lumber.Ticket=s_nextLumberTicket;
}
bool RefreshNativeStages(World& world)
{
    uint32_t own{},peer{};
    if (world.GetTransport().IsOnline()&&world.GetPartyService().IsInParty()&&!world.IsLoadingSave())
    {
        const auto& members=world.GetPartyService().GetPartyMembers();
        if (members.size()==2)
        {
            own=world.GetTransport().GetLocalPlayerId();
            if (std::find(members.begin(),members.end(),own)!=members.end())
                for (auto id:members) if (id!=own) peer=id;
        }
    }
    const auto ticket=world.GetRunner().WorldTicket();
    if (ticket!=s_stageWorldTicket||own!=s_stageOwn||peer!=s_stagePeer)
    {
        ClearNativeStages();
        world.ctx().at<QuestService>().ClearHeldStages();
        s_stageWorldTicket=ticket; s_stageOwn=own; s_stagePeer=peer;
    }
    const bool valid=own&&peer&&world.GetRunner().AllowsWorldTicket(ticket);
    s_homeEnabled.store(valid,std::memory_order_release);
    return valid;
}
// Native estate bindings refer to static forms, including the actual
// placed steward/bard and trophy base. A failed standard-plugin mapping
// can fall through to slot zero; reverse mapping can mask a network base.
bool MapHomeId(ModSystem& mods,uint32_t form,GameId& id) noexcept
{
    id={};
    GameId mapped{};
    if (!form||form>=0xff000000u||!mods.GetServerModId(form,mapped)||!mapped||
        mapped.ModId==0xffffffffu||mods.GetGameId(mapped)!=form) return false;
    id=mapped;
    return true;
}
uint32_t ResolveHomeId(ModSystem& mods,const GameId& id) noexcept
{
    if (!id||id.ModId==0xffffffffu) return 0;
    const auto form=mods.GetGameId(id);
    GameId canonical{};
    return MapHomeId(mods,form,canonical)&&canonical==id?form:0;
}
GameId LumberId(World& world) noexcept
{
    GameId id{};
    MapHomeId(world.GetModSystem(),NativeHomePurchase::LumberForm(),id);
    return id;
}
// Observe one native item only on native mutations, UpdateLogCount,
// first readiness or an incoming balance. No world scan or ledger.
void PumpLumber(World& world)
{
    auto& local=s_lumber;
    if (!local.Ticket) return;
    // A confirmed, unchanged balance needs neither a plugin/form lookup
    // nor a mod mapping on every frame. Keep the dirty flag until the
    // actual observation can run; do not defer any new mutation/notice.
    const bool canSendDelta=local.HaveBalance&&local.Known&&!local.InFlight&&
        local.Pending&&local.Sequence!=UINT32_MAX;
    if (local.Reported&&local.Known&&!local.Notice&&!canSendDelta&&
        !s_lumberDirty.load(std::memory_order_acquire)) return;
    const auto id=LumberId(world);
    if (!id) return;
    const bool dirty=s_lumberDirty.exchange(false,std::memory_order_acq_rel);
    std::optional<uint32_t> current;
    if (dirty||!local.Known||local.Notice)
        current=NativeHomePurchase::ReadLumber();
    if (!local.Reported||(!local.Known&&current))
    {
        RequestQuestUpdate packet{};
        packet.Id=id;packet.Status=RequestQuestUpdate::HomeLumberReport;
        packet.HomeTicket=local.Ticket;
        packet.Stage=current?LumberSync::Known:LumberSync::Unknown;
        packet.HomeBalance=current.value_or(0);
        if (!world.GetTransport().Send(packet))
        {s_lumberDirty.store(true,std::memory_order_release);return;}
        local.Reported=true;
        local.Known=current.has_value();
        local.LastNative=current;
    }
    else if (current&&local.LastNative)
    {
        local.Pending+=int64_t(*current)-*local.LastNative;
        local.LastNative=current;
    }
    else if (dirty&&!current)
        s_lumberDirty.store(true,std::memory_order_release);
    if (local.Notice&&local.Known&&current)
    {
        const auto notice=*local.Notice;
        local.Notice.reset();
        if (notice.Sequence==local.Sequence) local.InFlight=0;
        const auto target=LumberSync::Target(notice.Balance,local.Pending,local.InFlight);
        const bool applied=*current==target||NativeHomePurchase::ApplyLumber(target);
        // Do not publish a failed/partial network adjustment as acquisition.
        local.LastNative=NativeHomePurchase::ReadLumber();
        local.HaveBalance=applied&&local.LastNative==std::optional<uint32_t>{target};
        RuntimeDiagnostics::RecordLazy("home_lumber_native",[&]{return fmt::format(
            "ticket={} sequence={} before={} expected={} known={} actual={} accepted={}",local.Ticket,
            notice.Sequence,*current,target,local.LastNative.has_value(),local.LastNative.value_or(0),local.HaveBalance);});
        s_lumberSynchronized.store(local.HaveBalance&&notice.BothKnown,std::memory_order_release);
        if (!local.HaveBalance)
            Utils::ShowHudMessage("Не удалось подтвердить общий остаток пиломатериалов; местный остаток сохранён.");
    }
    if (!local.HaveBalance||!local.Known||local.InFlight||!local.Pending||local.Sequence==UINT32_MAX) return;
    const auto delta=std::clamp(local.Pending,-LumberSync::Max,LumberSync::Max);
    RequestQuestUpdate packet{};
    packet.Id=id;packet.Status=RequestQuestUpdate::HomeLumberDelta;
    packet.HomeTicket=local.Ticket;packet.HomeSequence=local.Sequence+1;
    packet.Stage=delta>0?LumberSync::Add:LumberSync::Spend;
    packet.HomeBalance=static_cast<uint32_t>(delta>0?delta:-delta);
    if (world.GetTransport().Send(packet))
    {
        local.Sequence=packet.HomeSequence;
        local.InFlight=delta;
        local.Pending-=delta;
    }
}
// A fresh pair or a reloaded client asks the other for current native
// facts. Reply once, without an operation history or a server-side registry.
// Unknown and unowned are not negative facts and never revoke ownership.
void PumpHomeState(World& world)
{
    if (!s_homeStateRequested)
    {
        RequestQuestUpdate request{};
        request.Status=RequestQuestUpdate::HomeStateRequest;
        if (!world.GetTransport().Send(request)) return;
        s_homeStateRequested=true;
        s_homeStatePending=true;
    }
    const bool reportHome=s_homeStatePending;
    s_homeStatePending=false;
    if (reportHome)
    {
        ReportNativeQuestState(world);
        const auto report=[&](uint32_t form,uint16_t kind)
        {
            if (!form||NativeHomePurchase::Read(form)!=NativeHomePurchase::State::Owned) return;
            RequestQuestUpdate packet{};
            if (!MapHomeId(world.GetModSystem(),form,packet.Id)||!packet.Id) return;
            packet.Status=RequestQuestUpdate::HomeStateReport;packet.Stage=kind;
            world.GetTransport().Send(packet);
        };
        for (const auto& house:CityHouseBinding::Houses)
            report(house.Cell,CityHouseBinding::OwnedCity);
        auto* manager=ModManager::Get();
        auto* dlc=manager?manager->GetByName("HearthFires.esm"):nullptr;
        for (const auto& decoration:CityHouseBinding::Furniture)
            if (!decoration.Hearthfire)
                report(decoration.Info,CityHouseBinding::OwnedDecoration);
            else if (dlc&&dlc->IsLoaded())
                report(dlc->GetFormId(decoration.Info),CityHouseBinding::OwnedDecoration);
        if (dlc&&dlc->IsLoaded())
            for (const auto& plot:CityHouseBinding::Plots)
            {
                const auto id=dlc->GetFormId(plot.Quest);
                report(id,CityHouseBinding::OwnedPlot);
                // Only permanent paid properties are safe positive saved
                // facts. Do not resurrect a dismissed bard or dead animal.
                for (uint16_t kind=1;kind<=CityHouseBinding::Residents.size();++kind)
                {
                    if (!CityHouseBinding::ValidSavedResident(plot.Quest,kind,1)||
                        NativeHomePurchase::ReadResident({id,kind,1})!=CityHouseBinding::ResidentState::Complete) continue;
                    RequestQuestUpdate packet{};
                    if (!MapHomeId(world.GetModSystem(),id,packet.Id)||!packet.Id) continue;
                    packet.Status=RequestQuestUpdate::HomeResidentPurchased;
                    packet.Stage=kind;packet.HomeIndex=1;
                    world.GetTransport().Send(packet);
                }
                // Reuse the same validated native result routes as live
                // construction: an existing permanent piece is a fact, not
                // a new craft, a material debit or a time-dependent order.
                for (const auto& fact:NativeHomePurchase::ReadSavedBuildFacts(id))
                {
                    RequestQuestUpdate packet{};
                    const auto& piece=fact.Piece;
                    if (!MapHomeId(world.GetModSystem(),piece.Plot,packet.Id)||!packet.Id) continue;
                    packet.Stage=piece.Slot;packet.HomeIndex=piece.Index;
                    using Kind=NativeHomePurchase::BuildFactKind;
                    switch(fact.Kind)
                    {
                        case Kind::Built:packet.Status=RequestQuestUpdate::HomeSavedConstructionPiece;break;
                        case Kind::Ordered:packet.Status=RequestQuestUpdate::HomeStewardOrdered;break;
                        case Kind::Furnished:packet.Status=RequestQuestUpdate::HomeStewardPiece;break;
                        case Kind::Completed:packet.Status=RequestQuestUpdate::HomeStewardCompleted;break;
                    }
                    if (piece.Token&&(!MapHomeId(world.GetModSystem(),piece.Token,packet.HomePart)||!packet.HomePart))
                        continue;
                    world.GetTransport().Send(packet);
                }
            }
    }
    const auto cell=NativeHomePurchase::TrophyRecoveryCell();
    if (cell!=s_homeTrophyCell||reportHome)
    {
        s_homeTrophyCell=cell;
        for (const auto& trophy:NativeHomePurchase::ReadSavedTrophies(cell))
        {
            RequestQuestUpdate packet{};
            if (!MapHomeId(world.GetModSystem(),trophy.Base,packet.Id)||!packet.Id||
                !MapHomeId(world.GetModSystem(),trophy.Token,packet.HomePart)||!packet.HomePart) continue;
            packet.Status=RequestQuestUpdate::HomeTrophyBuilt;
            world.GetTransport().Send(packet);
        }
    }
}
void PumpCityPurchases(World& world)
{
    using S=NativeHomePurchase::State;
    const auto now=StageClock::now();
    for (auto it=s_observedBuilds.begin();it!=s_observedBuilds.end();)
    {
        const auto& piece=it->Piece;
        if (NativeHomePurchase::ConfirmBuiltPiece(piece))
        {
            RuntimeDiagnostics::RecordLazy("home_build_local_confirmed",[&]{return fmt::format(
                "plot={} token={} slot={} index={}",piece.Plot,piece.Token,piece.Slot,piece.Index);});
            RequestQuestUpdate packet{};
            if (MapHomeId(world.GetModSystem(),piece.Plot,packet.Id)&&
                MapHomeId(world.GetModSystem(),piece.Token,packet.HomePart))
            {
                packet.Status=RequestQuestUpdate::HomeConstructionPiece;
                packet.Stage=piece.Slot;packet.HomeIndex=piece.Index;
                world.GetTransport().Send(packet);
            }
            it=s_observedBuilds.erase(it);continue;
        }
        if (now>=it->Deadline) {it=s_observedBuilds.erase(it);continue;}
        ++it;
    }
    // Preserve the observed order per estate, especially interior
    // completion and adoption consequences; another estate can progress.
    std::set<uint32_t> workingPlots;
    bool structureInFlight=false;
    for (auto it=s_incomingBuilds.begin();it!=s_incomingBuilds.end();)
    {
        if (CityHouseBinding::UsesBuildMaster(it->Piece.Slot)&&structureInFlight) {++it;continue;}
        if (!workingPlots.insert(it->Piece.Plot).second) {++it;continue;}
        using B=CityHouseBinding::BuildState;
        const auto state=NativeHomePurchase::ReadBuildPiece(it->Piece,it->Recovery);
        if (state==B::Complete||state==B::NeedsToken)
        {
            const bool needsFinish=state==B::NeedsToken||it->Dispatched;
            const bool finished=!needsFinish||NativeHomePurchase::FinishBuildPiece(it->Piece,it->Dispatched);
            RuntimeDiagnostics::RecordLazy("home_build_remote_result",[&]{return fmt::format(
                "plot={} token={} slot={} index={} prior_state={} finish_ok={} recovery={}",
                it->Piece.Plot,it->Piece.Token,it->Piece.Slot,it->Piece.Index,static_cast<unsigned>(state),finished,it->Recovery);});
            if(!finished)Utils::ShowHudMessage("Не удалось полностью подтвердить строительную деталь.");
            it=s_incomingBuilds.erase(it);continue;
        }
        if (state==B::Conflict||now>=it->Deadline)
        {
            RuntimeDiagnostics::RecordLazy("home_build_remote_unresolved",[&]{return fmt::format(
                "plot={} token={} slot={} index={} conflict={} expired={}",it->Piece.Plot,it->Piece.Token,
                it->Piece.Slot,it->Piece.Index,state==B::Conflict,now>=it->Deadline);});
            Utils::ShowHudMessage("Строительная деталь не синхронизирована; местное состояние сохранено.");
            it=s_incomingBuilds.erase(it);continue;
        }
        if (state==B::Ready&&!it->Dispatched)
        {
            if (!NativeHomePurchase::DispatchBuildPiece(it->Piece,it->Recovery))
            {
                Utils::ShowHudMessage("Не удалось вызвать штатное строительство.");
                it=s_incomingBuilds.erase(it);continue;
            }
            it->Dispatched=true;
        }
        if (it->Dispatched&&CityHouseBinding::UsesBuildMaster(it->Piece.Slot)) structureInFlight=true;
        ++it;
    }
    // Only the confirmed resulting marker pair is sent, not each native
    // Enable/Disable call or the paid dialogue itself.
    for (auto it=s_observedRooms.begin();it!=s_observedRooms.end();)
    {
        const auto state=NativeHomePurchase::ReadRoom(it->first);
        if (state&&*state==it->second.Choice&&NativeHomePurchase::Read(it->first)==S::Owned)
        {
            RequestQuestUpdate packet{};
            if (MapHomeId(world.GetModSystem(),it->first,packet.Id))
            {
                packet.Status=RequestQuestUpdate::HomeRoomChanged;
                packet.Stage=it->second.Choice;
                world.GetTransport().Send(packet);
            }
            it=s_observedRooms.erase(it);
        }
        else if (now>=it->second.Deadline) it=s_observedRooms.erase(it);
        else ++it;
    }
    for (auto it=s_incomingRooms.begin();it!=s_incomingRooms.end();)
    {
        const auto cell=it->first;
        auto& pending=it->second;
        const auto state=NativeHomePurchase::ReadRoom(cell);
        if (state&&*state==pending.Choice)
        {
            RuntimeDiagnostics::RecordLazy("home_room_confirmed",[&]{return fmt::format("cell={} choice={}",cell,*state);});
            it=s_incomingRooms.erase(it);continue;
        }
        if (now>=pending.Deadline)
        {
            Utils::ShowHudMessage("Не удалось подтвердить смену комнаты дома.");
            it=s_incomingRooms.erase(it);continue;
        }
        if (!pending.Dispatched&&state&&*state!=3&&!s_observedRooms.contains(cell)&&
            NativeHomePurchase::Read(cell)==S::Owned)
        {
            if (!NativeHomePurchase::ReplayRoom(cell,pending.Choice))
            {
                Utils::ShowHudMessage("Не удалось воспроизвести смену комнаты дома.");
                it=s_incomingRooms.erase(it);continue;
            }
            pending.Dispatched=true;
        }
        ++it;
    }
    for (auto it=s_incomingSteward.begin();it!=s_incomingSteward.end();)
    {
        const auto [plot,room]=it->first;
        using S=NativeHomePurchase::StewardState;
        const auto state=NativeHomePurchase::ReadStewardOrder(plot,room);
        if (state==S::Ordered)
        {it=s_incomingSteward.erase(it);continue;}
        if (state==S::Ready)
        {
            if (!NativeHomePurchase::ApplyStewardOrder(plot,room))
                Utils::ShowHudMessage("Не удалось подтвердить заказ мебели управляющему.");
            it=s_incomingSteward.erase(it);continue;
        }
        if (now>=it->second)
        {
            Utils::ShowHudMessage("Не удалось синхронизировать заказ мебели управляющему.");
            it=s_incomingSteward.erase(it);continue;
        }
        ++it;
    }
    for (auto it=s_incomingPieces.begin();it!=s_incomingPieces.end();)
    {
        const auto state=NativeHomePurchase::ReadStewardPiece(it->second.Piece);
        using P=CityHouseBinding::PieceState;
        if (state==P::Complete) {it=s_incomingPieces.erase(it);continue;}
        if (state==P::Ready)
        {
            if (!NativeHomePurchase::ApplyStewardPiece(it->second.Piece))
                Utils::ShowHudMessage("Не удалось полностью применить обстановку управляющего.");
            it=s_incomingPieces.erase(it);continue;
        }
        if (now>=it->second.Deadline)
        {
            Utils::ShowHudMessage("Не удалось синхронизировать обстановку управляющего.");
            it=s_incomingPieces.erase(it);continue;
        }
        ++it;
    }
    // Process completion after actual pieces. The original room array
    // must independently confirm completion; an out-of-order notice
    // cannot stop the native steward before all furniture is present.
    for (auto it=s_incomingStewardDone.begin();it!=s_incomingStewardDone.end();)
    {
        const auto [plot,room]=it->first;
        const auto state=NativeHomePurchase::ReadStewardCompletion(plot,room);
        using P=CityHouseBinding::PieceState;
        if (state==P::Complete) {it=s_incomingStewardDone.erase(it);continue;}
        if (state==P::Ready)
        {
            if (!NativeHomePurchase::ApplyStewardCompletion(plot,room))
                Utils::ShowHudMessage("Не удалось подтвердить завершение обустройства комнаты.");
            it=s_incomingStewardDone.erase(it);continue;
        }
        if (now>=it->second)
        {
            Utils::ShowHudMessage("Комната ещё не полностью обустроена.");
            it=s_incomingStewardDone.erase(it);continue;
        }
        ++it;
    }
    for (auto it=s_incomingTrophies.begin();it!=s_incomingTrophies.end();)
    {
        using T=CityHouseBinding::TrophyState;
        const auto state=NativeHomePurchase::ReadTrophy(it->second);
        if (state==T::Deferred) {++it;continue;}
        const bool applied=state==T::Ready&&NativeHomePurchase::ApplyTrophy(it->second);
        RuntimeDiagnostics::RecordLazy("home_trophy_result",[&]{return fmt::format(
            "base={} token={} prior_state={} apply_ok={}",it->second.Base,it->second.Token,static_cast<unsigned>(state),applied);});
        if(state==T::Ready&&!applied)
            Utils::ShowHudMessage("Не удалось полностью воспроизвести трофей.");
        else if (state==T::Conflict||state==T::Unknown)
            Utils::ShowHudMessage("Состояние трофея не подтверждено; существующие предметы сохранены.");
        it=s_incomingTrophies.erase(it);
    }
    for (auto it=s_incomingResidents.begin();it!=s_incomingResidents.end();)
    {
        using R=CityHouseBinding::ResidentState;
        const auto state=NativeHomePurchase::ReadResident(it->second.Purchase);
        if (state==R::Complete) {it=s_incomingResidents.erase(it);continue;}
        if (state==R::Ready)
        {
            const bool applied=NativeHomePurchase::ApplyResident(it->second.Purchase);
            RuntimeDiagnostics::RecordLazy("home_resident_apply",[&]{const auto& p=it->second.Purchase;return fmt::format(
                "plot={} kind={} value={} actor={} accepted={}",p.Plot,p.Kind,p.Value,p.Actor,applied);});
            if(!applied)Utils::ShowHudMessage("Не удалось подтвердить покупку для поместья.");
            it=s_incomingResidents.erase(it);continue;
        }
        if (state==R::Conflict||now>=it->second.Deadline)
        {
            Utils::ShowHudMessage("Состояние жителей или животных поместья не совпадает; местное состояние сохранено.");
            it=s_incomingResidents.erase(it);continue;
        }
        ++it;
    }
    // The native alias call occurs before bHaveSteward is assigned.
    // Wait for the real resulting pair, never send a requested hire alone.
    for (auto it=s_observedAliases.begin();it!=s_observedAliases.end();)
    {
        const auto& e=it->second.Change;
        if (NativeHomePurchase::ReadStewardChange(e)==CityHouseBinding::ResidentState::Complete)
        {
            RequestQuestUpdate packet{};
            if (MapHomeId(world.GetModSystem(),e.Plot,packet.Id)&&
                MapHomeId(world.GetModSystem(),e.Actor,packet.HomePart))
            {
                packet.Status=RequestQuestUpdate::HomeStewardChanged;
                packet.Stage=e.Action;
                world.GetTransport().Send(packet);
            }
            it=s_observedAliases.erase(it);continue;
        }
        if (now>=it->second.Deadline) {it=s_observedAliases.erase(it);continue;}
        ++it;
    }
    for (auto it=s_incomingAliases.begin();it!=s_incomingAliases.end();)
    {
        using R=CityHouseBinding::ResidentState;
        const auto state=NativeHomePurchase::ReadStewardChange(it->second.Change);
        if (state==R::Complete) {it=s_incomingAliases.erase(it);continue;}
        if (state==R::Ready&&!s_observedAliases.count(it->first))
        {
            const bool applied=NativeHomePurchase::ApplyStewardChange(it->second.Change);
            RuntimeDiagnostics::RecordLazy("home_steward_apply",[&]{const auto& c=it->second.Change;return fmt::format(
                "plot={} actor={} action={} accepted={}",c.Plot,c.Actor,c.Action,applied);});
            if(!applied)Utils::ShowHudMessage("Не удалось применить смену управляющего.");
            it=s_incomingAliases.erase(it);continue;
        }
        if (state==R::Conflict||now>=it->second.Deadline)
        {
            Utils::ShowHudMessage("Управляющий не синхронизирован; местные назначения сохранены.");
            it=s_incomingAliases.erase(it);continue;
        }
        ++it;
    }
    for (auto it=s_paidHouses.begin();it!=s_paidHouses.end();)
    {
        const auto cell=it->first;
        if (it->second.FragmentDone&&NativeHomePurchase::Read(cell)==S::Owned)
        {
            RuntimeDiagnostics::RecordLazy("home_local_purchase_confirmed",[&]{return fmt::format("cell={} owned=true fragment=true",cell);});
            RequestQuestUpdate packet{};
            if (MapHomeId(world.GetModSystem(),cell,packet.Id))
            {
                packet.Status=NativeHomePurchase::IsPlotQuest(cell)?RequestQuestUpdate::HomePlotPurchased:
                    NativeHomePurchase::IsFurniture(cell)?RequestQuestUpdate::HomeFurnished:
                    RequestQuestUpdate::HomePurchased;
                world.GetTransport().Send(packet);
            }
            it=s_paidHouses.erase(it);
        }
        else if (now>=it->second.Deadline)
        {
            spdlog::warn("STM house {:X}: native payment/fragment observed, ownership not confirmed",cell);
            it=s_paidHouses.erase(it);
        }
        else ++it;
    }
    for (auto it=s_incomingHouses.begin();it!=s_incomingHouses.end();)
    {
        const auto cell=it->first;
        const auto state=NativeHomePurchase::Read(cell);
        if (state==S::Owned)
        {
            NativeHomePurchase::FinishReplay(cell);
            RuntimeDiagnostics::RecordLazy("home_remote_purchase_confirmed",[&]{return fmt::format("cell={} owned=true",cell);});
            it=s_incomingHouses.erase(it);continue;
        }
        if (now>=it->second.Deadline)
        {
            // Do not retry an accepted native fragment, refund guessed gold,
            // or revoke the waiver while the VM could still be executing it.
            spdlog::warn("STM house {:X}: shared purchase not confirmed locally",cell);
            Utils::ShowHudMessage(NativeHomePurchase::IsPlotQuest(cell)?
                "Не удалось подтвердить совместную покупку участка.":NativeHomePurchase::IsFurniture(cell)?
                "Не удалось подтвердить совместное обустройство дома.":"Не удалось подтвердить совместную покупку дома.");
            it=s_incomingHouses.erase(it);continue;
        }
        // A recovered plot must not add another starter allotment to
        // an already shared saved balance. Wait only within the existing
        // per-operation deadline; the ordinary live purchase stays native.
        if (!it->second.Dispatched&&state==S::Unowned&&
            (!it->second.Recovery||!NativeHomePurchase::IsPlotQuest(cell)||
                NativeHomePurchase::LumberSynchronized()))
        {
            if (!NativeHomePurchase::Replay(cell))
            {
                spdlog::warn("STM house {:X}: native QF unavailable or rejected",cell);
                Utils::ShowHudMessage(NativeHomePurchase::IsPlotQuest(cell)?
                    "Не удалось воспроизвести покупку участка.":NativeHomePurchase::IsFurniture(cell)?
                    "Не удалось воспроизвести обустройство дома.":"Не удалось воспроизвести покупку дома.");
                it=s_incomingHouses.erase(it);continue;
            }
            it->second.Dispatched=true;
        }
        ++it;
    }
}
}
void NativeHomePurchase::LumberChanged() noexcept
{s_lumberDirty.store(true,std::memory_order_release);}
bool NativeHomePurchase::LumberSynchronized() noexcept
{return s_lumberSynchronized.load(std::memory_order_acquire);}
void NativeHomePurchase::ObservedBuildPiece(const BuildPiece& e) noexcept
{
    if (!e.Plot||!e.Token||!ShareEnabled()||!World::Exists()) return;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    const auto generation=s_homeGeneration.load(std::memory_order_acquire);
    runner.Queue([e,ticket,generation]{
        auto& world=World::Get();
        if (!RefreshNativeStages(world)||!world.GetRunner().AllowsWorldTicket(ticket)||
            generation!=s_homeGeneration.load(std::memory_order_acquire)) return;
        s_observedBuilds.push_back({e,StageClock::now()+std::chrono::seconds(30),false});
        RuntimeDiagnostics::RecordLazy("home_build_observed",[&]{return fmt::format(
            "plot={} token={}",e.Plot,e.Token);});
    });
}
void NativeHomePurchase::ObservedStewardChange(const StewardChange& e) noexcept
{
    if (!e.Plot||!e.Actor||!ShareEnabled()||!World::Exists()) return;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    const auto generation=s_homeGeneration.load(std::memory_order_acquire);
    runner.Queue([e,ticket,generation]{
        auto& world=World::Get();
        if (!RefreshNativeStages(world)||!world.GetRunner().AllowsWorldTicket(ticket)||
            generation!=s_homeGeneration.load(std::memory_order_acquire)) return;
        s_observedAliases[e.Plot]={e,StageClock::now()+std::chrono::seconds(30)};
    });
}
void NativeHomePurchase::ObservedResidentResult(const ResidentPurchase& e) noexcept
{
    if (!e.Plot||!e.Kind||(!e.Value&&!e.Actor)||!ShareEnabled()||!World::Exists()) return;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    const auto generation=s_homeGeneration.load(std::memory_order_acquire);
    runner.Queue([e,ticket,generation]{
        auto& world=World::Get();
        if (!RefreshNativeStages(world)||!world.GetRunner().AllowsWorldTicket(ticket)||
            generation!=s_homeGeneration.load(std::memory_order_acquire)||
            NativeHomePurchase::ReadResident(e)!=CityHouseBinding::ResidentState::Complete) return;
        RequestQuestUpdate packet{};
        if (!MapHomeId(world.GetModSystem(),e.Plot,packet.Id)||
            (e.Actor&&!MapHomeId(world.GetModSystem(),e.Actor,packet.HomePart))) return;
        if(!CityHouseBinding::ValidLiveResident(packet.Id.BaseId,e.Kind,e.Value,bool(packet.HomePart)))return;
        // A newly observed local bard change supersedes any deferred
        // earlier remote result for this exact reversible property.
        if(e.Kind==CityHouseBinding::BardResident)s_incomingResidents.erase({e.Plot,e.Kind});
        packet.Status=RequestQuestUpdate::HomeResidentPurchased;
        packet.Stage=e.Kind;packet.HomeIndex=e.Value;
        world.GetTransport().Send(packet);
    });
}
void NativeHomePurchase::ObservedTrophy(const Trophy& e) noexcept
{
    if (!e.Base||!e.Token||!ShareEnabled()||!World::Exists()) return;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    const auto generation=s_homeGeneration.load(std::memory_order_acquire);
    runner.Queue([e,ticket,generation]{
        auto& world=World::Get();
        if (!RefreshNativeStages(world)||!world.GetRunner().AllowsWorldTicket(ticket)||
            generation!=s_homeGeneration.load(std::memory_order_acquire)||
            NativeHomePurchase::ReadTrophy(e)!=CityHouseBinding::TrophyState::Complete) return;
        RequestQuestUpdate packet{};
        if (!MapHomeId(world.GetModSystem(),e.Base,packet.Id)||
            !MapHomeId(world.GetModSystem(),e.Token,packet.HomePart)) return;
        packet.Status=RequestQuestUpdate::HomeTrophyBuilt;
        world.GetTransport().Send(packet);
    });
}
bool NativeHomePurchase::ShareEnabled() noexcept
{return s_homeEnabled.load(std::memory_order_acquire);}
void NativeHomePurchase::ObservedStewardPiece(const StewardPiece& piece) noexcept
{
    if (!piece.Plot||!piece.Token||!ShareEnabled()||!World::Exists()) return;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    const auto generation=s_homeGeneration.load(std::memory_order_acquire);
    runner.Queue([piece,ticket,generation]{
        auto& world=World::Get();
        if (!RefreshNativeStages(world)||!world.GetRunner().AllowsWorldTicket(ticket)||
            generation!=s_homeGeneration.load(std::memory_order_acquire)||
            NativeHomePurchase::ReadStewardPiece(piece)!=CityHouseBinding::PieceState::Complete) return;
        RequestQuestUpdate packet{};
        if (!MapHomeId(world.GetModSystem(),piece.Plot,packet.Id)||
            !MapHomeId(world.GetModSystem(),piece.Token,packet.HomePart)) return;
        packet.Status=RequestQuestUpdate::HomeStewardPiece;
        packet.Stage=piece.Room;
        packet.HomeIndex=piece.Index;
        world.GetTransport().Send(packet);
    });
}
void NativeHomePurchase::ObservedStewardOrder(uint32_t flag,bool completed) noexcept
{
    if (!flag||!s_homeEnabled.load(std::memory_order_acquire)||!World::Exists()) return;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    const auto generation=s_homeGeneration.load(std::memory_order_acquire);
    runner.Queue([flag,completed,ticket,generation]{
        auto& world=World::Get();
        if (!RefreshNativeStages(world)||!world.GetRunner().AllowsWorldTicket(ticket)||
            generation!=s_homeGeneration.load(std::memory_order_acquire)) return;
        const auto order=NativeHomePurchase::DescribeStewardOrder(flag);
        RequestQuestUpdate packet{};
        if (!order||!MapHomeId(world.GetModSystem(),order->Plot,packet.Id)) return;
        if (completed&&NativeHomePurchase::ReadStewardCompletion(order->Plot,order->Room)!=CityHouseBinding::PieceState::Complete)
            return;
        packet.Stage=order->Room;
        packet.Status=completed?RequestQuestUpdate::HomeStewardCompleted:RequestQuestUpdate::HomeStewardOrdered;
        world.GetTransport().Send(packet);
    });
}
void NativeHomePurchase::ObservedRoom(uint32_t cell,uint16_t choice) noexcept
{
    if (!CityHouseBinding::ValidRoom(cell,choice)||!s_homeEnabled.load(std::memory_order_acquire)||!World::Exists()) return;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    const auto generation=s_homeGeneration.load(std::memory_order_acquire);
    runner.Queue([cell,choice,ticket,generation]{
        auto& world=World::Get();
        if (!RefreshNativeStages(world)||!world.GetRunner().AllowsWorldTicket(ticket)||
            generation!=s_homeGeneration.load(std::memory_order_acquire)) return;
        s_observedRooms[cell]={choice,false,StageClock::now()+std::chrono::seconds(30)};
    });
}
void NativeHomePurchase::ObservedDebit(uint32_t cell) noexcept
{
    if ((!CityHouseBinding::Find(cell)&&!NativeHomePurchase::IsFurniture(cell)&&
         !NativeHomePurchase::IsPlotQuest(cell))||
        !s_homeEnabled.load(std::memory_order_acquire)||!World::Exists()) return;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    const auto generation=s_homeGeneration.load(std::memory_order_acquire);
    runner.Queue([cell,ticket,generation]{
        auto& world=World::Get();
        if (!RefreshNativeStages(world)||!world.GetRunner().AllowsWorldTicket(ticket)||
            generation!=s_homeGeneration.load(std::memory_order_acquire)) return;
        // For the exact marker-only TIFs the complete native effect
        // readback is sufficient. There is no QF stage-item event.
        s_paidHouses.try_emplace(cell,PaidHouse{NativeHomePurchase::IsFurniture(cell),
            StageClock::now()+std::chrono::seconds(30)});
    });
}

using HeldStages = QuestService::HeldStages;

static void ReleaseStagesForWaitingPhases(TESQuest* apQuest, HeldStages& aHeld) noexcept;
static void ReleaseUncheckedStages(TESQuest* apQuest, HeldStages& aHeld) noexcept;
static void ApplyNextHeldStage(TESQuest* quest,HeldStages& held) noexcept;

QuestService::QuestService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_joinedConnection = aDispatcher.sink<ConnectedEvent>().connect<&QuestService::OnConnected>(this);
    m_updateConnection = aDispatcher.sink<UpdateEvent>().connect<&QuestService::OnUpdate>(this);
    m_disconnectedConnection = aDispatcher.sink<DisconnectedEvent>().connect<&QuestService::OnDisconnected>(this);
    m_leftConnection = aDispatcher.sink<PartyLeftEvent>().connect<&QuestService::OnPartyLeft>(this);
    m_questUpdateConnection = aDispatcher.sink<NotifyQuestUpdate>().connect<&QuestService::OnQuestUpdate>(this);

    // Game events:
    // Starts, stops and stages are sent from TESQuestStartStopEvent and TESQuestStageEvent, which fire while the quest
    // changes. Outside a party they only prompt the overlay.
    // TESQuestStageItemDoneEvent fires once for each of a stage's log entries, after its fragment has run. That's too
    // late to send on, but it tells when an applied held stage is done.
    // The scene, scene action, phase and dialogue line events are only logged, to follow scenes when debugging held
    // stages. OnUpdate explains why they can't trigger the release of held stages.

    auto* pEventList = EventDispatcherManager::Get();
    pEventList->questStartStopEvent.RegisterSink(this);
    pEventList->questStageEvent.RegisterSink(this);
    pEventList->questStageItemDoneEvent.RegisterSink(this);
    pEventList->sceneEvent.RegisterSink(this);
    pEventList->sceneActionEvent.RegisterSink(this);
    pEventList->scenePhaseEvent.RegisterSink(this);
    pEventList->topicInfoEvent.RegisterSink(this);
}

void QuestService::ObserveStoryTravel(uint32_t form,uint32_t instance,uint16_t stage) noexcept
{
    if (!World::Exists()||World::Get().IsLoadingSave()) return;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    runner.Queue([form,instance,stage,ticket]{
        auto& world=World::Get();
        auto& self=world.ctx().at<QuestService>();
        if (!world.GetRunner().AllowsWorldTicket(ticket)||!RefreshNativeStages(world)) return;
        auto* quest=Cast<TESQuest>(TESForm::GetById(form));
        // Current native stage is only useful while still the same stage
        // and instance. Ambiguous multi-entry/repeat runs stay native.
        if (!quest||quest->IsStopped()||quest->currentInstanceID!=instance||
            quest->currentStage!=stage||!quest->IsStageReached(stage)||
            quest->GetStageItemCount(stage)!=1||IsRepeatQuest(quest)||
            IsNonSyncableQuest(quest)) return;
        auto& held=self.m_heldStages[form];
        if (held.Instance!=instance||held.WorldTicket!=ticket) held={};
        held.Instance=instance;held.WorldTicket=ticket;
        // The same fragment can translate, move and return more than once.
        // One native completion event, one pending item. No new queue.
        if (std::find(held.PendingItems.begin(),held.PendingItems.end(),stage)==held.PendingItems.end())
        {
            held.PendingItems.push_back(stage);
            if (held.Deadline==StageClock::time_point{})
                held.Deadline=StageClock::now()+std::chrono::seconds(60);
        }
    });
}

void QuestService::OnConnected(const ConnectedEvent&) noexcept
{
    // TODO: this should be followed with whatever the quest leader selected
    /*
    // deselect any active quests
    auto* pPlayer = PlayerCharacter::Get();
    for (auto& objective : pPlayer->objectives)
    {
        if (auto* pQuest = objective.instance->quest)
            pQuest->SetActive(false);
    }
    */
}

void QuestService::OnUpdate(const UpdateEvent&) noexcept
{
    PumpRewards(m_world);
    if (!RefreshNativeStages(m_world)) {m_heldStages.clear();return;}
    PumpLumber(m_world);
    PumpHomeState(m_world);
    PumpCityPurchases(m_world);
    if (m_heldStages.empty())
        return;

    // Checked every frame rather than on scene events: an action's done event fires before its fragment runs, and the
    // action only counts as complete afterwards, with no event of its own
    Vector<uint32_t> questFormIds;
    for (const auto& [questFormId, _] : m_heldStages)
        questFormIds.push_back(questFormId);

    for (uint32_t questFormId : questFormIds)
    {
        TESQuest* pQuest = Cast<TESQuest>(TESForm::GetById(questFormId));
        if (HeldStages* pHeld = GetHeldStages(questFormId, pQuest))
        {
            const auto count=pHeld->Stages.size();
            ReleaseStagesForWaitingPhases(pQuest, *pHeld);
            if (pHeld->Stages.size()==count)
                ReleaseUncheckedStages(pQuest, *pHeld);
        }
    }
}

void QuestService::OnDisconnected(const DisconnectedEvent&) noexcept
{
    ResetRewards(m_world);
    ClearNativeStages();
    m_heldStages.clear();
}

void QuestService::OnPartyLeft(const PartyLeftEvent&) noexcept
{
    ResetRewards(m_world);
    ClearNativeStages();
    m_heldStages.clear();
}

BSTEventResult QuestService::OnEvent(const TESQuestStartStopEvent* apEvent, const EventDispatcher<TESQuestStartStopEvent>*)
{
    auto& runner=m_world.GetRunner();
    const auto ticket=runner.WorldTicket();
    if (!apEvent || m_world.IsLoadingSave() || ScopedQuestOverride::IsOverriden() ||
        !runner.AllowsWorldTicket(ticket) || !m_world.GetTransport().IsOnline())
        return BSTEventResult::kOk;

    // The quest only failed to start here (e.g. a required alias didn't fill), others may be running it
    if (apEvent->started && apEvent->failed)
        return BSTEventResult::kOk;

    if (!m_world.GetPartyService().IsInParty())
    {
        if (apEvent->started)
            runner.Queue([this,formId=apEvent->formId,ticket]{
                if (m_world.GetRunner().AllowsWorldTicket(ticket) &&
                    !m_world.GetPartyService().IsInParty())
                    NotifyOverlayOfQuestUpdate(formId);
            });
        return BSTEventResult::kOk;
    }

    spdlog::info("Quest start/stop event: {:X}", apEvent->formId);

    if (TESQuest* pQuest = Cast<TESQuest>(TESForm::GetById(apEvent->formId)))
    {
        runner.Queue(
            [this, formId = pQuest->formID, stageId = pQuest->currentStage, stopped = !apEvent->started, type = pQuest->type, instance=pQuest->currentInstanceID,ticket]()
            {
                if (!m_world.GetRunner().AllowsWorldTicket(ticket) ||
                    m_world.IsLoadingSave() || !m_world.GetTransport().IsOnline() ||
                    !m_world.GetPartyService().IsInParty()) return;
                // A start packet must not accidentally execute a paid plot stage.
                if (CityHouseBinding::NativeEstateStage(stageId)&&NativeHomePurchase::IsPlotQuest(formId)) return;
                auto* quest=Cast<TESQuest>(TESForm::GetById(formId));
                if (!quest || quest->currentInstanceID!=instance || IsNonSyncableQuest(quest)) return;
                GameId Id;
                auto& modSys = m_world.GetModSystem();
                if (modSys.GetServerModId(formId, Id))
                {
                    RequestQuestUpdate update;
                    update.Id = Id;
                    update.Stage = stageId;
                    update.Status = stopped ? RequestQuestUpdate::Stopped : RequestQuestUpdate::Started;
                    update.ClientQuestType = static_cast<std::underlying_type_t<TESQuest::Type>>(type);
                    update.JournalQuest=InPlayerJournal(formId);
                    update.Repeat=IsRepeatQuest(quest);
                    update.Instance=update.Repeat?instance:0;
                    if (update.Repeat && !stopped)
                        update.Targets=CaptureRepeatTargets(m_world,quest);
                    m_world.GetTransport().Send(update);
                }
            });
    }

    return BSTEventResult::kOk;
}

BSTEventResult QuestService::OnEvent(const TESQuestStageEvent* apEvent, const EventDispatcher<TESQuestStageEvent>*)
{
    auto& runner=m_world.GetRunner();
    const auto ticket=runner.WorldTicket();
    if (!apEvent || m_world.IsLoadingSave() || ScopedQuestOverride::IsOverriden() ||
        !runner.AllowsWorldTicket(ticket) || !m_world.GetTransport().IsOnline())
        return BSTEventResult::kOk;

    // Paid plot purchase and native structural stages belong to the
    // observed native purchase/build route. Never execute fragments twice.
    if (CityHouseBinding::NativeEstateStage(apEvent->stageId)&&NativeHomePurchase::IsPlotQuest(apEvent->formId))
        return BSTEventResult::kOk;
    if (!m_world.GetPartyService().IsInParty())
    {
        runner.Queue([this,formId=apEvent->formId,ticket]{
            if (m_world.GetRunner().AllowsWorldTicket(ticket) &&
                !m_world.GetPartyService().IsInParty())
                NotifyOverlayOfQuestUpdate(formId);
        });
        return BSTEventResult::kOk;
    }

    spdlog::info("Quest stage event: {:X}, stage: {}", apEvent->formId, apEvent->stageId);

    // Capture the instance at observation, not after a possible quest restart.
    if (TESQuest* pQuest = Cast<TESQuest>(TESForm::GetById(apEvent->formId)))
    {
        runner.Queue(
            [this, formId = apEvent->formId, stageId = apEvent->stageId, type = pQuest->type, instance=pQuest->currentInstanceID,ticket]()
            {
                if (!m_world.GetRunner().AllowsWorldTicket(ticket) ||
                    m_world.IsLoadingSave() || !m_world.GetTransport().IsOnline() ||
                    !m_world.GetPartyService().IsInParty()) return;
                auto* quest=Cast<TESQuest>(TESForm::GetById(formId));
                if (!quest || quest->currentInstanceID!=instance || IsNonSyncableQuest(quest)) return;
                GameId Id;
                auto& modSys = m_world.GetModSystem();
                if (modSys.GetServerModId(formId, Id))
                {
                    RequestQuestUpdate update;
                    update.Id = Id;
                    update.Stage = stageId;
                    update.Status = RequestQuestUpdate::StageUpdate;
                    update.ClientQuestType = static_cast<std::underlying_type_t<TESQuest::Type>>(type);
                    if (!quest->IsStageReached(stageId)) return;
                    // The local native stage may be followed by a peer's
                    // later stage before its latent travel fragment finishes.
                    if (StoryTravel::EarlyFallback(formId,stageId)&&
                        RefreshNativeStages(m_world))
                    {
                        const auto count=quest->GetStageItemCount(stageId);
                        if (count)
                        {
                            auto& held=m_heldStages[formId];
                            if (held.Instance!=instance||held.WorldTicket!=ticket) held={};
                            held.Instance=instance;held.WorldTicket=ticket;
                            if (std::find(held.PendingItems.begin(),held.PendingItems.end(),stageId)==held.PendingItems.end())
                                held.PendingItems.insert(held.PendingItems.end(),count,stageId);
                            if (held.Deadline==StageClock::time_point{})
                                held.Deadline=StageClock::now()+std::chrono::seconds(60);
                        }
                    }
                    update.LocalStage=QuestRecovery::LocalPassageStage(formId,stageId);
                    update.RewardCandidate=!update.LocalStage&&stageId&&(quest->flags&TESQuest::RunOnce)&&
                        !(quest->flags&TESQuest::AllowRepeatStages)&&quest->GetStageItemCount(stageId)==1;
                    update.JournalQuest=InPlayerJournal(formId);
                    update.Repeat=IsRepeatQuest(quest);
                    update.Instance=update.Repeat?instance:0;
                    if (update.Repeat)
                    {
                        // Send the current tuple even when unknown, so
                        // the server can invalidate stale target evidence.
                        update.Targets=CaptureRepeatTargets(m_world,quest);
                    }
                    const bool sent=m_world.GetTransport().Send(update);
                    RuntimeDiagnostics::RecordLazy("quest_native_stage_send",[&]{return fmt::format(
                        "base={} mod={} form={} instance={} stage={} repeat={} local={} reward={} sent={}",
                        Id.BaseId,Id.ModId,formId,instance,stageId,update.Repeat,update.LocalStage,update.RewardCandidate,sent);});
                }
            });
    }

    return BSTEventResult::kOk;
}

BSTEventResult QuestService::OnEvent(const TESQuestStageItemDoneEvent* apEvent, const EventDispatcher<TESQuestStageItemDoneEvent>*)
{
    // Sent once the fragment of one of the stage's log entries has run, usually from a script thread
    auto& runner=m_world.GetRunner();
    const auto ticket=runner.WorldTicket();
    if (!apEvent || m_world.IsLoadingSave() || !runner.AllowsWorldTicket(ticket))
        return BSTEventResult::kOk;
    auto* quest=Cast<TESQuest>(TESForm::GetById(apEvent->formId));
    if (!quest) return BSTEventResult::kOk;
    const auto instance=quest->currentInstanceID;
    runner.Queue(
        [this, questFormId = apEvent->formId, stage = apEvent->stageId, instance,ticket]()
        {
            if (!m_world.GetRunner().AllowsWorldTicket(ticket) || m_world.IsLoadingSave()) return;
            auto* current=Cast<TESQuest>(TESForm::GetById(questFormId));
            if (!current || current->currentInstanceID!=instance) return;
            if (questFormId==CityHouseBinding::Quest&&stage==CityHouseBinding::PurchaseStage&&
                RefreshNativeStages(m_world))
                for (auto& [cell,paid]:s_paidHouses)
                    if (CityHouseBinding::Find(cell)) paid.FragmentDone=true;
            if (stage==CityHouseBinding::PlotPurchaseStage&&NativeHomePurchase::IsPlotQuest(questFormId)&&
                RefreshNativeStages(m_world))
                if (auto it=s_paidHouses.find(questFormId);it!=s_paidHouses.end()) it->second.FragmentDone=true;
            RewardFragmentDone(questFormId,stage,instance);
            RuntimeDiagnostics::RecordLazy("quest_fragment_observed",[&]{return fmt::format(
                "form={} instance={} stage={}",questFormId,instance,stage);});
            auto it = m_heldStages.find(questFormId);
            if (it == m_heldStages.end()||it.value().Instance!=instance||
                it.value().WorldTicket!=ticket)
                return;

            Vector<uint16_t>& pendingItems = it.value().PendingItems;
            auto itemIt = std::find(pendingItems.begin(), pendingItems.end(), stage);
            if (itemIt == pendingItems.end())
                return;

            pendingItems.erase(itemIt);
            spdlog::debug("Fragment of applied member quest stage {} for {:X} done, {} left", stage, questFormId, pendingItems.size());
        });

    return BSTEventResult::kOk;
}

BSTEventResult QuestService::OnEvent(const TESSceneEvent* apEvent, const EventDispatcher<TESSceneEvent>*)
{
    spdlog::debug("Scene {:X} {}", apEvent->sceneFormId, apEvent->type == 0 ? "begin" : "end");
    return BSTEventResult::kOk;
}

BSTEventResult QuestService::OnEvent(const TESSceneActionEvent* apEvent, const EventDispatcher<TESSceneActionEvent>*)
{
    spdlog::debug("Scene {:X} action {} done, quest: {:X}, alias: {}", apEvent->sceneFormId, apEvent->actionIndex, apEvent->questFormId, apEvent->aliasId);
    return BSTEventResult::kOk;
}

BSTEventResult QuestService::OnEvent(const TESScenePhaseEvent* apEvent, const EventDispatcher<TESScenePhaseEvent>*)
{
    if (!spdlog::should_log(spdlog::level::debug))
        return BSTEventResult::kOk;

    BGSScene* pScene = Cast<BGSScene>(TESForm::GetById(apEvent->sceneFormId));
    if (!pScene)
        return BSTEventResult::kOk;

    // A phase without completion conditions ends once every action running in it is complete
    String actions;
    for (BGSSceneAction* pAction : pScene->actions)
    {
        if (!pAction || !pAction->IsInPhase(apEvent->phaseIndex))
            continue;

        constexpr std::array cTypeNames{"dialogue", "package", "timer"};
        const uint32_t cType = static_cast<uint32_t>(pAction->GetType());
        actions += spdlog::fmt_lib::format(
            " [{} {} alias {} {}]", pAction->GetIndex(), cType < cTypeNames.size() ? cTypeNames[cType] : "unknown", pAction->actorId,
            pAction->IsComplete() ? "complete" : "running");
    }

    spdlog::debug("Scene {:X} phase {} {}, actions:{}", apEvent->sceneFormId, apEvent->phaseIndex, apEvent->type == 0 ? "begin" : "end", actions);
    return BSTEventResult::kOk;
}

BSTEventResult QuestService::OnEvent(const TESTopicInfoEvent* apEvent, const EventDispatcher<TESTopicInfoEvent>*)
{
    spdlog::debug(
        "Dialogue line {:X} {}, speaker: {:X}", apEvent->uiTopicInfoFormID, apEvent->eType == 0 ? "begin" : "end", apEvent->pSpeakerRef ? apEvent->pSpeakerRef->formID : 0);
    return BSTEventResult::kOk;
}

static bool Compare(TESConditionItem::OpCode aOpCode, float aLhs, float aRhs) noexcept
{
    switch (aOpCode)
    {
    case TESConditionItem::OpCode::kEqualTo: return aLhs == aRhs;
    case TESConditionItem::OpCode::kNotEqualTo: return aLhs != aRhs;
    case TESConditionItem::OpCode::kGreaterThan: return aLhs > aRhs;
    case TESConditionItem::OpCode::kGreaterThanOrEqualTo: return aLhs >= aRhs;
    case TESConditionItem::OpCode::kLessThan: return aLhs < aRhs;
    case TESConditionItem::OpCode::kLessThanOrEqualTo: return aLhs <= aRhs;
    default: return false;
    }
}

// Whether setting the stage turns a GetStage/GetStageDone check on the quest from false to true. With aOrChecksLater,
// also whether it changes the check's result at all, checks this exact stage bit, or checks a later GetStage threshold.
static bool IsCheckedByStage(const TESCondition& acConditions, TESQuest* apQuest, uint16_t aStage, bool aOrChecksLater) noexcept
{
    for (const TESConditionItem* pItem = acConditions.pHead; pItem; pItem = pItem->pNext)
    {
        if (pItem->UsesGlobal() || pItem->params[0] != apQuest ||
            !std::isfinite(pItem->comparisonValue))
            continue;

        const TESConditionItem::OpCode cOpCode = pItem->GetOpCode();
        float checkedStage = 0.f;
        bool before = false;
        bool after = false;
        if (pItem->function == TESConditionItem::kGetStage)
        {
            // Stages only go up, GetStage returns the highest one set
            checkedStage = pItem->comparisonValue;
            before = Compare(cOpCode, apQuest->currentStage, pItem->comparisonValue);
            after = Compare(cOpCode, std::max(apQuest->currentStage, aStage), pItem->comparisonValue);
        }
        else if (pItem->function == TESConditionItem::kGetStageDone)
        {
            const auto cStage = reinterpret_cast<uintptr_t>(pItem->params[1]);
            // GetStageDone tests an independent stage bit, not the
            // numeric order of stages. Do not truncate an invalid
            // parameter into an apparently matching native stage.
            if (cStage != aStage) continue;
            checkedStage = cStage;
            before = Compare(cOpCode, 0.f, pItem->comparisonValue);
            after = Compare(cOpCode, 1.f, pItem->comparisonValue);
        }
        else
        {
            continue;
        }

        if (!before && after)
            return true;

        if (aOrChecksLater && (before != after || checkedStage >= aStage))
            return true;
    }

    return false;
}

// Whether the phase's own lines are done, so passing its completion conditions won't cut one off. Timers and packages
// don't hold such a phase back, and packages never complete on clients that don't own the NPC.
static bool IsPhaseWaitingOnConditions(BGSScene* apScene, uint32_t aPhaseIndex) noexcept
{
    for (BGSSceneAction* pAction : apScene->actions)
    {
        if (!pAction || !pAction->IsInPhase(aPhaseIndex))
            continue;

        if (pAction->GetType() != BGSSceneAction::Type::kDialogue || pAction->IsComplete() || pAction->Loops())
            continue;

        // The player's own lines wait for this player to answer, while a member may have answered instead
        auto* player = PlayerCharacter::Get();
        if (player && apScene->owningQuest && apScene->owningQuest->GetAliasedRef(pAction->actorId) == player)
            continue;

        return false;
    }

    return true;
}

// Whether a phase the playing scenes have yet to finish checks this stage bit or the relevant GetStage threshold
// (a phase waiting on GetStage == N). Scenes that only end or repeat on it don't count (MQ105's sprint trial).
static bool IsCheckedByPlayingScene(TESQuest* apQuest, uint16_t aStage) noexcept
{
    for (BGSScene* pScene : apQuest->scenes)
    {
        if (!pScene||!pScene->isPlaying)
            continue;

        for (uint32_t i = pScene->GetNextPhaseIndex(); i < pScene->phases.length; ++i)
        {
            const BGSScenePhase* pPhase = pScene->phases[i];
            if (!pPhase)
                continue;

            // The running phase is past its start conditions
            const bool cIsRunning = pScene->currentPhaseIndex == i;
            if ((!cIsRunning && IsCheckedByStage(pPhase->startConditions, apQuest, aStage, true)) ||
                IsCheckedByStage(pPhase->completionConditions, apQuest, aStage, true))
            {
                return true;
            }
        }
    }

    return false;
}

// A locally reached mutually exclusive branch is positive evidence, not
// a guess based on a higher stage number. Only the simple native GetStageDone
// condition on this quest is used; OR alternatives and unknowns stay native.
static bool ExcludedStageEntry(TESQuest* quest,uint16_t stage,const TESCondition& conditions) noexcept
{
    bool groupExcluded=true;
    unsigned visited=0;
    for (auto* item=conditions.pHead;item;item=item->pNext)
    {
        if (++visited>1024) return false;
        bool excluded=false;
        if (item->function==TESConditionItem::kGetStageDone&&item->params[0]==quest&&
            !(item->flags&0x1E)&&item->object==0)
        {
            const auto raw=reinterpret_cast<uintptr_t>(item->params[1]);
            if (raw<=UINT16_MAX&&raw!=stage&&quest->IsStageDone(static_cast<uint16_t>(raw)))
            {
                using Op=TESConditionItem::OpCode;
                const auto op=item->GetOpCode();
                excluded=(op==Op::kEqualTo&&item->comparisonValue==0.f)||
                    (op==Op::kNotEqualTo&&item->comparisonValue==1.f)||
                    (op==Op::kLessThan&&item->comparisonValue==1.f)||
                    (op==Op::kLessThanOrEqualTo&&item->comparisonValue==0.f);
            }
        }
        groupExcluded=groupExcluded&&excluded;
        if (!(item->flags&1))
        {
            if (groupExcluded) return true;
            groupExcluded=true;
        }
    }
    return false;
}
static bool StageExcludedByLocalBranch(TESQuest* quest,uint16_t stage) noexcept
{
    if (!quest||quest->IsStopped()||(quest->flags&TESQuest::AllowRepeatStages)) return false;
    for (auto* entry:quest->stages)
    {
        if (!entry||entry->stageIndex!=stage) continue;
        bool hasEntry=false;
        for (auto* raw:entry->items)
        {
            if (!raw) continue;
            hasEntry=true;
            // Donor native TESQuestStageItem prefix: objConditions at zero.
            if (!ExcludedStageEntry(quest,stage,*static_cast<const TESCondition*>(raw))) return false;
        }
        return hasEntry;
    }
    return false;
}
static void AbandonMirrorChain(TESQuest* quest,HeldStages& held,uint16_t stage,const char* why)
{
    spdlog::warn("STM quest {:X} stage {}: {}. Leave the local native path available",quest->formID,stage,why);
    held.Stages.clear();held.PendingItems.clear();held.Deadline={};
}
void QuestService::HoldStage(TESQuest* quest,uint16_t stage) noexcept
{
    auto& held=m_heldStages[quest->formID];
    const auto ticket=m_world.GetRunner().WorldTicket();
    if (held.Instance!=quest->currentInstanceID||held.WorldTicket!=ticket) held={};
    held.Instance=quest->currentInstanceID;held.WorldTicket=ticket;
    if (IsRepeatQuest(quest))
    {
        const auto targets=CaptureRepeatTargets(m_world,quest);
        if(targets.empty()||(!held.Targets.empty()&&held.Targets!=targets))
        {
            m_heldStages.erase(quest->formID);
            return;
        }
        held.Targets=targets;
    }
    if (std::find(held.Stages.begin(),held.Stages.end(),stage)!=held.Stages.end()) return;
    if (held.Stages.size()>=64)
    {
        const auto blocked=!held.PendingItems.empty()?held.PendingItems.front():held.Stages.front();
        AbandonMirrorChain(quest,held,blocked,"too many dependent scene stages");
        return;
    }
    held.Stages.push_back(stage);
    RuntimeDiagnostics::RecordLazy("quest_stage_held",[&]{return fmt::format(
        "form={} instance={} stage={} queued={}",quest->formID,held.Instance,stage,held.Stages.size());});
    if (held.Deadline==StageClock::time_point{}) held.Deadline=StageClock::now()+std::chrono::seconds(60);
}
static void AdvanceHeldFront(HeldStages& held)
{
    held.Stages.erase(held.Stages.begin());
    held.Deadline=StageClock::now()+std::chrono::seconds(60);
}
static void ApplyNextHeldStage(TESQuest* quest,HeldStages& held) noexcept
{
    if (held.Stages.empty()||!held.PendingItems.empty()) return;
    const auto stage=held.Stages.front();
    if (quest->IsStageReached(stage)) {AdvanceHeldFront(held);return;}
    // Existing bounded dependent-scene queue; a deadline never proves
    // that the player performed the amulet/vision sequence.
    if (!CanMirrorPassage(quest,stage)) return;
    if (StageExcludedByLocalBranch(quest,stage))
    {
        AbandonMirrorChain(quest,held,stage,"local branch excludes the incoming stage");
        return;
    }
    // Only the stage which actually releases a native waiting scene needs
    // the STR fragment-completion safeguard. Ordinary stages do not enter it.
    const bool waitForFragment=IsCheckedByPlayingScene(quest,stage)||
        StoryTravel::EarlyFallback(quest->formID,stage);
    ScopedQuestOverride _;
    const bool accepted=quest->ScriptSetStage(stage);
    RuntimeDiagnostics::RecordLazy("quest_held_stage_native",[&]{return fmt::format(
        "form={} instance={} stage={} accepted={}",quest->formID,held.Instance,stage,accepted);});
    if(!accepted)
    {
        AbandonMirrorChain(quest,held,stage,"native stage was not accepted");
        return;
    }
    AdvanceHeldFront(held);
    if (waitForFragment)
    {
        const auto count=quest->GetStageItemCount(stage);
        if (count) held.PendingItems.insert(held.PendingItems.end(),count,stage);
    }
}
static void ReleaseStagesForWaitingPhases(TESQuest* quest,HeldStages& held) noexcept
{
    if (held.Stages.empty()||!held.PendingItems.empty()) return;
    if (quest->IsStageReached(held.Stages.front())) return;
    // Only the next stage may release the current phase. Never batch the
    // prefix up to a later stage, or skip unfinished fragment work.
    for (auto* scene:quest->scenes)
    {
        if (!scene||!scene->isPlaying||scene->currentPhaseIndex>=scene->phases.length) continue;
        auto* phase=scene->phases[scene->currentPhaseIndex];
        if (phase&&IsCheckedByStage(phase->completionConditions,quest,held.Stages.front(),false)&&
            IsPhaseWaitingOnConditions(scene,scene->currentPhaseIndex))
        {ApplyNextHeldStage(quest,held);return;}
    }
}
static void ReleaseUncheckedStages(TESQuest* quest,HeldStages& held) noexcept
{
    if (held.Stages.empty()||!held.PendingItems.empty()) return;
    if (quest->IsStageReached(held.Stages.front())||
        !IsCheckedByPlayingScene(quest,held.Stages.front()))
        ApplyNextHeldStage(quest,held);
}

HeldStages* QuestService::GetHeldStages(uint32_t form,TESQuest* quest) noexcept
{
    auto it=m_heldStages.find(form);
    if (it==m_heldStages.end()) return nullptr;
    auto& held=it.value();
    if (!quest||quest->IsStopped()||(quest->flags&(TESQuest::Completed|TESQuest::Failed))||
        quest->currentInstanceID!=held.Instance||held.WorldTicket!=m_world.GetRunner().WorldTicket()||
        (IsRepeatQuest(quest)&&(held.Targets.empty()||CaptureRepeatTargets(m_world,quest)!=held.Targets)))
    {m_heldStages.erase(it);return nullptr;}
    if (held.Stages.empty()&&held.PendingItems.empty())
    {m_heldStages.erase(it);return nullptr;}
    // A player's local amulet/vision sequence may legitimately take longer
    // than a fragment timeout. Do not lose the actual peer stage while
    // waiting for those native actions. Resume the existing watchdog only
    // once the prerequisite stages have been reached (or the front is done).
    if(held.PendingItems.empty()&&!held.Stages.empty()&&
        QuestRecovery::RequiresLocalPassage(form,held.Stages.front())&&
        QuestRecovery::AwaitingLocalPassage(form,held.Stages.front(),
            quest->IsStageReached(held.Stages.front()),false,
            quest->IsStageReached(40),quest->IsStageReached(50)))
    {
        held.Deadline={};
        return &held;
    }
    if(held.Deadline==StageClock::time_point{})
        held.Deadline=StageClock::now()+std::chrono::seconds(60);
    if (StageClock::now()>=held.Deadline)
    {
        const auto blocked=!held.PendingItems.empty()?held.PendingItems.front():held.Stages.front();
        AbandonMirrorChain(quest,held,blocked,"native fragment/scene wait expired without proof");
        m_heldStages.erase(it);
        return nullptr;
    }
    return &held;
}

void QuestService::OnQuestUpdate(const NotifyQuestUpdate& aUpdate) noexcept
{
    if (aUpdate.Status>NotifyQuestUpdate::QuestStateReport) return;
    if (aUpdate.Status==NotifyQuestUpdate::HomeStateRequest)
    {
        if (RefreshNativeStages(m_world)&&!aUpdate.Id&&!aUpdate.Stage&&!aUpdate.Repeat)
            s_homeStatePending=true;
        return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::HomeStateReport)
    {
        if (RefreshNativeStages(m_world)&&aUpdate.Id&&!aUpdate.Repeat&&
            CityHouseBinding::ValidHomeFact(aUpdate.Id.BaseId,aUpdate.Stage))
        {
            const auto id=ResolveHomeId(m_world.GetModSystem(),aUpdate.Id);
            const bool known=aUpdate.Stage==CityHouseBinding::OwnedCity?CityHouseBinding::Find(id)!=nullptr:
                aUpdate.Stage==CityHouseBinding::OwnedDecoration?NativeHomePurchase::IsFurniture(id):
                NativeHomePurchase::IsPlotQuest(id);
            if (known) s_incomingHouses.try_emplace(id,IncomingHouse{false,StageClock::now()+std::chrono::seconds(30),true});
        }
        return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::HomeConstructionPiece||
        aUpdate.Status==NotifyQuestUpdate::HomeSavedConstructionPiece)
    {
        const bool recovery=aUpdate.Status==NotifyQuestUpdate::HomeSavedConstructionPiece;
        if (RefreshNativeStages(m_world)&&aUpdate.Id&&aUpdate.HomePart&&!aUpdate.Repeat&&
            (recovery?CityHouseBinding::ValidSavedBuildPiece(aUpdate.Id.BaseId,aUpdate.Stage,aUpdate.HomeIndex):
                CityHouseBinding::ValidBuildPiece(aUpdate.Id.BaseId,aUpdate.Stage,aUpdate.HomeIndex)))
        {
            auto& mods=m_world.GetModSystem();
            const auto plot=ResolveHomeId(mods,aUpdate.Id),token=ResolveHomeId(mods,aUpdate.HomePart);
            if (NativeHomePurchase::IsPlotQuest(plot)&&token)
            {
                const NativeHomePurchase::BuildPiece piece{plot,token,aUpdate.Stage,aUpdate.HomeIndex};
                // A genuine new choice supersedes undispatched saved
                // choices for that plot. Saved notices are positive facts,
                // never a stream of historical A -> B -> A selections.
                if (!recovery&&CityHouseBinding::ReversibleBuild(piece.Slot))
                    std::erase_if(s_incomingBuilds,[&](const auto& p){
                        return p.Recovery&&!p.Dispatched&&p.Piece.Plot==plot&&p.Piece.Slot==piece.Slot;
                    });
                const auto duplicate=std::find_if(s_incomingBuilds.begin(),s_incomingBuilds.end(),[&](const auto& p){
                    return p.Piece.Plot==plot&&p.Piece.Slot==piece.Slot&&p.Piece.Index==piece.Index&&
                        p.Piece.Token==piece.Token;
                });
                if ((!recovery&&CityHouseBinding::ReversibleBuild(piece.Slot))||duplicate==s_incomingBuilds.end())
                    s_incomingBuilds.push_back({piece,StageClock::now()+std::chrono::seconds(30),false,recovery});
                else if (!recovery&&duplicate->Recovery&&!duplicate->Dispatched)
                {
                    duplicate->Recovery=false;
                    duplicate->Deadline=StageClock::now()+std::chrono::seconds(30);
                }
            }
        }
        return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::HomeLumberBalance)
    {
        if (RefreshNativeStages(m_world)&&s_lumber.Reported&&s_lumber.Known&&
            aUpdate.HomeTicket==s_lumber.Ticket&&aUpdate.HomeSequence<=s_lumber.Sequence&&
            aUpdate.HomeBalance<=LumberSync::Max&&(aUpdate.Stage==1||aUpdate.Stage==2)&&
            aUpdate.Id&&aUpdate.Id==LumberId(m_world))
            s_lumber.Notice=LumberNotice{aUpdate.HomeBalance,aUpdate.HomeSequence,aUpdate.Stage==2};
        return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::HomeStewardChanged)
    {
        if (RefreshNativeStages(m_world)&&aUpdate.Id&&aUpdate.HomePart&&!aUpdate.Repeat&&
            !aUpdate.HomeIndex&&CityHouseBinding::ValidStewardChange(aUpdate.Id.BaseId,aUpdate.Stage))
        {
            auto& mods=m_world.GetModSystem();
            const auto plot=ResolveHomeId(mods,aUpdate.Id),actor=ResolveHomeId(mods,aUpdate.HomePart);
            if (NativeHomePurchase::IsPlotQuest(plot)&&actor)
                s_incomingAliases[plot]={{plot,actor,aUpdate.Stage},StageClock::now()+std::chrono::seconds(30)};
        }
        return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::HomeResidentPurchased)
    {
        if (RefreshNativeStages(m_world)&&aUpdate.Id&&!aUpdate.Repeat&&
            CityHouseBinding::ValidLiveResident(aUpdate.Id.BaseId,aUpdate.Stage,aUpdate.HomeIndex,bool(aUpdate.HomePart)))
        {
            const auto plot=ResolveHomeId(m_world.GetModSystem(),aUpdate.Id);
            if (NativeHomePurchase::IsPlotQuest(plot))
            {
                const auto key=std::pair{plot,aUpdate.Stage};
                const auto actor=aUpdate.HomePart?ResolveHomeId(m_world.GetModSystem(),aUpdate.HomePart):0;
                if(aUpdate.HomePart&&!actor)return;
                const NativeHomePurchase::ResidentPurchase e{plot,aUpdate.Stage,aUpdate.HomeIndex,actor};
                // Apply already-ready previous purchase before accepting
                // another count for that same property.
                if (auto old=s_incomingResidents.find(key);old!=s_incomingResidents.end())
                {
                    if (old->second.Purchase.Value==e.Value) return;
                    if (e.Kind!=CityHouseBinding::BardResident&&
                        NativeHomePurchase::ReadResident(old->second.Purchase)==CityHouseBinding::ResidentState::Ready)
                        NativeHomePurchase::ApplyResident(old->second.Purchase);
                    s_incomingResidents.erase(old);
                }
                s_incomingResidents.try_emplace(key,PendingResident{e,StageClock::now()+std::chrono::seconds(30)});
            }
        }
        return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::HomeTrophyBuilt)
    {
        if (RefreshNativeStages(m_world)&&aUpdate.Id&&aUpdate.HomePart&&
            !aUpdate.Repeat&&!aUpdate.Stage&&!aUpdate.HomeIndex)
        {
            auto& mods=m_world.GetModSystem();
            const auto base=ResolveHomeId(mods,aUpdate.Id),token=ResolveHomeId(mods,aUpdate.HomePart);
            if (base&&token)
            {
                auto [it,inserted]=s_incomingTrophies.try_emplace(base,NativeHomePurchase::Trophy{base,token});
                if (!inserted&&it->second.Token!=token)
                    Utils::ShowHudMessage("Получены разные варианты трофея; существующий выбор не заменён.");
            }
        }
        return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::HomeStewardPiece)
    {
        if (RefreshNativeStages(m_world)&&aUpdate.Id&&aUpdate.HomePart&&!aUpdate.Repeat&&
            CityHouseBinding::ValidStewardPart(aUpdate.Id.BaseId,aUpdate.Stage,aUpdate.HomeIndex))
        {
            auto& mods=m_world.GetModSystem();
            const auto plot=ResolveHomeId(mods,aUpdate.Id),token=ResolveHomeId(mods,aUpdate.HomePart);
            if (NativeHomePurchase::IsPlotQuest(plot)&&token)
            {
                const auto key=std::tuple{plot,aUpdate.Stage,aUpdate.HomeIndex};
                s_incomingPieces.try_emplace(key,PendingStewardPiece{
                    {plot,token,aUpdate.Stage,aUpdate.HomeIndex},StageClock::now()+std::chrono::seconds(30)});
            }
        }
        return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::HomeStewardOrdered||aUpdate.Status==NotifyQuestUpdate::HomeStewardCompleted)
    {
        if (RefreshNativeStages(m_world)&&aUpdate.Id&&!aUpdate.Repeat&&
            CityHouseBinding::ValidStewardOrder(aUpdate.Id.BaseId,aUpdate.Stage))
        {
            const auto plot=ResolveHomeId(m_world.GetModSystem(),aUpdate.Id);
            if (NativeHomePurchase::IsPlotQuest(plot))
            {
                auto& pending=aUpdate.Status==NotifyQuestUpdate::HomeStewardCompleted?s_incomingStewardDone:s_incomingSteward;
                pending.try_emplace(std::pair{plot,aUpdate.Stage},StageClock::now()+std::chrono::seconds(30));
            }
        }
        return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::HomeRoomChanged)
    {
        if (RefreshNativeStages(m_world)&&aUpdate.Id&&!aUpdate.Repeat)
        {
            const auto cell=ResolveHomeId(m_world.GetModSystem(),aUpdate.Id);
            if (CityHouseBinding::ValidRoom(cell,aUpdate.Stage))
            {
                // Don't dispatch a second replacement over an in-flight
                // native helper. Concurrent conflicting choices remain local.
                auto [it,inserted]=s_incomingRooms.try_emplace(cell,RoomChange{
                    aUpdate.Stage,false,StageClock::now()+std::chrono::seconds(30)});
                if (!inserted&&it->second.Choice!=aUpdate.Stage)
                {
                    if (!it->second.Dispatched) it->second={aUpdate.Stage,false,StageClock::now()+std::chrono::seconds(30)};
                    else Utils::ShowHudMessage("Смена комнаты уже выполняется; получен другой выбор.");
                }
            }
        }
        return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::HomePurchased||aUpdate.Status==NotifyQuestUpdate::HomeFurnished||
        aUpdate.Status==NotifyQuestUpdate::HomePlotPurchased)
    {
        if (RefreshNativeStages(m_world)&&aUpdate.Id&&!aUpdate.Stage&&!aUpdate.Repeat)
        {
            const auto id=ResolveHomeId(m_world.GetModSystem(),aUpdate.Id);
            const bool known=aUpdate.Status==NotifyQuestUpdate::HomePlotPurchased?NativeHomePurchase::IsPlotQuest(id):
                aUpdate.Status==NotifyQuestUpdate::HomePurchased?CityHouseBinding::Find(id)!=nullptr:
                NativeHomePurchase::IsFurniture(id);
            if (known)
            {
                auto [it,inserted]=s_incomingHouses.try_emplace(id,IncomingHouse{false,StageClock::now()+std::chrono::seconds(30)});
                // A genuine live purchase supersedes an unstarted recovery.
                if (!inserted&&!it->second.Dispatched) it->second.Recovery=false;
            }
        }
        return;
    }
    // Recovery reports have their own guarded path: never pass through
    // reward handling, EnsureQuestStarted or the ordinary Started route.
    if (aUpdate.Status==NotifyQuestUpdate::QuestStateReport)
    {
        if (!RefreshNativeStages(m_world)) {m_heldStages.clear();return;}
        if (!aUpdate.Id||!aUpdate.JournalQuest||
            !QuestRecovery::ValidReport(aUpdate.Stage,aUpdate.Targets.c_str(),
                aUpdate.Repeat,aUpdate.LocalStage,aUpdate.RewardCandidate)) return;
        const auto form=m_world.GetModSystem().GetGameId(aUpdate.Id);
        auto* quest=Cast<TESQuest>(TESForm::GetById(form));
        if (!ActiveRecoveryQuest(quest)||static_cast<uint8_t>(quest->type)!=aUpdate.ClientQuestType||
            quest->IsStageReached(aUpdate.Stage)) return;
        const auto prefix=CaptureRecoveryPrefix(m_world,quest,aUpdate.Stage);
        bool waiting=GetHeldStages(form,quest)!=nullptr||StoryTravel::EarlyFallback(form,aUpdate.Stage);
        for (auto* scene:quest->scenes)
            if (scene&&scene->isPlaying) {waiting=true;break;}
        if (!QuestRecovery::CanRestore(true,false,quest->GetStageItemCount(aUpdate.Stage)!=0,
            !prefix.empty()&&prefix==aUpdate.Targets,waiting)) return;
        ScopedQuestOverride _;
        if (!quest->ScriptSetStage(aUpdate.Stage))
            spdlog::warn("STM quest {:X}: native recovery stage {} was not accepted",form,aUpdate.Stage);
        return;
    }
    if (ReceiveReward(m_world,aUpdate)) return;
    if (!RefreshNativeStages(m_world)) {m_heldStages.clear();return;}
    ModSystem& modSystem = World::Get().GetModSystem();
    uint32_t formId = modSystem.GetGameId(aUpdate.Id);
    if (CityHouseBinding::NativeEstateStage(aUpdate.Stage)&&NativeHomePurchase::IsPlotQuest(formId)) return;
    TESQuest* pQuest = Cast<TESQuest>(TESForm::GetById(formId));
    if (!pQuest)
    {
        spdlog::error("Failed to find quest, base id: {:X}, mod id: {:X}", aUpdate.Id.BaseId, aUpdate.Id.ModId);
        return;
    }

    if (!m_world.GetPartyService().IsInParty() || IsNonSyncableQuest(pQuest) ||
        static_cast<uint8_t>(pQuest->type)!=aUpdate.ClientQuestType) return;
    if (aUpdate.Repeat!=IsRepeatQuest(pQuest)) return;
    if (aUpdate.Repeat && (aUpdate.Status!=NotifyQuestUpdate::StageUpdate ||
        pQuest->IsStopped() || (pQuest->flags&(TESQuest::Completed|TESQuest::Failed)) ||
        pQuest->currentInstanceID!=aUpdate.Instance ||
        aUpdate.Targets.empty() || CaptureRepeatTargets(m_world,pQuest)!=aUpdate.Targets))
        return;

    // Do not force stop or replay a completed one-shot quest.
    if (aUpdate.Status==NotifyQuestUpdate::Stopped||
        (pQuest->flags&(TESQuest::Completed|TESQuest::Failed))) return;
    if (aUpdate.Status!=NotifyQuestUpdate::Started&&aUpdate.Status!=NotifyQuestUpdate::StageUpdate) return;
    if (!(aUpdate.Status==NotifyQuestUpdate::Started&&aUpdate.Stage==0) &&
        !IsNativeStageDefined(pQuest,aUpdate.Stage)) return;

    ScopedQuestOverride _;
    // The original amulet trigger and vision end are local native
    // events. A remote start/current-stage packet must not bypass them.
    if (aUpdate.LocalStage||QuestRecovery::LocalPassageStage(formId,aUpdate.Stage)) return;
    if (pQuest->IsStopped())
    {
        if (pQuest->alreadyRun||aUpdate.Repeat||
            pQuest->getState()==TESQuest::State::WaitingPromotion||
            QuestRecovery::RequiresLocalPassage(formId,aUpdate.Stage)) return;
        bool started=false;
        pQuest->EnsureQuestStarted(started,false);
        if (!started||pQuest->IsStopped()||(pQuest->flags&(TESQuest::Completed|TESQuest::Failed))) return;
    }
    if (aUpdate.Status==NotifyQuestUpdate::Started) pQuest->SetActive(true);
    if (pQuest->IsStageReached(aUpdate.Stage)) return;
    if (StageExcludedByLocalBranch(pQuest,aUpdate.Stage)) return;
    // Keep STR's direct native route unless a real local scene checks this
    // stage or there is already a scene-dependent chain. No fragment gate
    // or geometry classification for ordinary stage packets.
    if (!CanMirrorPassage(pQuest,aUpdate.Stage)||GetHeldStages(formId,pQuest)||
        IsCheckedByPlayingScene(pQuest,aUpdate.Stage))
        HoldStage(pQuest,aUpdate.Stage);
    else if (StoryTravel::EarlyFallback(formId,aUpdate.Stage))
    {
        // Use the ordinary original QF, immediately. Only subsequent
        // incoming stages wait for its real completion notification.
        HoldStage(pQuest,aUpdate.Stage);
        if (auto* held=GetHeldStages(formId,pQuest)) ApplyNextHeldStage(pQuest,*held);
    }
    else
    {
        const bool accepted=pQuest->ScriptSetStage(aUpdate.Stage);
        RuntimeDiagnostics::RecordLazy("quest_stage_native",[&]{return fmt::format(
            "base={} mod={} form={} instance={} stage={} accepted={}",aUpdate.Id.BaseId,aUpdate.Id.ModId,
            formId,pQuest->currentInstanceID,aUpdate.Stage,accepted);});
        if(!accepted)spdlog::warn("STM quest {:X}: native stage {} was not accepted",formId,aUpdate.Stage);
    }

}

void QuestService::NotifyOverlayOfQuestUpdate(uint32_t aFormId) noexcept
{
    if (!m_world.GetTransport().IsOnline())
        return;

    // Nobody around to party with, or the invite toast already prompts the player to join one.
    const auto remotePlayerView = m_world.view<PlayerComponent, RemoteComponent>();
    if (m_world.GetPartyService().HasPendingInvitations() || remotePlayerView.begin() == remotePlayerView.end())
        return;

    TESQuest* pQuest = Cast<TESQuest>(TESForm::GetById(aFormId));
    if (!pQuest || IsNonSyncableQuest(pQuest))
        return;

    // Hidden background quests and minor misc tasks are too noisy to prompt about
    if (pQuest->type == TESQuest::Type::None || pQuest->type == TESQuest::Type::Miscellaneous)
        return;

    if (auto* app=m_world.GetOverlayService().GetOverlayApp())
        app->ExecuteAsync("questUpdated");
}

bool QuestService::StopQuest(uint32_t aformId)
{
    TESQuest* pQuest = Cast<TESQuest>(TESForm::GetById(aformId));
    if (pQuest)
    {
        pQuest->SetActive(false);
        pQuest->SetStopped();
        return true;
    }

    return false;
}

static constexpr std::array kNonSyncableQuestIds = std::to_array<uint32_t>({
    0x2BA16,   // Werewolf transformation quest
    0x20071D0, // Vampire transformation quest
    0x3AC44,   // MS13BleakFallsBarrowLeverScene
    // 0xFE014801,  // Unknown dynamic ID, kept as note, maybe lookup correct ID this game?
    0xF2593, // Skill experience quest
    CityHouseBinding::Quest, // exact paid house QF result, never generic location-dependent stage 10
    0x750BA, // DialogueFollower: personal native alias, never remotely hire/dismiss
    0x47AE6  // DGIntimidateQuest: native nonlethal encounter on its actual participant
});

bool QuestService::IsNonSyncableQuest(TESQuest* apQuest)
{
    // Quests with no quest stages are never synced. Most TESQues::Type:: quests should
    // be synced, including Type::None and Type::Miscellaneous, but there are a few
    // known exceptions that should be excluded that are in the table.
    return    apQuest->stages.Empty() 
           || std::find(kNonSyncableQuestIds.begin(), kNonSyncableQuestIds.end(), apQuest->formID) != kNonSyncableQuestIds.end();
}

void QuestService::DebugDumpQuests()
{
    auto& quests = ModManager::Get()->quests;
    for (TESQuest* pQuest : quests)
        spdlog::info("{:X}|{}|{}|{}", pQuest->formID, (uint8_t)pQuest->type, pQuest->priority, pQuest->idName.AsAscii());
}
