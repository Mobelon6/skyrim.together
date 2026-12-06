#include <GameServer.h>
#include <Components.h>

#include <World.h>
#include <Services/QuestService.h>

#include <Messages/RequestQuestUpdate.h>
#include <Messages/NotifyQuestUpdate.h>

#include <Setting.h>
namespace
{
Console::Setting bEnableMiscQuestSync{"Gameplay:bEnableMiscQuestSync", "(Experimental) Syncs miscellaneous quests when possible", false};

}

QuestService::QuestService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_questUpdateConnection = aDispatcher.sink<PacketEvent<RequestQuestUpdate>>().connect<&QuestService::OnQuestChanges>(this);
}

void QuestService::OnQuestChanges(const PacketEvent<RequestQuestUpdate>& acMessage) noexcept
{
    const auto& message = acMessage.Packet;

    auto* pPlayer = acMessage.pPlayer;
    auto* pParty=m_world.GetPartyService().GetPlayerParty(pPlayer);
    if (!pParty || !message.Id || message.Status>RequestQuestUpdate::Stopped) return;

    // Repeatable/radiant quests are never remotely started. Pair only
    // actual starts from both clients with the same resolved native targets.
    if (message.Repeat)
    {
        auto& runs=pParty->NativeQuestRuns;
        const auto own=std::find_if(runs.begin(),runs.end(),[&](const auto& r) {
            return r.Quest==message.Id && r.PlayerId==pPlayer->GetId();
        });
        if (message.Status==RequestQuestUpdate::Stopped)
        {
            if (own!=runs.end() && own->Instance==message.Instance)
                std::erase_if(runs,[&](const auto& r){return r.Quest==message.Id;});
            return;
        }
        if (message.Status==RequestQuestUpdate::Started)
        {
            if (own!=runs.end())
            {
                if (own->Instance==message.Instance) return;
                // A restart is not the previous pair, even for equal targets.
                std::erase_if(runs,[&](const auto& r){return r.Quest==message.Id;});
            }
            if (!message.Targets.empty() && message.Targets.size()<=2048)
                runs.push_back({message.Id,pPlayer->GetId(),message.Instance,message.Targets});
            return;
        }
        if (own==runs.end() || own->Instance!=message.Instance ||
            message.Targets.empty() || own->Targets!=message.Targets) return;
        if ((message.ClientQuestType==0 || message.ClientQuestType==6) && !message.JournalQuest && !bEnableMiscQuestSync)
            return;
        for (auto* peer:pParty->Members)
        {
            if (peer==pPlayer) continue;
            const auto match=std::find_if(runs.begin(),runs.end(),[&](const auto& r) {
                return r.Quest==message.Id && r.PlayerId==peer->GetId() && r.Targets==own->Targets;
            });
            if (match==runs.end()) continue;
            NotifyQuestUpdate notify{};
            notify.Id=message.Id;
            notify.Stage=message.Stage;
            notify.Status=NotifyQuestUpdate::StageUpdate;
            notify.ClientQuestType=message.ClientQuestType;
            notify.JournalQuest=message.JournalQuest;
            notify.Repeat=true;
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

    const auto& partyComponent = acMessage.pPlayer->GetParty();

    // Party members' scripts often reach the same stage on their own, only relay it once
    if (message.Status == RequestQuestUpdate::StageUpdate)
    {
        if (!pParty->QuestStages[message.Id].insert(message.Stage).second)
        {
            spdlog::debug("Dropped duplicate quest stage from player {}, quest: {:X}, stage: {}", pPlayer->GetId(), message.Id.LogFormat(), message.Stage);
            return;
        }
    }
    else
    {
        // A started quest has run none of its stages yet, a stopped one may run them again when restarted
        pParty->QuestStages.erase(message.Id);
    }

    // Stop removes only the sender's live record; another client must finish natively.
    if (message.Status!=RequestQuestUpdate::Stopped)
        GameServer::Get()->SendToParty(notify, partyComponent, acMessage.GetSender());
}
