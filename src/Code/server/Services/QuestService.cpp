#include <GameServer.h>
#include <Components.h>

#include <World.h>
#include <Services/QuestService.h>
#include <Services/CampaignAccess.h>
#include <TradeProperties.h>
#include <QuestPickupPermit.h>
#include <UniqueQuestReward.h>
#include <KeywordQuestReward.h>
#include <QuestPhysicalStage.h>
#include <QuestRunMember.h>
#include <HomeCityPurchase.h>
#include <HomeEstateConstruction.h>
#include <sstream>
#include <Messages/RequestInventoryChanges.h>

#include <Messages/RequestQuestUpdate.h>
#include <Messages/RequestCampaignPull.h>
#include <Messages/NotifyQuestUpdate.h>

#include <Setting.h>
namespace
{
Console::Setting bEnableMiscQuestSync{"Gameplay:bEnableMiscQuestSync", "(Experimental) Syncs miscellaneous quests when possible", false};

using QuestRun = PartyService::Party::QuestRun;

bool ValidQuestTargets(std::string_view value)
{
    if (value.empty()) return true;
    if (value.size()>2048) return false;
    uint32_t previous{};
    bool first=true;
    while (!value.empty())
    {
        const auto end=value.find(';');
        if (end==std::string_view::npos) return false;
        const auto entry=value.substr(0,end);
        const auto colon=entry.find(':');
        uint32_t id{};
        if (colon==std::string_view::npos || !TradeProperties::Number(entry.substr(0,colon),id) ||
            (!first&&id<=previous) || colon+3>=entry.size() || entry[colon+2]!=':') return false;
        const char kind=entry[colon+1];
        const auto key=entry.substr(colon+3);
        if (kind!='r'&&kind!='l') return false;
        const auto form=TradeProperties::DecodeForm(key);
        if (!form||!form->Valid()||form->Encode()!=key) return false;
        first=false;previous=id;value.remove_prefix(end+1);
    }
    return !first;
}

bool AdvanceQuestRun(QuestRun& run, NotifyQuestUpdate& notify, bool completedRunOnce=false)
{
    if (run.CompletedRunOnce) return false;
    const std::string targets(notify.Targets.data(),notify.Targets.size());
    if (!ValidQuestTargets(targets)) return false;
    const bool newRun=run.Stopped&&notify.Status==NotifyQuestUpdate::Started;
    const bool hasRun=run.Started||!run.OrderedStages.empty()||run.Stopped;
    if (hasRun&&!newRun&&run.Targets!=targets) return false;
    if (completedRunOnce && (notify.Status!=NotifyQuestUpdate::Stopped || run.Generation!=1 ||
        (!run.Started && run.Stages.empty()))) return false;
    switch (notify.Status)
    {
    case NotifyQuestUpdate::Started:
        if (run.Started && !run.Stopped)
            return false;
        if (run.Stopped)
        {
            if (run.Generation == UINT32_MAX) return false;
            ++run.Generation;
        }
        run.Targets=targets;
        run.Started = true;
        run.Stopped = false;
        return true;
    case NotifyQuestUpdate::StageUpdate:
        if (run.Stopped || !run.Stages.insert(notify.Stage).second)
            return false;
        run.Targets=targets;
        run.OrderedStages.push_back(notify.Stage);
        return true;
    case NotifyQuestUpdate::Stopped:
        if (run.Stopped) return false;
        run.Stopped = true;
        run.Started = false;
        run.CompletedRunOnce = completedRunOnce;
        if (!completedRunOnce)
        {
            run.Stages.clear();
            run.OrderedStages.clear();
        }
        return true;
    default:
        return false;
    }
}

std::string QuestKey(World& world, const GameId& id)
{
    const auto& mods = world.ctx().at<ModsComponent>();
    for (const auto* list : {&mods.GetStandardMods(), &mods.GetLiteMods()})
        for (const auto& [name, entry] : *list)
            if (entry.id == id.ModId)
            {
                std::string plugin(name.begin(), name.end());
                for (auto& c : plugin)
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                const TradeProperties::FormKey key{plugin, id.BaseId};
                return key.Valid() ? key.Encode() : std::string{};
            }
    return {};
}

bool RestoreQuestRun(const CampaignJournal::Journal& journal, const std::string& key, QuestRun& run,
    std::string_view scope={})
{
    if (key.empty() || !journal.Ready()) return false;
    QuestRun restored;
    for (const auto& op : journal.Operations())
    {
        const bool completed=op.Kind=="quest-completed-v1";
        const bool binding=op.Kind=="quest-binding-v1";
        if (!completed && !binding && !QuestPhysicalStage::IsProgress(op.Kind)) continue;
        std::istringstream row(op.Payload);
        std::string form, extra;
        if (!(row >> form)) return false;
        if (form != QuestRunMember::RecordKey(key,scope)) continue;
        uint32_t generation{}, status{}, stage{}, type{};
        uint64_t character{};
        if (!(row >> generation >> status >> stage >> type >> character) ||
            !character || status > NotifyQuestUpdate::Stopped || stage > UINT16_MAX || type > UINT8_MAX)
            return false;
        std::string targets;
        std::optional<uint32_t> instance;
        if (!QuestRunMember::ReadTail(row,targets,instance)||!ValidQuestTargets(targets)) return false;
        if (targets!=scope) continue;
        if (binding)
        {
            if (!instance||restored.Stopped||restored.Generation!=generation||
                (!restored.Started&&restored.OrderedStages.empty())||restored.Targets!=targets||
                !QuestRunMember::Remember(restored.Members,character,generation,*instance)) return false;
            continue;
        }
        NotifyQuestUpdate event{};
        event.Targets=targets.c_str();
        event.Status = static_cast<uint8_t>(status);
        event.Stage = static_cast<uint16_t>(stage);
        event.ClientQuestType = static_cast<uint8_t>(type);
        if (!AdvanceQuestRun(restored, event, completed) || restored.Generation != generation)
            return false;
        if (instance&&!QuestRunMember::Remember(restored.Members,character,generation,*instance)) return false;
    }
    run = std::move(restored);
    return true;
}

bool StoreQuestRun(CampaignJournal::Journal& journal, const std::string& key,
                   uint64_t character, const QuestRun& run, const NotifyQuestUpdate& event,
                   std::optional<uint32_t> instance,bool bindingOnly=false,bool deferred=false,bool unconfirmed=false,
                   CampaignJournal::Result* outcome=nullptr)
{
    using Result=CampaignJournal::Result;
    if (outcome) *outcome=Result::Invalid;
    if (!character || key.empty()) return false;
    const auto head = journal.Current();
    auto payload = QuestRunMember::RecordKey(key,run.Targets) + " " + std::to_string(run.Generation) + " " +
        std::to_string(event.Status) + " " + std::to_string(event.Stage) + " " +
        std::to_string(event.ClientQuestType) + " " + std::to_string(character);
    if (!run.Targets.empty()) payload+=" "+run.Targets;
    if (instance) payload+=" @"+std::to_string(*instance);
    const auto kind=bindingOnly?"quest-binding-v1":run.CompletedRunOnce?"quest-completed-v1":
        unconfirmed?QuestPhysicalStage::LocalProgressKind:"quest-progress-v1";
    CampaignJournal::Operation op{"quest-progress-" + std::to_string(head.Revision + 1),std::string(kind),payload};
    const bool background=deferred&&!bindingOnly&&!run.CompletedRunOnce&&!unconfirmed;
    const auto result=background?journal.AppendDeferred(head,op):journal.Append(head,op);
    if (outcome) *outcome=result;
    return result==(background?Result::Accepted:Result::Committed);
}

bool CanRecordQuestPickup(const QuestRun& run,bool initialEvidence,int32_t count)
{
    if (run.Generation!=1||run.Stopped||run.CompletedRunOnce||count!=1) return false;
    return run.Started||!run.OrderedStages.empty()||initialEvidence;
}

enum class QuestItemDecision { Record, Duplicate, Reject, Copy, ConsumeCopy };

// The original pickup fixes the shared reference and its authoritative holder.
// A second native pickup is evidence of an engine-side replica conflict, not
// another shared item or a grant. Only an identified actual holder may spend it.
QuestItemDecision QuestItemChange(const std::vector<CampaignJournal::Operation>& ops,
    const std::string& prefix,const std::string& payload,bool consumed)
{
    const auto separator=payload.rfind(' ');
    if (separator==std::string::npos || separator<prefix.size()) return QuestItemDecision::Reject;
    const auto identity=payload.substr(0,separator+1);
    std::string original;
    bool copy=false,spent=false;
    for (const auto& op:ops)
    {
        if (!op.Payload.starts_with(prefix)) continue;
        if (op.Kind=="quest-pickup-v1")
        {
            if (!op.Payload.starts_with(identity) || (!original.empty() && original!=op.Payload))
                return QuestItemDecision::Reject;
            original=op.Payload;
        }
        else if (op.Kind=="quest-copy-v1")
        {
            if (original.empty() || !op.Payload.starts_with(identity) || op.Payload==original)
                return QuestItemDecision::Reject;
            if (op.Payload==payload) copy=true;
        }
        else if (op.Kind=="quest-consumed-v1")
        {
            if (original.empty() || op.Payload!=original) return QuestItemDecision::Reject;
            spent=true;
        }
        else if (op.Kind=="quest-consumed-v2")
        {
            if (original.empty() || !op.Payload.starts_with(identity) || op.Payload==original)
                return QuestItemDecision::Reject;
            const auto recorded=std::any_of(ops.begin(),ops.end(),[&](const auto& candidate) {
                return candidate.Kind=="quest-copy-v1" && candidate.Payload==op.Payload;
            });
            if (!recorded) return QuestItemDecision::Reject;
            spent=true;
        }
    }
    if (original.empty()) return consumed?QuestItemDecision::Reject:QuestItemDecision::Record;
    if (payload==original) return consumed&&!spent?QuestItemDecision::Record:QuestItemDecision::Duplicate;
    if (copy) return consumed&&!spent?QuestItemDecision::ConsumeCopy:QuestItemDecision::Duplicate;
    if (consumed) return QuestItemDecision::Reject;
    return QuestItemDecision::Copy;
}

// A player who has independently accepted this quest may have missed earlier
// shared stages (e.g. because the unique pickup happened before acceptance).
// Offer them through the existing native quest path; never replay another run
// or force a completed quest to start on the basis of old history alone.
void OfferKnownStages(Player& player, const PartyService::Party& party,
                      const QuestRun& run, const NotifyQuestUpdate& notice)
{
    if ((run.Stopped && !run.CompletedRunOnce) || run.OrderedStages.empty()) return;
    auto speaker = party.LeaderPlayerId;
    if (speaker == player.GetId())
        for (auto* member : party.Members)
            if (member != &player) { speaker = member->GetId(); break; }
    if (speaker == player.GetId()) return;
    NotifyQuestUpdate update{};
    update.Id = notice.Id;
    update.ClientQuestType = notice.ClientQuestType;
    update.Status = NotifyQuestUpdate::StageUpdate;
    update.Speaker = speaker;
    update.SharedRun = run.Generation;
    update.Targets=run.Targets.c_str();
    update.CheckInstance=notice.CheckInstance;
    update.ExpectedInstance=notice.ExpectedInstance;
    for (auto stage : run.OrderedStages)
    {
        update.Stage = stage;
        player.Send(update);
    }
}

// A native event in the current connection is not a historical offer.
// Use STR's existing party run to deduplicate; forward local-only
// observations as local barriers, not as instructions to set a stage.
bool ObserveLiveOnlyStage(QuestRun& run,const RequestQuestUpdate& message,
    NotifyQuestUpdate& notice,uint64_t character,const std::set<uint64_t>& participants)
{
    if (!character||!participants.contains(character)||run.CompletedRunOnce) return false;
    notice.Status=message.Status;
    const bool repeat=message.BindInstance;
    if (repeat)
    {
        const std::string targets(message.Targets.data(),message.Targets.size());
        if (message.CompletedRunOnce||!ValidQuestTargets(targets)||
            (run.Members.empty()&&(run.Started||run.Stopped||!run.OrderedStages.empty()))||
            (!run.Members.empty()&&run.Targets!=targets)) return false;
        if (message.Status==RequestQuestUpdate::Started)
        {
            // Bind an observed local start, never choose aliases remotely.
            if (message.ExpectedRun||!QuestRunMember::Admit(run.Members,character,run.Generation,
                message.Instance,run.Stopped,true,false,false,!targets.empty())) return false;
            auto next=run;
            if ((!next.Started||next.Stopped)&&!AdvanceQuestRun(next,notice)) return false;
            if (!QuestRunMember::Remember(next.Members,character,next.Generation,message.Instance)) return false;
            if (next.Generation!=run.Generation) next.LiveLocalStages.clear();
            run=std::move(next);
            return false;
        }
        if (run.Stopped||!run.Started||
            (message.ExpectedRun&&message.ExpectedRun!=run.Generation)||
            !QuestRunMember::Bound(run.Members,character,run.Generation,message.Instance)) return false;
    }
    else if (message.ExpectedRun||!message.Targets.empty()||run.Generation!=1||
        !run.Targets.empty()||!run.Members.empty()||run.Stopped) return false;
    if (message.Status==RequestQuestUpdate::Started)
    {
        if (!AdvanceQuestRun(run,notice)) return false;
        // A fresh start is permission to use Skyrim's normal start, not
        // permission to replay the sender's current stage or its effects.
        notice.Stage=0;
        notice.Delivery=NotifyQuestUpdate::DeliveryKind::LiveWithoutHistory;
        return participants.size()==2;
    }
    if (message.Status==RequestQuestUpdate::Stopped)
    {
        if (AdvanceQuestRun(run,notice,!repeat&&message.CompletedRunOnce&&(run.Started||!run.OrderedStages.empty()))&&repeat)
            run.LiveLocalStages.clear();
        return false;
    }
    if (message.Status!=RequestQuestUpdate::StageUpdate||!message.Stage) return false;
    const bool localOnly=message.PhysicalStage||message.UnconfirmedStage;
    if (!localOnly)
    {
        // A recipient may have missed the earlier LocalOnly notice (e.g.
        // reconnect). Preserve its native prerequisites on the fresh tail,
        // even when there is no readable campaign history. Merge rather
        // than replace any prerequisites supplied by the readable prefix.
        for (auto stage:run.OrderedStages)
            if ((repeat||run.LiveLocalStages.contains(stage))&&
                std::find(notice.RequiredLocalStages.begin(),notice.RequiredLocalStages.end(),stage)==notice.RequiredLocalStages.end())
            {
                if (notice.RequiredLocalStages.size()>=255) return false;
                notice.RequiredLocalStages.push_back(stage);
            }
    }
    if (!AdvanceQuestRun(run,notice)) return false;
    if (localOnly) run.LiveLocalStages.insert(message.Stage);
    notice.Delivery=message.PhysicalStage||message.UnconfirmedStage?
        NotifyQuestUpdate::DeliveryKind::LocalOnly:NotifyQuestUpdate::DeliveryKind::LiveWithoutHistory;
    return participants.size()==2&&(!repeat||
        std::all_of(participants.begin(),participants.end(),[&](uint64_t who){
            return QuestRunMember::Instance(run.Members,who,run.Generation).has_value();}));
}

}

