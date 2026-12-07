#include <TiltedOnlinePCH.h>

#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/PartyLeftEvent.h>
#include <Events/UpdateEvent.h>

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
    for (auto* raw:aliases)
    {
        auto* alias=static_cast<NativeQuestAlias*>(raw);
        if (!alias || alias->Owner!=quest) return {};
        const auto* type=alias->QType().AsAscii();
        if (!type) return {};
        TESForm* form=nullptr;
        char kind{};
        if (std::string_view(type)=="Ref")
        {
            if (alias->FillType==1) continue; // same fixed reference definition
            kind='r';
            form=quest->GetAliasedRef(alias->Id);
        }
        else if (std::string_view(type)=="Loc")
        {
            kind='l';
            const auto* method=world.ctx().at<PapyrusService>().Get("LocationAlias","GetLocation");
            auto* vm=GameVM::Get();
            if (!method || !vm || !vm->virtualMachine) return {};
            form=PapyrusFunction<TESForm*,NativeQuestAlias>(method)(alias);
        }
        else return {};
        if (!form)
        {
            if (!(alias->Flags&2u)) return {};
            continue;
        }
        if (kind=='r' && form->formID==0x14) continue;
        GameId id{};
        if (form->formID>=0xff000000 || !world.GetModSystem().GetServerModId(form->formID,id) || !id)
            return {};
        if (!targets.emplace(alias->Id,std::string(1,kind)+":"+std::to_string(id.LogFormat())).second)
            return {};
    }
    std::string result;
    for (const auto& [id,value]:targets)
    {
        result+=std::to_string(id)+":"+value+";";
        if (result.size()>2048) return {};
    }
    return result.c_str();
}

static bool IsRepeatQuest(const TESQuest* quest)
{
    return !(quest->flags & TESQuest::RunOnce);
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
    if (!item||player.GetItemCountInInventory(item)!=1) return false;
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
    for (auto* e:*changes->entries)
    {
        if (!e||!e->form||e->form!=item) continue;
        if (e->IsQuestObject()) return false;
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
    return true;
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
        SendReward(world,copy,RequestQuestUpdate::RewardKept,msg.RewardToken,s_rewardOwn);
        s_rewardCopies.erase(it);
    }
    else if (msg.Status==NotifyQuestUpdate::RewardRemove&&msg.RewardPlayer==s_rewardPeer)
    {
        auto* player=PlayerCharacter::Get();
        auto* form=Cast<TESBoundObject>(TESForm::GetById(item));
        if (player&&form&&ValidCopy(world,copy))
            player->RemoveItem(form,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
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
    HideRewardPrompt(world);
    if ((player!=s_rewardOwn&&player!=s_rewardPeer)||it==s_rewardCopies.end()||
        !ValidCopy(world,it->second)||it->second.ReportedToken!=token) return;
    SendReward(world,it->second,RequestQuestUpdate::RewardChoose,token,player);
}

using HeldStages = QuestService::HeldStages;

static void ReleaseStagesForWaitingPhases(TESQuest* apQuest, HeldStages& aHeld) noexcept;
static void ReleaseUncheckedStages(TESQuest* apQuest, HeldStages& aHeld) noexcept;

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
            ReleaseStagesForWaitingPhases(pQuest, *pHeld);
            ReleaseUncheckedStages(pQuest, *pHeld);
        }
    }
}

void QuestService::OnDisconnected(const DisconnectedEvent&) noexcept
{
    ResetRewards(m_world);
    m_heldStages.clear();
}

void QuestService::OnPartyLeft(const PartyLeftEvent&) noexcept
{
    ResetRewards(m_world);
    m_heldStages.clear();
}

