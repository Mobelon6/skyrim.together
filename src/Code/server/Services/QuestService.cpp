#include <GameServer.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <Components.h>

#include <World.h>
#include <Services/QuestService.h>

#include <Messages/RequestQuestUpdate.h>
#include <Messages/NotifyQuestUpdate.h>
#include <CityHouseBinding.h>
#include <QuestRecovery.h>
#include <LumberSync.h>

#include <Setting.h>
namespace
{
Console::Setting bEnableMiscQuestSync{"Gameplay:bEnableMiscQuestSync", "(Experimental) Syncs miscellaneous quests when possible", false};

}

namespace
{
// End only the observed local run. A peer's native instance remains
// registered, but its old matching evidence must be observed again.
void InvalidateRepeatRun(Vector<PartyService::Party::NativeQuestRun>& runs,
    const GameId& quest,uint32_t player) noexcept
{
    std::erase_if(runs,[&](const auto& run){return run.Quest==quest&&run.PlayerId==player;});
    for (auto& run:runs)
        if (run.Quest==quest) run.Targets.clear();
}
}

QuestService::QuestService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_questUpdateConnection = aDispatcher.sink<PacketEvent<RequestQuestUpdate>>().connect<&QuestService::OnQuestChanges>(this);
}

void QuestService::OnQuestChanges(const PacketEvent<RequestQuestUpdate>& acMessage) noexcept
{
    const auto& message = acMessage.Packet;
    if (message.Status>RequestQuestUpdate::QuestStateReport) return;

    auto* pPlayer = acMessage.pPlayer;
    auto* pParty=m_world.GetPartyService().GetPlayerParty(pPlayer);
    if (!pParty) return;
    RuntimeDiagnostics::RecordLazy("quest_server_request",[&]{return fmt::format(
        "player={} base={} mod={} stage={} status={} repeat={} instance={} local={}",
        pPlayer->GetId(),message.Id.BaseId,message.Id.ModId,message.Stage,
        static_cast<unsigned>(message.Status),message.Repeat,message.Instance,message.LocalStage);});
    if (message.Status==RequestQuestUpdate::HomeStateRequest||
        message.Status==RequestQuestUpdate::HomeStateReport)
    {
        if (pParty->Members.size()!=2||message.Repeat) return;
        const bool request=message.Status==RequestQuestUpdate::HomeStateRequest;
        if (request ? (bool(message.Id)||message.Stage!=0) :
            (!message.Id||!CityHouseBinding::ValidHomeFact(message.Id.BaseId,message.Stage))) return;
        NotifyQuestUpdate notice{};
        notice.Status=request?NotifyQuestUpdate::HomeStateRequest:NotifyQuestUpdate::HomeStateReport;
        notice.Id=message.Id;notice.Stage=message.Stage;
        GameServer::Get()->SendToParty(notice,pPlayer->GetParty(),acMessage.GetSender());
        return;
    }
    if (message.Status==RequestQuestUpdate::QuestStateReport)
    {
        // Old solo progress is not a shared result. Use only a stage
        // actually observed in this live two-person party; no new
        // server quest history, reward ticket or quest-start notice.
        if (pParty->Members.size()!=2||!message.Id||!message.JournalQuest||
            !QuestRecovery::ValidReport(message.Stage,message.Targets.c_str(),
                message.Repeat,message.LocalStage,message.RewardCandidate)) return;
        const auto observed=pParty->QuestStages.find(message.Id);
        if (observed==pParty->QuestStages.end()||
            observed.value().find(message.Stage)==observed.value().end()) return;
        NotifyQuestUpdate notice{};
        notice.Id=message.Id;notice.Stage=message.Stage;
        notice.Status=NotifyQuestUpdate::QuestStateReport;
        notice.ClientQuestType=message.ClientQuestType;
        notice.JournalQuest=true;notice.Targets=message.Targets;
        GameServer::Get()->SendToParty(notice,pPlayer->GetParty(),acMessage.GetSender());
        return;
    }
    if (!message.Id || message.Status>RequestQuestUpdate::HomeSavedConstructionPiece) return;
    if (message.Status==RequestQuestUpdate::HomeConstructionPiece||
        message.Status==RequestQuestUpdate::HomeSavedConstructionPiece)
    {
        const bool recovery=message.Status==RequestQuestUpdate::HomeSavedConstructionPiece;
        if (pParty->Members.size()!=2||message.Repeat||!message.HomePart||
            !(recovery?CityHouseBinding::ValidSavedBuildPiece(message.Id.BaseId,message.Stage,message.HomeIndex):
                CityHouseBinding::ValidBuildPiece(message.Id.BaseId,message.Stage,message.HomeIndex))) return;
        NotifyQuestUpdate notice{};
        notice.Id=message.Id;notice.Status=recovery?NotifyQuestUpdate::HomeSavedConstructionPiece:
            NotifyQuestUpdate::HomeConstructionPiece;
        notice.HomePart=message.HomePart;notice.Stage=message.Stage;notice.HomeIndex=message.HomeIndex;
        GameServer::Get()->SendToParty(notice,pPlayer->GetParty(),acMessage.GetSender());
        return;
    }
    if (message.Status==RequestQuestUpdate::HomeLumberReport||message.Status==RequestQuestUpdate::HomeLumberDelta)
    {
        if (pParty->Members.size()!=2||message.Id.BaseId!=LumberSync::Logs||message.Repeat||
            message.Id.ModId==0xffffffffu||!message.HomeTicket||message.HomeBalance>LumberSync::Max) return;
        auto& pool=pParty->Lumber;
        pool.SetMembers(pParty->Members[0]->GetId(),pParty->Members[1]->GetId());
        const auto sender=pPlayer->GetId();
        if (message.Status==RequestQuestUpdate::HomeLumberReport)
        {
            if (message.HomeSequence||(message.Stage!=LumberSync::Known&&
                (message.Stage!=LumberSync::Unknown||message.HomeBalance))) return;
            if (!pool.Observe(sender,message.HomeTicket,message.Stage==LumberSync::Known?
                std::optional<uint32_t>{message.HomeBalance}:std::nullopt)) return;
        }
        else if (!pool.Change(sender,message.HomeTicket,message.HomeSequence,message.Stage,message.HomeBalance)) return;
        if (!pool.Ready()) return;
        for (auto* peer:pParty->Members)
        {
            const auto* known=pool.Find(peer->GetId());
            if (!known||!known->Ticket||!known->Count) continue;
            NotifyQuestUpdate notice{};
            notice.Id=message.Id;notice.Status=NotifyQuestUpdate::HomeLumberBalance;
            notice.Stage=pool.BothKnown()?2:1;
            notice.HomeTicket=known->Ticket;notice.HomeSequence=known->Sequence;
            notice.HomeBalance=*pool.Balance;
            RuntimeDiagnostics::RecordLazy("home_lumber_server_balance",[&]{return fmt::format(
                "player={} ticket={} sequence={} balance={} both_known={}",peer->GetId(),
                notice.HomeTicket,notice.HomeSequence,notice.HomeBalance,pool.BothKnown());});
            peer->Send(notice);
        }
        return;
    }
    if (message.Status==RequestQuestUpdate::HomeStewardChanged)
    {
        if (pParty->Members.size()!=2||message.Repeat||!message.HomePart||message.HomeIndex||
            !CityHouseBinding::ValidStewardChange(message.Id.BaseId,message.Stage)) return;
        NotifyQuestUpdate notice{};
        notice.Id=message.Id;
        notice.Stage=message.Stage;
        notice.HomePart=message.HomePart;
        notice.Status=NotifyQuestUpdate::HomeStewardChanged;
        GameServer::Get()->SendToParty(notice,pPlayer->GetParty(),acMessage.GetSender());
        return;
    }
    if (message.Status==RequestQuestUpdate::HomeResidentPurchased)
    {
        if (pParty->Members.size()!=2||message.Repeat||
            !CityHouseBinding::ValidLiveResident(message.Id.BaseId,message.Stage,message.HomeIndex,bool(message.HomePart))) return;
        NotifyQuestUpdate notice{};
        notice.Id=message.Id;
        notice.Stage=message.Stage;
        notice.HomeIndex=message.HomeIndex;
        notice.HomePart=message.HomePart;
        notice.Status=NotifyQuestUpdate::HomeResidentPurchased;
        GameServer::Get()->SendToParty(notice,pPlayer->GetParty(),acMessage.GetSender());
        return;
    }
    if (message.Status==RequestQuestUpdate::HomeTrophyBuilt)
    {
        if (pParty->Members.size()!=2||message.Repeat||!message.HomePart||message.Stage||message.HomeIndex) return;
        NotifyQuestUpdate notice{};
        notice.Id=message.Id;
        notice.HomePart=message.HomePart;
        notice.Status=NotifyQuestUpdate::HomeTrophyBuilt;
        GameServer::Get()->SendToParty(notice,pPlayer->GetParty(),acMessage.GetSender());
        return;
    }
    if (message.Status==RequestQuestUpdate::HomeStewardPiece)
    {
        if (pParty->Members.size()!=2||message.Repeat||!message.HomePart||
            !CityHouseBinding::ValidStewardPart(message.Id.BaseId,message.Stage,message.HomeIndex)) return;
        NotifyQuestUpdate notice{};
        notice.Id=message.Id;
        notice.Stage=message.Stage;
        notice.Status=NotifyQuestUpdate::HomeStewardPiece;
        notice.HomePart=message.HomePart;
        notice.HomeIndex=message.HomeIndex;
        GameServer::Get()->SendToParty(notice,pPlayer->GetParty(),acMessage.GetSender());
        return;
    }
    if (message.Status==RequestQuestUpdate::HomeStewardOrdered||message.Status==RequestQuestUpdate::HomeStewardCompleted)
    {
        if (pParty->Members.size()!=2||message.Repeat||
            !CityHouseBinding::ValidStewardOrder(message.Id.BaseId,message.Stage)) return;
        NotifyQuestUpdate notice{};
        notice.Id=message.Id;
        notice.Stage=message.Stage;
        notice.Status=message.Status==RequestQuestUpdate::HomeStewardCompleted?
            NotifyQuestUpdate::HomeStewardCompleted:NotifyQuestUpdate::HomeStewardOrdered;
        GameServer::Get()->SendToParty(notice,pPlayer->GetParty(),acMessage.GetSender());
        return;
    }
    if (message.Status==RequestQuestUpdate::HomeRoomChanged)
    {
        if (pParty->Members.size()!=2||message.Repeat||
            !CityHouseBinding::ValidRoom(message.Id.BaseId,message.Stage)) return;
        NotifyQuestUpdate notice{};
        notice.Id=message.Id;
        notice.Stage=message.Stage;
        notice.Status=NotifyQuestUpdate::HomeRoomChanged;
        GameServer::Get()->SendToParty(notice,pPlayer->GetParty(),acMessage.GetSender());
        return;
    }
    if (message.Status==RequestQuestUpdate::HomePurchased||message.Status==RequestQuestUpdate::HomeFurnished||
        message.Status==RequestQuestUpdate::HomePlotPurchased)
    {
        if (pParty->Members.size()!=2||message.Stage||message.Repeat) return;
        const auto id=message.Id.BaseId;
        const bool known=message.Status==RequestQuestUpdate::HomePlotPurchased?CityHouseBinding::FindPlot(id)!=nullptr:
            message.Status==RequestQuestUpdate::HomePurchased?CityHouseBinding::Find(id)!=nullptr:
            CityHouseBinding::FindDecoration(id,false)||CityHouseBinding::FindDecoration(id,true);
        if (!known) return;
        NotifyQuestUpdate notice{};
        notice.Id=message.Id;
        notice.Status=message.Status==RequestQuestUpdate::HomePlotPurchased?NotifyQuestUpdate::HomePlotPurchased:
            message.Status==RequestQuestUpdate::HomePurchased?NotifyQuestUpdate::HomePurchased:NotifyQuestUpdate::HomeFurnished;
        GameServer::Get()->SendToParty(notice,pPlayer->GetParty(),acMessage.GetSender());
        return;
    }
    const auto now=std::chrono::steady_clock::now();
    auto& rewards=pParty->RewardStages;
    std::erase_if(rewards,[&](const auto& r){return now>=r.Deadline;});
    if (message.Status>RequestQuestUpdate::Stopped)
    {
        if (message.Repeat||!message.RewardToken||!message.RewardItem||pParty->Members.size()!=2) return;
        auto it=std::find_if(rewards.begin(),rewards.end(),[&](const auto& r){
            return r.Token==message.RewardToken&&r.Quest==message.Id&&r.Stage==message.Stage;
        });
        if (it==rewards.end()) return;
        const auto who=pPlayer->GetId();
        if (who!=it->Source&&who!=it->Peer) return;
        auto findPeer=[&](uint32_t id)->Player* {
            for (auto* p:pParty->Members) if (p->GetId()==id) return p;
            return nullptr;
        };
        auto* source=findPeer(it->Source);
        auto* peer=findPeer(it->Peer);
        if (!source||!peer) return;
        NotifyQuestUpdate notice{};
        notice.Id=it->Quest; notice.Stage=it->Stage; notice.RewardToken=it->Token;
        if (message.Status==RequestQuestUpdate::RewardObserved)
        {
            if (it->Recipient) return;
            if (it->Item&&it->Item!=message.RewardItem) {rewards.erase(it);return;}
            it->Item=message.RewardItem;
            const auto bit=static_cast<uint8_t>(who==it->Source?1:2);
            if (it->Ready&bit) return;
            it->Ready|=bit;
            if (it->Ready==3)
            {
                notice.Status=NotifyQuestUpdate::RewardOffer;
                notice.RewardItem=it->Item; notice.RewardPlayer=it->Peer;
                source->Send(notice);
            }
            return;
        }
        if (it->Item!=message.RewardItem||it->Ready!=3) return;
        notice.RewardItem=it->Item;
        if (message.Status==RequestQuestUpdate::RewardChoose)
        {
            if (who!=it->Source||it->Recipient||
                (message.RewardPlayer!=it->Source&&message.RewardPlayer!=it->Peer)) return;
            it->Recipient=message.RewardPlayer;
            notice.Status=NotifyQuestUpdate::RewardKeep;
            notice.RewardPlayer=it->Recipient;
            findPeer(it->Recipient)->Send(notice);
        }
        else if (message.Status==RequestQuestUpdate::RewardKept&&who==it->Recipient&&message.RewardPlayer==who)
        {
            notice.Status=NotifyQuestUpdate::RewardRemove;
            notice.RewardPlayer=who;
            (who==it->Source?peer:source)->Send(notice);
            rewards.erase(it);
        }
        return;
    }

    // Repeatable/radiant quests are never remotely started. Pair only
    // registered native instances with the same current resolved targets.
    if (message.Repeat)
    {
        if (pParty->Members.size()!=2) return;
        auto& runs=pParty->NativeQuestRuns;
        const auto own=std::find_if(runs.begin(),runs.end(),[&](const auto& r) {
            return r.Quest==message.Id && r.PlayerId==pPlayer->GetId();
        });
        if (message.Status==RequestQuestUpdate::Stopped)
        {
            if (own!=runs.end() && own->Instance==message.Instance)
                InvalidateRepeatRun(runs,message.Id,pPlayer->GetId());
            return;
        }
        if (message.Status==RequestQuestUpdate::Started)
        {
            if (message.Targets.size()>QuestRecovery::MaxTargets) return;
            if (own!=runs.end())
            {
                if (own->Instance==message.Instance)
                {
                    own->Targets=message.Targets;
                    return;
                }
                // A restart is not the previous pair, even for equal targets.
                InvalidateRepeatRun(runs,message.Id,pPlayer->GetId());
            }
            // Keep the native run identity even before aliases resolve.
            runs.push_back({message.Id,pPlayer->GetId(),message.Instance,message.Targets});
            return;
        }
        if (message.Status!=RequestQuestUpdate::StageUpdate||own==runs.end()||
            !QuestRecovery::RefreshRepeatTargets(own->Instance,message.Instance,message.Targets.c_str())) return;
        // The current real stage observation is sufficient to refresh
        // this already registered run; it is not a new native start.
        own->Targets=message.Targets;
        if (own->Targets.empty()) return;
        if ((message.ClientQuestType==0 || message.ClientQuestType==6) && !message.JournalQuest && !bEnableMiscQuestSync)
            return;
        for (auto* peer:pParty->Members)
        {
            if (peer==pPlayer) continue;
            const auto match=std::find_if(runs.begin(),runs.end(),[&](const auto& r) {
                return r.Quest==message.Id && r.PlayerId==peer->GetId() &&
                    QuestRecovery::MatchingRepeatTargets(own->Targets.c_str(),r.Targets.c_str());
            });
            if (match==runs.end()) continue;
            NotifyQuestUpdate notify{};
            notify.Id=message.Id;
            notify.Stage=message.Stage;
            notify.Status=NotifyQuestUpdate::StageUpdate;
            notify.ClientQuestType=message.ClientQuestType;
            notify.JournalQuest=message.JournalQuest;
            notify.Repeat=true;
            notify.LocalStage=message.LocalStage;
            notify.Instance=match->Instance;
            notify.Targets=match->Targets;
            peer->Send(notify);
        }
        return;
    }

    auto& questComponent = pPlayer->GetQuestLogComponent();
    auto& entries = questComponent.QuestContent.Entries;

    auto questIt = std::find_if(entries.begin(), entries.end(), [&message](const auto& e) { return e.Id == message.Id; });

    NotifyQuestUpdate notify{};
    notify.Id = message.Id;
    notify.Stage = message.Stage;
    notify.Status = message.Status;
    notify.ClientQuestType = message.ClientQuestType;
    notify.JournalQuest=message.JournalQuest;
    notify.LocalStage=message.Status==RequestQuestUpdate::StageUpdate&&message.LocalStage;

    if (notify.ClientQuestType == 0 ||  notify.ClientQuestType == 6) // Types None or Miscellaneous. Hard-coded to avoid client header file.
    {
        if (!message.JournalQuest && !bEnableMiscQuestSync)
            return;
        spdlog::debug("{}: syncing type none/misc quest to party, gameId {:X} questStage {} questStatus {} questType {}",
                     __FUNCTION__, notify.Id.LogFormat(), notify.Stage, notify.Status, notify.ClientQuestType);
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

            notify.Status = message.Status==RequestQuestUpdate::Started?
                NotifyQuestUpdate::Started:NotifyQuestUpdate::StageUpdate;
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

    const auto& partyComponent = acMessage.pPlayer->GetParty();

    // A real native event may arrive again after a player loads an
    // earlier ESS. Let the receiver's native IsStageReached decide
    // whether it is still needed. The existing observed-stage set is
    // now also the evidence for recovery, so never record solo or local-
    // only results as shared. Duplicate events do not start a reward round.
    bool first=false;
    if (message.Status==RequestQuestUpdate::StageUpdate&&!message.LocalStage&&
        pParty->Members.size()==2)
        first=pParty->QuestStages[message.Id].insert(message.Stage).second;
    if (message.Status==RequestQuestUpdate::StageUpdate&&
        QuestRecovery::StartRewardRound(first,message.LocalStage,message.RewardCandidate,message.Stage)&&
        pParty->Members.size()==2&&rewards.size()<32)
    {
        auto* peer=pParty->Members[0]==pPlayer?pParty->Members[1]:pParty->Members[0];
        auto token=++pParty->NextRewardToken;
        if (!token) token=++pParty->NextRewardToken;
        PartyService::Party::RewardStage stage{};
        stage.Quest=message.Id; stage.Stage=message.Stage; stage.Token=token;
        stage.Source=pPlayer->GetId(); stage.Peer=peer->GetId();
        stage.Deadline=now+std::chrono::seconds(90);
        rewards.push_back(stage);
        NotifyQuestUpdate ticket{};
        ticket.Id=message.Id; ticket.Stage=message.Stage;
        ticket.Status=NotifyQuestUpdate::RewardStage;
        ticket.RewardToken=token; ticket.RewardPlayer=stage.Source;
        pPlayer->Send(ticket);
        peer->Send(ticket);
    }

    // Stop removes only the sender's live record; another client must finish natively.
    if (message.Status!=RequestQuestUpdate::Stopped)
    {
        GameServer::Get()->SendToParty(notify, partyComponent, acMessage.GetSender());
        RuntimeDiagnostics::RecordLazy("quest_server_dispatch",[&]{return fmt::format(
            "player={} base={} mod={} stage={} status={} first={}",pPlayer->GetId(),
            notify.Id.BaseId,notify.Id.ModId,notify.Stage,static_cast<unsigned>(notify.Status),first);});
    }
}