static QuestPickupPermit::TurnInLeases sharedTurnIns;
static QuestPickupPermit::LiveOriginals liveQuestOriginals;
static uint64_t liveQuestCampaign{};
static void RefreshLiveQuestOriginals(uint64_t campaign)
{
    if (liveQuestCampaign==campaign) return;
    liveQuestCampaign=campaign;
    liveQuestOriginals={};
    sharedTurnIns={};
}

bool CampaignAccess::ReserveQuestPickup(World& world,Player& player,std::string_view value,uint64_t nonce) noexcept
{
    try
    {
        auto& authority=Authority();
        const auto character=Character(player);
        if (!character||!authority.Automatic()||!nonce||
            !world.GetPartyService().GetPlayerParty(&player)) return false;
        RefreshLiveQuestOriginals(authority.Campaign);
        // Current native evidence and the existing short exclusive lease
        // coordinate this action. History is optional evidence, not a flush gate.
        const bool turnIn=value.starts_with("turnin ");
        if (turnIn) value.remove_prefix(7);
        const auto claim=QuestPickupPermit::Decode(std::string(value));
        if (!claim) return false;
        // Validate every plugin key against the negotiated profile.
        const auto& mods=world.ctx().at<ModsComponent>();
        for (const auto* encoded:{&claim->Quest,&claim->Reference,&claim->Item})
        {
            const auto key=TradeProperties::DecodeForm(*encoded);
            bool found=false;
            for (const auto* list:{&mods.GetStandardMods(),&mods.GetLiteMods()})
                for (const auto& [name,entry]:*list)
                {
                    std::string plugin(name.begin(),name.end());
                    for (auto& ch:plugin) if (ch>='A'&&ch<='Z') ch=static_cast<char>(ch-'A'+'a');
                    if (plugin==key->Plugin&&(list!=&mods.GetLiteMods()||key->Local<=0xFFF)) found=true;
                }
            if (!found) return false;
        }
        const auto now=QuestPickupPermit::Leases::Clock::now();
        if (authority.Journal.Ready())
        {
            QuestRun run;
            if (RestoreQuestRun(authority.Journal,claim->Quest,run)&&!CanRecordQuestPickup(run,true,1)) return false;
        }
        const bool historicallyTaken=authority.Journal.Ready()&&
            QuestPickupPermit::AlreadyTaken(authority.Journal.Operations(),*claim);
        if (turnIn)
        {
            // The requester has just revalidated the exact alias-bearing
            // native stack. An existing original/consumption is binding;
            // otherwise this is only a live holder observation, not an
            // invented historical acquisition.
            if (historicallyTaken&&!QuestPickupPermit::HasAvailableHolder(authority.Journal.Operations(),*claim,character)) return false;
            return liveQuestOriginals.Hold(*claim,character,now)&&
                sharedTurnIns.Acquire(*claim,character,player.GetId(),nonce,now);
        }
        if (historicallyTaken) return false;
        return liveQuestOriginals.Reserve(*claim,character,now);
    }
    catch (...) {return false;}
}