BSTEventResult QuestService::OnEvent(const TESQuestStartStopEvent* apEvent, const EventDispatcher<TESQuestStartStopEvent>*)
{
    if (ScopedQuestOverride::IsOverriden())
        return BSTEventResult::kOk;

    // The quest only failed to start here (e.g. a required alias didn't fill), others may be running it
    if (apEvent->started && apEvent->failed)
        return BSTEventResult::kOk;

    if (!m_world.Get().GetPartyService().IsInParty())
    {
        if (apEvent->started)
            NotifyOverlayOfQuestUpdate(apEvent->formId);
        return BSTEventResult::kOk;
    }

    spdlog::info("Quest start/stop event: {:X}", apEvent->formId);

    if (TESQuest* pQuest = Cast<TESQuest>(TESForm::GetById(apEvent->formId)))
    {
        if (IsNonSyncableQuest(pQuest))
            return BSTEventResult::kOk;
     
        if (pQuest->type == TESQuest::Type::None || pQuest->type == TESQuest::Type::Miscellaneous)
        {
            // Perhaps redundant, but necessary. We need the logging and
            // the lambda coming up is queued and runs later
            GameId Id;
            auto& modSys = m_world.GetModSystem();
            if (modSys.GetServerModId(pQuest->formID, Id))
            {
                spdlog::info(__FUNCTION__ ": queuing type none/misc quest gameId {:X} questStage {} questStatus {} questType {} formId {:X} name {}",
                             Id.LogFormat(),  pQuest->currentStage, pQuest->IsStopped() ? RequestQuestUpdate::Stopped : RequestQuestUpdate::Started,
                             static_cast<std::underlying_type_t<TESQuest::Type>>(pQuest->type), 
                             pQuest->formID, pQuest->fullName.value.AsAscii());
            }
        }
        
        m_world.GetRunner().Queue(
            [this, formId = pQuest->formID, stageId = pQuest->currentStage, stopped = !apEvent->started, type = pQuest->type, instance=pQuest->currentInstanceID]()
            {
                if (!m_world.GetPartyService().IsInParty()) return;
                auto* quest=Cast<TESQuest>(TESForm::GetById(formId));
                if (!quest || quest->currentInstanceID!=instance) return;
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
    if (ScopedQuestOverride::IsOverriden())
        return BSTEventResult::kOk;

    if (!m_world.Get().GetPartyService().IsInParty())
    {
        NotifyOverlayOfQuestUpdate(apEvent->formId);
        return BSTEventResult::kOk;
    }

    spdlog::info("Quest stage event: {:X}, stage: {}", apEvent->formId, apEvent->stageId);

    // there is no reason to even fetch the quest object, since the event provides everything already....
    if (TESQuest* pQuest = Cast<TESQuest>(TESForm::GetById(apEvent->formId)))
    {
        if (IsNonSyncableQuest(pQuest))
            return BSTEventResult::kOk;

        if (pQuest->type == TESQuest::Type::None || pQuest->type == TESQuest::Type::Miscellaneous)
        {
            // Perhaps redundant, but necessary. We need the logging and
            // the lambda coming up is queued and runs later
            GameId Id;
            auto& modSys = m_world.GetModSystem();
            if (modSys.GetServerModId(pQuest->formID, Id))
            {
                spdlog::info(__FUNCTION__ ": queuing type none/misc quest gameId {:X} questStage {} questStatus {} questType {} formId {:X} name {}",
                             Id.LogFormat(), pQuest->currentStage,
                             RequestQuestUpdate::StageUpdate,
                             static_cast<std::underlying_type_t<TESQuest::Type>>(pQuest->type),
                             pQuest->formID, pQuest->fullName.value.AsAscii());
            }
        }

        m_world.GetRunner().Queue(
            [this, formId = apEvent->formId, stageId = apEvent->stageId, type = pQuest->type, instance=pQuest->currentInstanceID]()
            {
                if (!m_world.GetPartyService().IsInParty()) return;
                auto* quest=Cast<TESQuest>(TESForm::GetById(formId));
                if (!quest || quest->currentInstanceID!=instance) return;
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
                    update.RewardCandidate=stageId&&(quest->flags&TESQuest::RunOnce)&&
                        !(quest->flags&TESQuest::AllowRepeatStages)&&quest->GetStageItemCount(stageId)==1;
                    update.JournalQuest=InPlayerJournal(formId);
                    update.Repeat=IsRepeatQuest(quest);
                    update.Instance=update.Repeat?instance:0;
                    if (update.Repeat)
                    {
                        update.Targets=CaptureRepeatTargets(m_world,quest);
                        if (update.Targets.empty()) return;
                    }
                    m_world.GetTransport().Send(update);
                }
            });
    }

    return BSTEventResult::kOk;
}

BSTEventResult QuestService::OnEvent(const TESQuestStageItemDoneEvent* apEvent, const EventDispatcher<TESQuestStageItemDoneEvent>*)
{
    // Sent once the fragment of one of the stage's log entries has run, usually from a script thread
    auto* quest=Cast<TESQuest>(TESForm::GetById(apEvent->formId));
    const auto instance=quest?quest->currentInstanceID:0;
    const bool hasQuest=quest!=nullptr;
    m_world.GetRunner().Queue(
        [this, questFormId = apEvent->formId, stage = apEvent->stageId, instance,hasQuest]()
        {
            if (hasQuest) RewardFragmentDone(questFormId,stage,instance);
            auto it = m_heldStages.find(questFormId);
            if (it == m_heldStages.end())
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
// also whether it changes the check's result at all, or the check is on the same or a later stage.
static bool IsCheckedByStage(const TESCondition& acConditions, TESQuest* apQuest, uint16_t aStage, bool aOrChecksLater) noexcept
{
    for (const TESConditionItem* pItem = acConditions.pHead; pItem; pItem = pItem->pNext)
    {
        if (pItem->UsesGlobal() || pItem->params[0] != apQuest)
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
            const uint16_t cStage = static_cast<uint16_t>(reinterpret_cast<uintptr_t>(pItem->params[1]));
            checkedStage = cStage;
            if (cStage == aStage)
            {
                before = Compare(cOpCode, 0.f, pItem->comparisonValue);
                after = Compare(cOpCode, 1.f, pItem->comparisonValue);
            }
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
        if (apScene->owningQuest && apScene->owningQuest->GetAliasedRef(pAction->actorId) == PlayerCharacter::Get())
            continue;

        return false;
    }

    return true;
}

// Whether a phase the playing scenes have yet to finish checks the stage or a later one, or checks differently with it
// (a phase waiting on GetStage == N). Scenes that only end or repeat on it don't count (MQ105's sprint trial).
static bool IsCheckedByPlayingScene(TESQuest* apQuest, uint16_t aStage) noexcept
{
    for (BGSScene* pScene : apQuest->scenes)
    {
        if (!pScene)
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

void QuestService::HoldStage(TESQuest* apQuest, uint16_t aStage) noexcept
{
    auto& held=m_heldStages[apQuest->formID];
    if (held.Instance!=apQuest->currentInstanceID)
        held={};
    held.Instance=apQuest->currentInstanceID;
    if (IsRepeatQuest(apQuest))
        held.Targets=CaptureRepeatTargets(m_world,apQuest);
    Vector<uint16_t>& stages = held.Stages;
    auto it = std::lower_bound(stages.begin(), stages.end(), aStage);
    if (it == stages.end() || *it != aStage)
        stages.insert(it, aStage);

    spdlog::info("Holding member quest stage {} for {:X} until no playing scene of it checks it", aStage, apQuest->formID);
}

static void ApplyHeldStages(TESQuest* apQuest, HeldStages& aHeld, size_t aCount) noexcept
{
    ScopedQuestOverride _;

    // In order, a later stage's scripts can rely on the earlier ones
    for (size_t i = 0; i < aCount; ++i)
    {
        // A scene the fragments start only plays once they've run, and the next stage may be what it waits on. Each log
        // entry reports when its fragment is done.
        const uint16_t cStage = aHeld.Stages[i];
        if (apQuest->ScriptSetStage(cStage))
            aHeld.PendingItems.insert(aHeld.PendingItems.end(), apQuest->GetStageItemCount(cStage), cStage);
    }

    aHeld.Stages.erase(aHeld.Stages.begin(), aHeld.Stages.begin() + aCount);
}

static void ReleaseStagesForWaitingPhases(TESQuest* apQuest, HeldStages& aHeld) noexcept
{
    // A phase whose own actions are done and whose completion conditions want a held stage only moves on with it.
    // Release up to the first stage that does it, the leader's scene then carries on at its own pace.
    for (BGSScene* pScene : apQuest->scenes)
    {
        if (aHeld.Stages.empty())
            break;

        if (!pScene || !pScene->isPlaying || pScene->currentPhaseIndex >= pScene->phases.length)
            continue;

        BGSScenePhase* pPhase = pScene->phases[pScene->currentPhaseIndex];
        if (!pPhase)
            continue;

        // Conditions first, they rarely mention a held stage and are cheaper than walking the phase's actions
        const auto cStageIt = std::find_if(
            aHeld.Stages.begin(), aHeld.Stages.end(),
            [&](uint16_t aStage) { return IsCheckedByStage(pPhase->completionConditions, apQuest, aStage, false); });
        if (cStageIt == aHeld.Stages.end() || !IsPhaseWaitingOnConditions(pScene, pScene->currentPhaseIndex))
            continue;

        spdlog::info(
            "Releasing held member quest stages for {:X} up to {}, scene {:X} phase {} waits on it", apQuest->formID, *cStageIt, pScene->formID,
            pScene->currentPhaseIndex);
        ApplyHeldStages(apQuest, aHeld, cStageIt - aHeld.Stages.begin() + 1);
    }
}

// Applies held stages in order while no playing scene checks the next one, e.g. once the scenes that did have ended.
// Waits for the fragments of the stages it applied first.
static void ReleaseUncheckedStages(TESQuest* apQuest, HeldStages& aHeld) noexcept
{
    while (!aHeld.Stages.empty() && aHeld.PendingItems.empty() && !IsCheckedByPlayingScene(apQuest, aHeld.Stages.front()))
    {
        spdlog::info("Applying held member quest stage {} for {:X}, no playing scene checks it", aHeld.Stages.front(), apQuest->formID);
        ApplyHeldStages(apQuest, aHeld, 1);
    }
}

HeldStages* QuestService::GetHeldStages(uint32_t aQuestFormId, TESQuest* apQuest) noexcept
{
    auto it = m_heldStages.find(aQuestFormId);
    if (it == m_heldStages.end())
        return nullptr;

    // Setting a stage on a stopped quest starts it again, and scenes also end because their quest stopped
    HeldStages& held = it.value();
    if (!apQuest || apQuest->IsStopped() || apQuest->currentInstanceID!=held.Instance ||
        (!held.Targets.empty() && CaptureRepeatTargets(m_world,apQuest)!=held.Targets))
    {
        if (!held.Stages.empty())
            spdlog::info("Dropping held member quest stages for {:X}, quest stopped or missing", aQuestFormId);

        m_heldStages.erase(it);
        return nullptr;
    }

    // Reached by the leader's own scripts in the meantime
    std::erase_if(
        held.Stages,
        [apQuest](uint16_t aStage)
        {
            if (!apQuest->IsStageReached(aStage))
                return false;

            spdlog::info("Dropping held member quest stage {} for {:X}, already reached here", aStage, apQuest->formID);
            return true;
        });

    if (held.Stages.empty() && held.PendingItems.empty())
    {
        m_heldStages.erase(it);
        return nullptr;
    }

    return &held;
}

void QuestService::OnQuestUpdate(const NotifyQuestUpdate& aUpdate) noexcept
{
    if (ReceiveReward(m_world,aUpdate)) return;
    ModSystem& modSystem = World::Get().GetModSystem();
    uint32_t formId = modSystem.GetGameId(aUpdate.Id);
    TESQuest* pQuest = Cast<TESQuest>(TESForm::GetById(formId));
    if (!pQuest)
    {
        spdlog::error("Failed to find quest, base id: {:X}, mod id: {:X}", aUpdate.Id.BaseId, aUpdate.Id.ModId);
        return;
    }

    if (!m_world.GetPartyService().IsInParty() || IsNonSyncableQuest(pQuest)) return;
    if (aUpdate.Repeat!=IsRepeatQuest(pQuest)) return;
    if (aUpdate.Repeat && (aUpdate.Status!=NotifyQuestUpdate::StageUpdate ||
        pQuest->IsStopped() || pQuest->currentInstanceID!=aUpdate.Instance ||
        aUpdate.Targets.empty() || CaptureRepeatTargets(m_world,pQuest)!=aUpdate.Targets))
        return;

    // A native stop is not proof that the other client's completion fragment
    // has run. Leave that client's quest and any pending scene work intact.
    if (aUpdate.Status==NotifyQuestUpdate::Stopped) return;
    if (!aUpdate.Repeat && (pQuest->flags & TESQuest::Completed)) return;

    if (aUpdate.Status == NotifyQuestUpdate::StageUpdate && pQuest->IsStageReached(aUpdate.Stage))
    {
        spdlog::info("Remote quest {:X} already reached stage {}, current stage: {}", formId, aUpdate.Stage, pQuest->currentStage);
        return;
    }

    // A member stage the leader's playing scene checks can push it past its own scripts (a phase ending before its lines
    // and scripts ran), so hold it, and the stages after it, until the scene gets there or reaches it itself.
    const bool cIsLeaderStage = aUpdate.Status == NotifyQuestUpdate::StageUpdate && (aUpdate.Repeat || m_world.GetPartyService().IsLeader());
    HeldStages* pHeld = cIsLeaderStage ? GetHeldStages(formId, pQuest) : nullptr;
    if (cIsLeaderStage && (pHeld || IsCheckedByPlayingScene(pQuest, aUpdate.Stage)))
    {
        HoldStage(pQuest, aUpdate.Stage);
        return;
    }

    if (pQuest->type == TESQuest::Type::None || pQuest->type == TESQuest::Type::Miscellaneous)
    {
        spdlog::info(__FUNCTION__ ": receiving type none/misc quest update gameId {:X} questStage {} questStatus {} questType {} formId {:X} name {}",
                     aUpdate.Id.LogFormat(), aUpdate.Stage, aUpdate.Status,
                     aUpdate.ClientQuestType, formId, pQuest->fullName.value.AsAscii());
    }

    // The quest events fire synchronously while the stage is set, don't send them back
    ScopedQuestOverride _;

    bool bResult = false;
    switch (aUpdate.Status)
    {
    case NotifyQuestUpdate::Started:
    {
        // Stage zero can already be reported as reached on an unstarted quest.
        // Start through the native API, without force, before selecting it.
        if (pQuest->IsStopped())
        {
            if (pQuest->alreadyRun) break;
            bool started=false;
            pQuest->EnsureQuestStarted(started,false);
            if (!started || pQuest->IsStopped()) break;
        }
        bResult=pQuest->IsStageReached(aUpdate.Stage) || pQuest->ScriptSetStage(aUpdate.Stage);
        if (bResult) pQuest->SetActive(true);
        spdlog::info("Remote quest started: {:X}, stage: {}", formId, aUpdate.Stage);
        break;
    }
    case NotifyQuestUpdate::StageUpdate:
        if (pQuest->IsStopped() && pQuest->alreadyRun) break;
        bResult=pQuest->IsStageReached(aUpdate.Stage) || pQuest->ScriptSetStage(aUpdate.Stage);
        spdlog::info("Remote quest stage requested: {:X}, stage: {}, reached: {}", formId, aUpdate.Stage,bResult);
        break;
    case NotifyQuestUpdate::Stopped:
        break; // native completion/stop stays local
    default: break;
    }

    if (!bResult)
        spdlog::error("Failed to update the client quest state, quest: {:X}, stage: {}, status: {}", formId, aUpdate.Stage, aUpdate.Status);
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

    m_world.GetOverlayService().GetOverlayApp()->ExecuteAsync("questUpdated");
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