void ApplyUniqueRewardCommand(World& world,Player& player,std::string_view value)
{
    const auto command=UniqueQuestReward::Decode(value);
    if (!command) return;
    auto& authority=CampaignAccess::Authority();
    const auto character=CampaignAccess::Character(player);
    auto* party=world.GetPartyService().GetPlayerParty(&player);
    if (!character||!party||authority.State()!=CampaignReplication::Link::Mode::Ready) return;
    const auto* entry=UniqueQuestReward::Find(command->Item);
    const auto state=UniqueQuestReward::Read(authority.Journal.Operations(),entry->Quest);
    if (!state) return;
    uint64_t recipient{};
    if (command->Choice)
    {
        if (state->Item!=entry->Item||state->Source!=character||state->Recipient) return;
        for (auto* member:party->Members)
            if (member&&member->GetId()==command->Peer) recipient=CampaignAccess::Character(*member);
        if (!recipient) return;
    }
    else if (state->Item||UniqueQuestReward::StageSource(authority.Journal.Operations(),*entry)!=character) return;
    const auto head=authority.Journal.Current();
    auto payload=std::to_string(entry->Item)+" "+std::to_string(character);
    if (command->Choice) payload+=" "+std::to_string(recipient);
    if (authority.Journal.Append(head,{"quest-unique-"+std::to_string(head.Revision+1),
        command->Choice?"quest-unique-choice-v1":"quest-unique-offer-v1",payload})!=CampaignJournal::Result::Committed)
        spdlog::error("STM unique quest reward choice could not be committed");
}

// Bind a new native stage to the two current authenticated connections.
// This is not a second persistent reward ledger. Old journal records never
// mint a ticket, and a participant change invalidates every pending ticket.
static void OpenLiveRewardStage(World& world,PartyService::Party& party,Player& source,
    const RequestQuestUpdate& message,NotifyQuestUpdate& notice) noexcept
{
    namespace KR=KeywordQuestReward;
    try
    {
        if (message.Status!=RequestQuestUpdate::StageUpdate||!message.Stage||
            message.PhysicalStage||message.UnconfirmedStage||message.BindInstance||
            message.ExpectedRun||!message.Targets.empty()||notice.SharedRun!=1||
            party.Members.size()!=2||!CampaignAccess::Character(source)) return;
        uint32_t peer{};
        for (auto* member:party.Members)
            if (member&&member!=&source&&CampaignAccess::Character(*member)) peer=member->GetId();
        if (!peer||peer==source.GetId()) return;
        const auto quest=QuestKey(world,message.Id);
        if (quest.empty()) return;
        const auto key=KR::StageKey(quest,message.Stage);
        if (party.LiveRewardStages.contains(key)) return;
        const auto token=CampaignIdentity::RandomId();
        if (!token) return;
        party.LiveRewardStages.emplace(key,KR::LiveStage{token,source.GetId(),peer,{}});
        notice.RewardToken=token;
    }
    catch (...) {spdlog::warn("STM could not open live reward ticket");}
}

static void ApplyLiveKeywordCommand(World& world,Player& player,const RequestQuestUpdate& message) noexcept
{
    namespace KR=KeywordQuestReward;
    try
    {
        if (!message.RewardToken||message.RewardCommand.empty()||!CampaignAccess::Character(player)) return;
        const auto command=KR::Decode({message.RewardCommand.data(),message.RewardCommand.size()});
        auto* party=world.GetPartyService().GetPlayerParty(&player);
        if (!command||!party||party->Members.size()!=2||command->Reward.Stage!=message.Stage||
            command->Reward.Quest!=QuestKey(world,message.Id)) return;
        const auto it=party->LiveRewardStages.find(KR::StageKey(command->Reward.Quest,command->Reward.Stage));
        if (it==party->LiveRewardStages.end()||it->second.Token!=message.RewardToken) return;
        uint32_t peer{};
        for (auto* member:party->Members)
            if (member&&member!=&player&&CampaignAccess::Character(*member)) peer=member->GetId();
        auto& ticket=it->second;
        if (!ticket.Pair(player.GetId(),peer)) return;
        const auto* state=ticket.Apply(*command,player.GetId());
        if (!state) return;
        NotifyQuestUpdate reply{};
        reply.Id=message.Id;reply.Stage=message.Stage;reply.Status=NotifyQuestUpdate::StageUpdate;
        reply.SharedRun=1;reply.Speaker=ticket.Source;reply.Delivery=NotifyQuestUpdate::DeliveryKind::Live;
        reply.RewardToken=ticket.Token;reply.RewardState=KR::EncodeLiveState(command->Reward,ticket,*state).c_str();
        for (auto* member:party->Members)
            if (member) member->Send(reply);
    }
    catch (...) {spdlog::warn("STM live reward command failed");}
}

void ApplyKeywordRewardCommand(World& world,Player& player,std::string_view value)
{
    namespace KR=KeywordQuestReward;
    auto cmd=KR::Decode(value);
    if (!cmd) return;
    auto& authority=CampaignAccess::Authority();
    const auto who=CampaignAccess::Character(player);
    auto* party=world.GetPartyService().GetPlayerParty(&player);
    if (!who||!party||authority.State()!=CampaignReplication::Link::Mode::Ready) return;
    // A live ticket owns this new reward; do not authorize a competing
    // journal choice/debit while the direct session coordinates it.
    if (party->LiveRewardStages.contains(KR::StageKey(cmd->Reward.Quest,cmd->Reward.Stage))) return;
    std::map<uint32_t,uint64_t> peers{{player.GetId(),who}};
    for (auto* member:party->Members)
        if (member)
            if (auto character=CampaignAccess::Character(*member)) peers[member->GetId()]=character;
    if (peers.size()!=2) return;
    std::set<uint64_t> active;
    for (const auto& [id,character]:peers) active.insert(character);
    auto state=KR::Read(authority.Journal.Operations(),cmd->Reward);
    if (!state||active.size()!=2||!active.contains(state->Source)) return;
    for (auto ready:state->Ready) if (!active.contains(ready)) return;
    uint64_t recipient{};
    if (cmd->Type==KR::Action::Choice)
    {
        const auto target=peers.find(cmd->Peer);
        if (target==peers.end()) return;
        recipient=target->second;
    }
    const auto head=authority.Journal.Current();
    if (!KR::Advance(*state,cmd->Type,who,recipient,head.Revision+1)) return;
    auto payload=cmd->Reward.Encode()+" "+std::to_string(who);
    if (recipient) payload+=" "+std::to_string(recipient);
    if (authority.Journal.Append(head,{"quest-keyword-"+std::to_string(head.Revision+1),KR::Kind(cmd->Type),payload})!=CampaignJournal::Result::Committed)
        spdlog::error("STM keyword reward could not be committed");
}

void CampaignAccess::ReplayQuestReceipt(World& world,Player& player,std::string_view value) noexcept
{
    try
    {
        if (value.starts_with("reward-keyword-"))
        {ApplyKeywordRewardCommand(world,player,value);return;}
        if (value.starts_with("reward-offer ")||value.starts_with("reward-choice "))
        {ApplyUniqueRewardCommand(world,player,value);return;}
        const auto receipt=QuestPickupPermit::DecodeReceipt(std::string(value));
        if (!receipt) return;
        // Old virtual turn-in commands remain decodable for compatibility,
        // but cannot change the campaign under the physical-holder rule.
        if (receipt->Shared) return;
        const auto& mods=world.ctx().at<ModsComponent>();
        const auto resolve=[&](const std::string& encoded)->GameId {
            const auto key=TradeProperties::DecodeForm(encoded);
            if (!key) return {};
            for (const auto* list:{&mods.GetStandardMods(),&mods.GetLiteMods()})
                for (const auto& [name,entry]:*list)
                {
                    std::string plugin(name.begin(),name.end());
                    for (auto& ch:plugin) if (ch>='A'&&ch<='Z') ch=static_cast<char>(ch-'A'+'a');
                    if (plugin==key->Plugin&&(list!=&mods.GetLiteMods()||key->Local<=0xFFF))
                        return GameId(entry.id,key->Local);
                }
            return {};
        };
        RequestInventoryChanges message{};
        message.QuestId=resolve(receipt->Object.Quest);
        message.QuestRef=resolve(receipt->Object.Reference);
        message.Item.BaseId=resolve(receipt->Object.Item);
        if (!message.QuestId||!message.QuestRef||!message.Item.BaseId) return;
        message.QuestAlias=receipt->Object.Alias;
        message.Item.Count=receipt->Count;
        message.Item.IsQuestItem=true;
        message.QuestInitialEvidence=receipt->Initial;
        // A recovered receipt is evidence for history, not a fresh native
        // observation in the current connection.
        RecordQuestItemChange(world,player,message,false);
    }
    catch (...) {spdlog::warn("STM quest receipt replay failed");}
}

bool CampaignAccess::RecordQuestItemChange(World& world,Player& player,const RequestInventoryChanges& message,bool liveObservation) noexcept
{
    try
    {
        auto& authority=Authority();
        if (!authority.Automatic()||
            !world.GetPartyService().GetPlayerParty(&player)) return false;
        RefreshLiveQuestOriginals(authority.Campaign);
        const auto character=Character(player);
        if (!character||!message.QuestId||!message.QuestRef||!message.Item.IsQuestItem||
            (message.Item.Count<=0&&message.Item.Count!=-1)||message.Drop) return false;
        const auto key=QuestKey(world,message.QuestId);
        const auto reference=QuestKey(world,message.QuestRef);
        const auto item=QuestKey(world,message.Item.BaseId);
        if (key.empty()||reference.empty()||item.empty()) return false;
        const bool consumed=message.Item.Count<0;
        if (!consumed&&message.Item.Count!=1) return false;
        const QuestPickupPermit::Claim claim{key,reference,item,message.QuestAlias};
        const auto now=QuestPickupPermit::Leases::Clock::now();
        const bool taken=authority.Journal.Ready()&&QuestPickupPermit::AlreadyTaken(authority.Journal.Operations(),claim);
        const bool historicalHolder=taken&&QuestPickupPermit::HasAvailableHolder(authority.Journal.Operations(),claim,character);
        // Do not infer a new owner from an old conflicting prefix. Confirm
        // only actual native observations from the authenticated owner.
        if (taken&&!historicalHolder)
        {
            // An acknowledged replay of a previously spent native receipt
            // is harmless, but cannot create or authorize another original.
            if (authority.State()==CampaignReplication::Link::Mode::Ready&&
                QuestPickupPermit::Acknowledged(authority.Journal.Operations(),
                    {claim,message.Item.Count,message.QuestInitialEvidence&&message.Item.Count==1},character)) return true;
            return false;
        }
        if (liveObservation)
        {
            bool observed=false;
            if (consumed)
            {
                if (historicalHolder&&!liveQuestOriginals.Find(claim))
                    liveQuestOriginals.Hold(claim,character,now);
                observed=liveQuestOriginals.Consume(claim,character);
            }
            else if (message.QuestInitialEvidence||historicalHolder||liveQuestOriginals.Reserved(claim,character,now))
                observed=liveQuestOriginals.Hold(claim,character,now);
            if (!observed) return false;
        }
        else
        {
            if (authority.State()!=CampaignReplication::Link::Mode::Ready) return false;
            if (const auto* live=liveQuestOriginals.Find(claim))
                if (live->Holder!=character||live->Object.Encode()!=claim.Encode()||
                    (live->Consumed&&!consumed))
                    return QuestPickupPermit::Acknowledged(authority.Journal.Operations(),
                        {claim,message.Item.Count,message.QuestInitialEvidence&&message.Item.Count==1},character);
        }
        if (authority.State()!=CampaignReplication::Link::Mode::Ready) return liveObservation;
        QuestRun run;
        if (!RestoreQuestRun(authority.Journal,key,run)||run.Generation!=1) return liveObservation;
        const auto prefix=key+" "+std::to_string(run.Generation)+" "+std::to_string(message.QuestAlias)+" ";
        const auto payload=prefix+reference+" "+item+" "+
            std::to_string(consumed?1:message.Item.Count)+" "+std::to_string(character);
        const auto decision=QuestItemChange(authority.Journal.Operations(),prefix,payload,consumed);
        if (decision==QuestItemDecision::Duplicate) return true;
        if (decision==QuestItemDecision::Record && !consumed &&
            (!CanRecordQuestPickup(run,message.QuestInitialEvidence,message.Item.Count)||
             QuestPickupPermit::AlreadyTaken(authority.Journal.Operations(),
                 {key,reference,item,message.QuestAlias}))) return liveObservation;
        // A later pickup is never a new shared item. Record only an actual
        // displayed RunOnce quest pickup, not an ambiguous background alias.
        // A newly observed different holder is never another shared original.
        // Old copy records remain readable, but new copies are not recorded.
        if (decision==QuestItemDecision::Copy) return liveObservation;
        if (decision==QuestItemDecision::Reject)
        {
            spdlog::warn("Unmatched quest item history for {:X}, alias {}",message.QuestId.LogFormat(),message.QuestAlias);
            return liveObservation;
        }
        const auto head=authority.Journal.Current();
        const char* kind=decision==QuestItemDecision::Copy?"quest-copy-v1":
            decision==QuestItemDecision::ConsumeCopy?"quest-consumed-v2":
            consumed?"quest-consumed-v1":"quest-pickup-v1";
        const auto stored=authority.Journal.AppendDeferred(head,{std::string("quest-item-")+std::to_string(head.Revision+1),
            kind,payload});
        if (stored!=CampaignJournal::Result::Accepted&&stored!=CampaignJournal::Result::Duplicate)
        {
            // Native action already happened. Never block its live result or
            // expose a fictitious later durable prefix.
            authority.Fail();
            spdlog::warn("STM could not retain quest item history; live original retained");
            return liveObservation;
        }
        return true;
    }
    catch (...) {spdlog::error("STM quest item change failed");return false;}
}

QuestService::QuestService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_campaignRequests = aDispatcher.sink<PacketEvent<RequestCampaignPull>>().connect<&QuestService::OnCampaignPull>(this);
    m_questUpdateConnection = aDispatcher.sink<PacketEvent<RequestQuestUpdate>>().connect<&QuestService::OnQuestChanges>(this);
}

// For a new unconfirmed stage, its initial attainment is in the progress
// record itself. Later attainments (and older physical rows) are separate.
bool RecordPhysicalStage(CampaignJournal::Journal& journal,const std::string& key,uint32_t run,
    uint16_t stage,uint64_t who,bool requireBoth=false)
{
    const auto markers=QuestPhysicalStage::Read(journal.Operations());
    if(!markers||key.empty()||!run||!who) return false;
    const auto* barrier=QuestPhysicalStage::Find(*markers,key,run,stage);
    if(barrier&&barrier->Participants.contains(who)&&(!requireBoth||barrier->RequiresBoth)) return true;
    const auto kind=requireBoth||(barrier&&barrier->RequiresBoth) ?
        QuestPhysicalStage::LocalAttainmentKind : "quest-physical-stage-v1";
    const auto head=journal.Current();
    return journal.Append(head,{"quest-physical-"+std::to_string(head.Revision+1),
        std::string(kind),QuestPhysicalStage::Payload(key,run,stage,who)})==CampaignJournal::Result::Committed;
}
bool HasPhysicalStages(const CampaignJournal::Journal& journal,const std::string& key,uint32_t run)
{
    const auto markers=QuestPhysicalStage::Read(journal.Operations());
    return !markers||QuestPhysicalStage::Any(*markers,key,run);
}

void QuestService::OnQuestChanges(const PacketEvent<RequestQuestUpdate>& acMessage) noexcept
{
    const auto& message = acMessage.Packet;
    if (message.RewardToken)
    {
        ApplyLiveKeywordCommand(m_world,*acMessage.pPlayer,message);
        return;
    }

    // Do not admit a city's paid HousePurchase stage into the ordinary
    // campaign quest journal, including messages from an older client.
    // The local number alone is not enough: another plugin can reuse it.
    if (HomeEstateConstruction::SharedMode()&&HomeCityPurchase::PlotByQuest(message.Id.BaseId))
    {
        try
        {
            if(CampaignAccess::Authority().State()!=CampaignReplication::Link::Mode::Disabled&&
                QuestKey(m_world,message.Id)==TradeProperties::FormKey{"hearthfires.esm",message.Id.BaseId}.Encode())return;
        }
        catch (...) {return;}
    }
    if (message.Id.BaseId==0xA7B33)
    {
        try
        {
            if (CampaignAccess::Authority().State()!=CampaignReplication::Link::Mode::Disabled &&
                QuestKey(m_world,message.Id)==TradeProperties::FormKey{"skyrim.esm",0xA7B33}.Encode())
                return;
        }
        catch (...) {return;}
    }

    auto* pPlayer = acMessage.pPlayer;
    const auto rejected = [&](const char* reason)
    {
        spdlog::info("STM quest trace {:X}: server rejected player {}, stage {}, status {}, objective {}, physical {}, unconfirmed {}, reason {}",
            message.Id.LogFormat(),pPlayer->GetId(),message.Stage,message.Status,message.JournalObjective,
            message.PhysicalStage,message.UnconfirmedStage,reason);
    };

    auto& questComponent = pPlayer->GetQuestLogComponent();
    auto& entries = questComponent.QuestContent.Entries;

    auto questIt = std::find_if(entries.begin(), entries.end(), [&message](const auto& e) { return e.Id == message.Id; });

    NotifyQuestUpdate notify{};
    notify.Id = message.Id;
    notify.Stage = message.Stage;
    notify.Status = message.Status;
    notify.ClientQuestType = message.ClientQuestType;

    PartyService::Party* pParty = m_world.GetPartyService().GetPlayerParty(pPlayer);
    const PartyService::Party::Conversation* participants = nullptr;
    const std::string targets(message.Targets.data(),message.Targets.size());
    if (!ValidQuestTargets(targets)||
        ((message.PhysicalStage||message.UnconfirmedStage)&&message.Status!=RequestQuestUpdate::StageUpdate)||
        (message.PhysicalStage&&message.UnconfirmedStage)||message.Status>RequestQuestUpdate::LocalStageReached)
    {rejected("invalid target scope or physical status");return;}
    notify.Targets=message.Targets;
    if (message.Status==RequestQuestUpdate::LocalStageReached)
    {
        // A save readback can acknowledge an existing barrier. It cannot
        // start, advance or stop a quest, including a completed older run.
        try
        {
            auto& authority=CampaignAccess::Authority();
            const auto character=CampaignAccess::Character(*pPlayer);
            if(!pParty||!character||!message.ExpectedRun||
                authority.State()!=CampaignReplication::Link::Mode::Ready) return;
            const auto key=QuestKey(m_world,message.Id);
            QuestRun run;
            if(!RestoreQuestRun(authority.Journal,key,run,targets)||run.Targets!=targets||
                message.ExpectedRun>run.Generation) return;
            const bool matchingRun=message.BindInstance ?
                QuestRunMember::Bound(run.Members,character,message.ExpectedRun,message.Instance) :
                run.Generation==1&&message.ExpectedRun==1&&run.Members.empty();
            if(!matchingRun) return;
            const auto scopedKey=QuestRunMember::ScopeKey(key,targets);
            const auto physical=QuestPhysicalStage::Read(authority.Journal.Operations());
            const auto* barrier=physical ? QuestPhysicalStage::Find(*physical,scopedKey,message.ExpectedRun,message.Stage) : nullptr;
            if(barrier&&barrier->RequiresBoth&&!barrier->Participants.contains(character))
            {
                if(RecordPhysicalStage(authority.Journal,scopedKey,message.ExpectedRun,message.Stage,character,true))
                    spdlog::info("STM quest trace {:X}: player {} passed local stage {} for run {}",
                        message.Id.LogFormat(),pPlayer->GetId(),message.Stage,message.ExpectedRun);
                else rejected("could not record local stage readback");
            }
        }
        catch (...) {rejected("local stage readback failed");}
        return;
    }
    // A replay-created native instance can attach only to the generation it
    // was started for. A stale attachment must never create a new run.
    if (message.ExpectedRun&&message.Status==RequestQuestUpdate::Started)
    {
        try
        {
            auto& authority=CampaignAccess::Authority();
            const auto character=CampaignAccess::Character(*pPlayer);
            if (!pParty||!message.BindInstance||message.CompletedRunOnce||!character||
                authority.State()!=CampaignReplication::Link::Mode::Ready) return;
            const auto key=QuestKey(m_world,message.Id);
            QuestRun run;
            if (!RestoreQuestRun(authority.Journal,key,run,targets)||run.Targets!=targets||
                !QuestRunMember::CanAttach(run.Members,character,run.Generation,message.ExpectedRun,
                    message.Instance,run.Started,run.Stopped)||run.CompletedRunOnce) return;
            if (QuestRunMember::Bound(run.Members,character,run.Generation,message.Instance)) return;
            if (!QuestRunMember::Remember(run.Members,character,run.Generation,message.Instance)) return;
            notify.Status=NotifyQuestUpdate::Started;
            if (!StoreQuestRun(authority.Journal,key,character,run,notify,message.Instance,true))
                spdlog::warn("STM could not attach native repeat quest instance");
        }
        catch (...) {spdlog::warn("STM repeat quest attachment failed");}
        return;
    }
    bool knownSharedQuest = false, knownRepeatStart=false, knownLiveRepeat=false;
    if (pParty && (message.JournalObjective || message.CompletedRunOnce ||
        message.Status == RequestQuestUpdate::Stopped ||
        (!message.BindInstance&&targets.empty()&&message.Status==RequestQuestUpdate::StageUpdate) ||
        message.BindInstance))
    {
        try
        {
            auto& authority = CampaignAccess::Authority();
            using Mode = CampaignReplication::Link::Mode;
            QuestRun run;
            bool known = false;
            if (authority.State() == Mode::Ready && CampaignAccess::Character(*pPlayer))
                known = RestoreQuestRun(authority.Journal, QuestKey(m_world, message.Id), run,targets);
            else if (authority.State() != Mode::Ready)
            {
                if (targets.empty())
                {
                    const auto found=pParty->QuestRuns.find(message.Id);
                    if (found!=pParty->QuestRuns.end()) {run=found.value();known=true;}
                }
                else
                {
                    const auto key=QuestRunMember::ScopeKey(QuestKey(m_world,message.Id),targets);
                    const auto found=pParty->TargetQuestRuns.find(key);
                    if (found!=pParty->TargetQuestRuns.end()) {run=found->second;known=true;}
                }
            }
            if (known && (run.Started||!run.OrderedStages.empty()||run.Stopped) &&
                !(run.Stopped&&message.Status==RequestQuestUpdate::Started)&&run.Targets!=targets) return;
            if (known && run.CompletedRunOnce)
            {
                if (authority.State()==Mode::Failed) return;
                // Late acceptance may happen while the rest of the party is
                // elsewhere. Offer the recorded stages, never open a new run
                // or force Stop on a client that has not finished the fragments.
                const auto key=QuestRunMember::ScopeKey(QuestKey(m_world,message.Id),targets);
                const auto physical=QuestPhysicalStage::Read(authority.Journal.Operations());
                if(physical&&message.Status==RequestQuestUpdate::StageUpdate&&run.Stages.contains(message.Stage)&&
                    (message.UnconfirmedStage||QuestPhysicalStage::Find(*physical,key,run.Generation,message.Stage)))
                    RecordPhysicalStage(authority.Journal,key,run.Generation,message.Stage,
                        CampaignAccess::Character(*pPlayer),message.UnconfirmedStage);
                if(!HasPhysicalStages(authority.Journal,key,run.Generation)&&
                    (message.Status == RequestQuestUpdate::Started ||
                    (message.Status == RequestQuestUpdate::StageUpdate && run.Stages.contains(message.Stage))))
                    OfferKnownStages(*pPlayer, *pParty, run, notify);
                return;
            }
            knownSharedQuest = known && !run.Stopped && (run.Started || !run.OrderedStages.empty());
            knownRepeatStart=known&&message.BindInstance&&message.Status==RequestQuestUpdate::Started&&
                (run.Started||run.Stopped||!run.OrderedStages.empty());
            knownLiveRepeat=authority.State()==Mode::Failed&&knownSharedQuest&&message.BindInstance&&
                QuestRunMember::Bound(run.Members,CampaignAccess::Character(*pPlayer),run.Generation,message.Instance);
            if (knownSharedQuest && authority.State()==Mode::Disabled && run.Generation==1 &&
                (message.Status == RequestQuestUpdate::Started || run.Stages.contains(message.Stage)))
                OfferKnownStages(*pPlayer, *pParty, run, notify);
        }
        catch (const std::exception& error)
        {
            spdlog::error("STM quest catch-up: {}", error.what());
        }
    }
    if (!pParty) return;
    const auto now = std::chrono::steady_clock::now();
    const auto talk = pParty->Talks.find(pPlayer->GetId());
    const auto fight = pParty->Brawls.find(pPlayer->GetId());
    const bool inTalk = talk != pParty->Talks.end() && talk->second.Expires > now;
    const bool inFight = fight != pParty->Brawls.end() && fight->second.Expires > now;
    if (inTalk && talk->second.SharesQuest(message.Id, now) && talk->second.Anchor.TargetForm)
    {
        participants = &talk->second;
        notify.Subject = participants->Anchor.TargetForm;
        notify.Encounter = participants->Encounter;
    }
    else if (notify.ClientQuestType == 0 || notify.ClientQuestType == 6)
    {
        // NPCs often speak through DialogueWhiterun and advance a different,
        // run-once quest in the fragment. Its displayed player objective is
        // evidence of acceptance. After that the same run may pass terminal
        // stages even when the fragment has already removed its objective.
        const bool progression=message.Status==RequestQuestUpdate::StageUpdate ||
            message.Status==RequestQuestUpdate::Started;
        const bool witnessedObjective=notify.ClientQuestType==6 && message.JournalObjective &&
            (message.Status==RequestQuestUpdate::Started ||
                (message.Status==RequestQuestUpdate::StageUpdate && message.Stage));
        const bool sharedOneShot=CampaignAccess::Authority().State()!=CampaignReplication::Link::Mode::Disabled &&
            !message.BindInstance && targets.empty() && (knownSharedQuest || witnessedObjective);
        if ((inTalk || inFight) && !sharedOneShot && !knownLiveRepeat) {rejected("unconfirmed miscellaneous quest during encounter");return;}
        if (!sharedOneShot && !knownLiveRepeat && !bEnableMiscQuestSync &&
            !(message.JournalObjective && progression) && !knownRepeatStart &&
            !(knownSharedQuest && message.Status == RequestQuestUpdate::Stopped))
        {rejected("no evidence of a shared miscellaneous objective");return;}
    }

    if (message.Status == RequestQuestUpdate::Started || message.Status == RequestQuestUpdate::StageUpdate)
    {
        // in order to prevent bugs when a quest is in progress
        // and being updated we add it as a new quest record to
        // maintain a proper remote questlog state.
        if (questIt == entries.end())
        {
            auto& newQuest = entries.emplace_back();
            newQuest.Id = message.Id;
            newQuest.Stage = message.Stage;

            if (message.Status == RequestQuestUpdate::Started)
            {
                spdlog::debug("Started quest: {:X} stage: {}", message.Id.LogFormat(), message.Stage);

                notify.Status = NotifyQuestUpdate::Started;
            }
            else
            {
                notify.Status = NotifyQuestUpdate::StageUpdate;
            }
        }
        else
        {
            spdlog::debug("Updated quest: {:X}, stage: {}", message.Id.LogFormat(), message.Stage);

            auto& record = *questIt;
            record.Id = message.Id;
            record.Stage = message.Stage;

            notify.Status = NotifyQuestUpdate::StageUpdate;
        }
    }
    else if (message.Status == RequestQuestUpdate::Stopped)
    {
        spdlog::debug("Stopped quest: {:X}, stage: {}", message.Id.LogFormat(), message.Stage);

        if (questIt != entries.end())
            entries.erase(questIt);
        else
            spdlog::warn("Unable to delete quest object {:X}", message.Id.LogFormat());

        notify.Status = NotifyQuestUpdate::Stopped;
    }

    if (!pParty)
        return;

    try
    {
        const auto formKey=QuestKey(m_world,message.Id);
        if (!targets.empty()&&formKey.empty()) return;
        auto& run=targets.empty()?pParty->QuestRuns[message.Id]:
            pParty->TargetQuestRuns[QuestRunMember::ScopeKey(formKey,targets)];
        auto& authority = CampaignAccess::Authority();
        using Mode = CampaignReplication::Link::Mode;
        const bool durable = authority.State() == Mode::Ready;
        if (authority.State()==Mode::Failed)
        {
            // The server coordinates new native events, not the lost ESS
            // prefix. Recipients independently verify native safe stages.
            std::set<uint64_t> liveMembers;
            for (auto* peer:pParty->Members)
                if (const auto id=CampaignAccess::Character(*peer)) liveMembers.insert(id);
            const auto liveScope=QuestRunMember::ScopeKey(formKey,targets);
            if (authority.Journal.Ready()&&!run.Started&&!run.Stopped&&run.OrderedStages.empty()&&
                (message.BindInstance||HasPhysicalStages(authority.Journal,liveScope,run.Generation))&&
                !RestoreQuestRun(authority.Journal,formKey,run,targets)) return;
            if (authority.Journal.Ready()&&HasPhysicalStages(authority.Journal,liveScope,run.Generation))
            {
                // A readable prefix restricts new events, not historical replay.
                const auto physical=QuestPhysicalStage::Read(authority.Journal.Operations());
                if (!physical) return;
                if (message.Status==RequestQuestUpdate::StageUpdate&&
                    !message.PhysicalStage&&!message.UnconfirmedStage&&
                    !QuestPhysicalStage::DirectTail(*physical,liveScope,run.Generation,
                        run.OrderedStages,liveMembers,notify.RequiredLocalStages)) return;
            }
            if (!ObserveLiveOnlyStage(run,message,notify,CampaignAccess::Character(*pPlayer),liveMembers)) return;
            notify.Speaker=pPlayer->GetId();
            notify.SharedRun=run.Generation;
            OpenLiveRewardStage(m_world,*pParty,*pPlayer,message,notify);
            if (notify.RewardToken) pPlayer->Send(notify);
            for (auto* peer:pParty->Members)
                if (peer!=pPlayer&&CampaignAccess::Character(*peer))
                {
                    auto outgoing=notify;
                    if (message.BindInstance)
                    {
                        const auto instance=QuestRunMember::Instance(run.Members,CampaignAccess::Character(*peer),run.Generation);
                        if (!instance) continue;
                        outgoing.CheckInstance=true;
                        outgoing.ExpectedInstance=*instance;
                    }
                    peer->Send(outgoing);
                }
            return;
        }
        const auto character = durable ? CampaignAccess::Character(*pPlayer) : uint64_t{};
        std::string key;
        if (durable)
        {
            key = QuestKey(m_world, message.Id);
            if (!character || !RestoreQuestRun(authority.Journal, key, run,targets))
            {rejected("quest history or campaign participant unavailable");return;}
        }
        else if (authority.State() != Mode::Disabled)
            return;

        const bool start=message.Status==RequestQuestUpdate::Started;
        const bool stage=message.Status==RequestQuestUpdate::StageUpdate;
        const auto scopedKey=QuestRunMember::ScopeKey(key,targets);
        const bool bind=durable&&message.BindInstance;
        if (durable&&!bind&&(!run.Members.empty()||run.Generation>1)) return;
        if (message.ExpectedRun&&(!bind||run.Stopped||run.Generation!=message.ExpectedRun||
            !QuestRunMember::Bound(run.Members,character,run.Generation,message.Instance))) return;
        if (bind&&!QuestRunMember::Admit(run.Members,character,run.Generation,message.Instance,
            run.Stopped,start,stage,!targets.empty()&&run.Targets!=targets,!targets.empty()))
        {rejected("native instance not admitted for this run");return;}
        // Validate the next run before accepting its ordinary live row or
        // committing a protected row. The background writer preserves order.
        auto next = run;
        notify.Status = message.Status;
        const bool completed=durable && !bind && message.CompletedRunOnce && message.Status==RequestQuestUpdate::Stopped &&
            next.Generation==1 && (next.Started||!next.Stages.empty());
        if (!AdvanceQuestRun(next, notify, completed))
        {
            if (durable&&!run.Stopped&&run.Targets==targets&&
                ((start&&run.Started)||(stage&&run.Stages.contains(message.Stage))))
            {
                if (bind&&!QuestRunMember::Bound(run.Members,character,run.Generation,message.Instance))
                {
                    auto attached=run;
                    if (!QuestRunMember::Remember(attached.Members,character,run.Generation,message.Instance)||
                        !StoreQuestRun(authority.Journal,key,character,attached,notify,message.Instance,true)) return;
                    run=std::move(attached);
                }
                if(stage)
                {
                    const auto physical=QuestPhysicalStage::Read(authority.Journal.Operations());
                    if(!physical) return;
                    if((message.UnconfirmedStage||(targets.empty()&&message.PhysicalStage)||
                        QuestPhysicalStage::Find(*physical,scopedKey,run.Generation,message.Stage))&&
                        !RecordPhysicalStage(authority.Journal,scopedKey,run.Generation,message.Stage,character,message.UnconfirmedStage)) return;
                }
                notify.CheckInstance=bind;notify.ExpectedInstance=bind?message.Instance:0;
                if(!HasPhysicalStages(authority.Journal,scopedKey,run.Generation)) OfferKnownStages(*pPlayer,*pParty,run,notify);
            }
            return;
        }
        if (bind&&!QuestRunMember::Remember(next.Members,character,next.Generation,message.Instance)) return;
        const auto instance=bind?std::optional<uint32_t>(message.Instance):std::nullopt;
        if(durable&&stage&&message.PhysicalStage&&targets.empty()&&
            !RecordPhysicalStage(authority.Journal,key,next.Generation,message.Stage,character)) return;
        const bool hasBarrier=durable&&HasPhysicalStages(authority.Journal,scopedKey,next.Generation);
        bool directTail=false;
        if (hasBarrier&&stage&&!bind&&!completed&&targets.empty()&&
            !message.PhysicalStage&&!message.UnconfirmedStage)
        {
            const auto physical=QuestPhysicalStage::Read(authority.Journal.Operations());
            std::set<uint64_t> pair;
            for (auto* peer:pParty->Members)
                if (const auto id=CampaignAccess::Character(*peer)) pair.insert(id);
            if (physical&&pair.size()==2)
                directTail=QuestPhysicalStage::DirectTail(*physical,scopedKey,next.Generation,
                    run.OrderedStages,pair,notify.RequiredLocalStages);
        }
        const bool eligible=durable&&!bind&&!completed&&(start||stage)&&targets.empty()&&
            !message.PhysicalStage&&!message.UnconfirmedStage&&(!hasBarrier||directTail);
        const auto recoveryPrior=eligible&&!hasBarrier?CampaignAccess::RecoveryPrefix():std::string{};
        // Ordinary progress is accepted in memory regardless of whether a
        // recovery witness can be signed. Signing is recovery, not admission.
        const bool deferred=eligible;
        CampaignJournal::Result storageResult=CampaignJournal::Result::Invalid;
        if (durable && !StoreQuestRun(authority.Journal, key, character, next, notify,instance,false,deferred,message.UnconfirmedStage,&storageResult))
        {
            // A full/failed background queue is not an invalid native event.
            // If a valid ordinary row cannot be retained, no later receipt
            // may pretend the history is complete. Keep the existing party
            // run and switch to the already supported live-only route.
            if (eligible && storageResult==CampaignJournal::Result::StorageError)
            {
                authority.Fail();
                run=std::move(next);
                spdlog::warn("STM ordinary quest history unavailable; continuing live for {:X}",message.Id.LogFormat());
                if ((stage||start)&&run.Generation==1)
                {
                    if (start) notify.Stage=0;
                    notify.Delivery=NotifyQuestUpdate::DeliveryKind::LiveWithoutHistory;
                    notify.Speaker=pPlayer->GetId();
                    notify.SharedRun=run.Generation;
                    OpenLiveRewardStage(m_world,*pParty,*pPlayer,message,notify);
                    if (notify.RewardToken) pPlayer->Send(notify);
                    for (auto* peer:pParty->Members)
                        if (peer!=pPlayer&&CampaignAccess::Character(*peer)) peer->Send(notify);
                }
                return;
            }
            spdlog::error("STM could not persist quest progress {:X}", message.Id.LogFormat());
            return;
        }
        run = std::move(next);
        if (durable && notify.ClientQuestType==6)
            spdlog::info("STM campaign quest {:X}: accepted status {}, stage {}, run {}, physical {}",
                message.Id.LogFormat(),notify.Status,notify.Stage,run.Generation,message.PhysicalStage);
        if (durable)
            spdlog::info("STM quest trace {:X}: accepted player {}, status {}, stage {}, run {}, physical {}, unconfirmed {}, journal revision {}",
                message.Id.LogFormat(),pPlayer->GetId(),notify.Status,notify.Stage,run.Generation,
                message.PhysicalStage,message.UnconfirmedStage,authority.Journal.Current().Revision);
        // Do not force-stop a listener while its native completion fragments are pending.
        // Confirmed history is replayed through the existing quest consent handler.
        if (completed) return;
        // A fresh ordinary tail may travel directly after known barriers.
        // Its prerequisites are checked against the recipient's native ESS;
        // other stages/instances still use the existing history planner.
        if(durable&&(hasBarrier||message.PhysicalStage||message.UnconfirmedStage)&&!directTail) return;
        notify.Speaker = pPlayer->GetId();
        notify.Delivery=NotifyQuestUpdate::DeliveryKind::Live;
        if(deferred&&!recoveryPrior.empty())
            notify.RecoveryWitness=CampaignAccess::MakeRecoveryWitness(recoveryPrior).c_str();
        // An accepted ordinary row is already part of the server's live
        // sequence. Never wait for disk or suppress the live notification
        // because the optional witness could not be produced.
        if (durable || notify.Speaker == pParty->LeaderPlayerId)
            notify.SharedRun = run.Generation;
        // The source is notified of a fresh reward ticket even if signing
        // failed; both clients independently observe their native copies.
        if (durable) OpenLiveRewardStage(m_world,*pParty,*pPlayer,message,notify);
        // The sender stores evidence/ticket; it never replays its own action.
        if(notify.RewardToken||!notify.RecoveryWitness.empty()) pPlayer->Send(notify);
        for (auto* guest : pParty->Members)
            if (guest != pPlayer &&
                (durable || (PartyService::WithinSyncRange(m_world, *pPlayer, *guest) &&
                    (!participants || participants->ChoiceListeners.count(guest->GetId())))))
            {
                auto outgoing=notify;
                if (bind)
                {
                    const auto instance=QuestRunMember::Instance(run.Members,CampaignAccess::Character(*guest),run.Generation);
                    if (instance)
                    {
                        outgoing.CheckInstance=true;
                        outgoing.ExpectedInstance=*instance;
                    }
                    else continue; // wait for the journal-confirmed native instance, even in generation one
                }
                guest->Send(outgoing);
            }
    }
    catch (const std::exception& error)
    {
        spdlog::error("STM quest progression: {}", error.what());
    }
}
