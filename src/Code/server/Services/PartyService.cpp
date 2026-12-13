#include <Services/PartyService.h>
#include <Components.h>
#include <DiagnosticSession.h>
#include <GameServer.h>

#include <Events/PlayerJoinEvent.h>
#include <Events/PlayerLeaveEvent.h>
#include <Events/UpdateEvent.h>

#include <Messages/NotifyPlayerList.h>
#include <Messages/NotifyPlayerCellChanged.h>
#include <cmath>
#include <Messages/NotifyPartyInfo.h>
#include <Messages/NotifyPartyInvite.h>
#include <Messages/PartyInviteRequest.h>
#include <Messages/PartyAcceptInviteRequest.h>
#include <Messages/PartyLeaveRequest.h>
#include <Messages/NotifyPartyJoined.h>
#include <Messages/NotifyPartyLeft.h>
#include <Messages/PartyCreateRequest.h>
#include <Messages/PartyChangeLeaderRequest.h>
#include <Messages/PartyKickRequest.h>
#include <Messages/NotifyPlayerJoined.h>
#include <Messages/RequestPairedSave.h>
#include <Messages/NotifyPairedSave.h>

PartyService::PartyService(World& aWorld, entt::dispatcher& aDispatcher) noexcept
    : m_world(aWorld)
    , m_updateEvent(aDispatcher.sink<UpdateEvent>().connect<&PartyService::OnUpdate>(this))
    , m_playerJoinConnection(aDispatcher.sink<PlayerJoinEvent>().connect<&PartyService::OnPlayerJoin>(this))
    , m_playerLeaveConnection(aDispatcher.sink<PlayerLeaveEvent>().connect<&PartyService::OnPlayerLeave>(this))
    , m_partyInviteConnection(aDispatcher.sink<PacketEvent<PartyInviteRequest>>().connect<&PartyService::OnPartyInvite>(this))
    , m_partyAcceptInviteConnection(aDispatcher.sink<PacketEvent<PartyAcceptInviteRequest>>().connect<&PartyService::OnPartyAcceptInvite>(this))
    , m_partyLeaveConnection(aDispatcher.sink<PacketEvent<PartyLeaveRequest>>().connect<&PartyService::OnPartyLeave>(this))
    , m_partyCreateConnection(aDispatcher.sink<PacketEvent<PartyCreateRequest>>().connect<&PartyService::OnPartyCreate>(this))
    , m_partyChangeLeaderConnection(aDispatcher.sink<PacketEvent<PartyChangeLeaderRequest>>().connect<&PartyService::OnPartyChangeLeader>(this))
    , m_partyKickConnection(aDispatcher.sink<PacketEvent<PartyKickRequest>>().connect<&PartyService::OnPartyKick>(this))
    , m_pairedSaveConnection(aDispatcher.sink<PacketEvent<RequestPairedSave>>().connect<&PartyService::OnPairedSave>(this))
{
}

const PartyService::Party* PartyService::GetById(uint32_t aId) const noexcept
{
    auto itor = m_parties.find(aId);
    if (itor != std::end(m_parties))
        return &itor->second;

    return nullptr;
}

bool PartyService::IsPlayerInParty(Player* const apPlayer) const noexcept
{
    if (!apPlayer) return false;
    const auto id=apPlayer->GetParty().JoinedPartyId;
    const auto* party=id?GetById(*id):nullptr;
    return party && std::find(party->Members.begin(),party->Members.end(),apPlayer)!=party->Members.end();
}

bool PartyService::IsPlayerLeader(const Player* const apPlayer) const noexcept
{
    const auto& inviterPartyComponent = apPlayer->GetParty();
    if (inviterPartyComponent.JoinedPartyId)
    {
        if (const auto* const pParty = GetById(*inviterPartyComponent.JoinedPartyId))
            return pParty->LeaderPlayerId == apPlayer->GetId();
    }

    return false;
}

PartyService::Party* PartyService::GetPlayerParty(Player* const apPlayer) noexcept
{
    if (!IsPlayerInParty(apPlayer)) return nullptr;
    return &m_parties[*apPlayer->GetParty().JoinedPartyId];
}

void PartyService::OnUpdate(const UpdateEvent& acEvent) noexcept
{
    const auto cCurrentTick = GameServer::Get()->GetTick();
    // The existing movement ECS is the source. No extra client position
    // stream, actors outside the replication grid, or server pathfinder.
    if (cCurrentTick>=m_nextLocatorUpdate)
    {
        m_nextLocatorUpdate=cCurrentTick+500;
        for (auto& [partyId,party]:m_parties)
        {
            // TiltedPhoques::Map exposes const iterator values; use its mutable lookup.
            UpdatePairedSave(m_parties[partyId],cCurrentTick);
            if (party.Members.size()!=2) continue;
            for (auto* sender:party.Members)
            {
                if (!sender||!sender->GetCharacter()) continue;
                const auto actor=*sender->GetCharacter();
                const auto* movement=m_world.try_get<MovementComponent>(actor);
                const auto* cell=m_world.try_get<CellIdComponent>(actor);
                const auto* owner=m_world.try_get<OwnerComponent>(actor);
                const auto* character=m_world.try_get<CharacterComponent>(actor);
                const auto& declared=sender->GetCellComponent();
                if (!movement||!cell||!owner||owner->GetOwner()!=sender||!character||!character->IsPlayer()||
                    !cell->Cell||cell->Cell!=declared.Cell||cell->WorldSpaceId!=declared.WorldSpaceId) continue;
                // Do not publish old-world coordinates in a newly announced cell.
                if (movement->Tick>cCurrentTick+1000||
                    (cCurrentTick>=movement->Tick&&cCurrentTick-movement->Tick>5000)) continue;
                const auto& pos=movement->Position;
                if (!std::isfinite(pos.x)||!std::isfinite(pos.y)||!std::isfinite(pos.z)||
                    std::abs(pos.x)>=1048576.f||std::abs(pos.y)>=1048576.f||std::abs(pos.z)>=1048576.f) continue;
                NotifyPlayerCellChanged snapshot{};
                snapshot.PlayerId=sender->GetId();snapshot.CellId=cell->Cell;
                snapshot.WorldSpaceId=cell->WorldSpaceId;snapshot.HasPosition=true;snapshot.Position=pos;
                for (auto* peer:party.Members) if (peer&&peer!=sender) peer->Send(snapshot);
            }
        }
    }
    if (m_nextInvitationExpire > cCurrentTick)
        return;

    // Only expire once every 10 seconds
    m_nextInvitationExpire = cCurrentTick + 10000;

    // Invitations live on Player, not on the character registry.
    for (auto* player : m_world.GetPlayerManager())
    {
        auto& partyComponent = player->GetParty();
        auto itor = std::begin(partyComponent.Invitations);
        while (itor != std::end(partyComponent.Invitations))
        {
            if (itor->second <= cCurrentTick)
            {
                itor = partyComponent.Invitations.erase(itor);
            }
            else
            {
                ++itor;
            }
        }
    }
}

void PartyService::OnPartyCreate(const PacketEvent<PartyCreateRequest>& acPacket) noexcept
{
    Player* const player = acPacket.pPlayer;
    auto& inviterPartyComponent = player->GetParty();

    spdlog::debug("[PartyService]: Received request to create party");

    if (!inviterPartyComponent.JoinedPartyId) // Ensure not in party
    {
        uint32_t partyId = m_nextId++;
        Party& party = m_parties[partyId];
        party.Members.push_back(player);
        party.LeaderPlayerId = player->GetId();
        inviterPartyComponent.JoinedPartyId = partyId;

        spdlog::debug("[PartyService]: Created party for {}", player->GetId());
        SendPartyJoinedEvent(party, player);

        if (m_parties.size() == 1 && GameServer::Get()->AllowsAutoPartyJoin())
        {
            for (Player* otherPlayer : m_world.GetPlayerManager())
            {
                if (otherPlayer->GetId() != player->GetId() && !otherPlayer->GetParty().JoinedPartyId)
                {
                    party.QuestStages.clear();
                    party.SelectedQuickInitiator=0;
                    party.NativeQuestRuns.clear();
                    party.Members.push_back(otherPlayer);
                    otherPlayer->GetParty().JoinedPartyId = partyId;

                    SendPartyJoinedEvent(party, otherPlayer);
                }
            }

            BroadcastPartyInfo(partyId);
        }
    }
}

void PartyService::OnPartyChangeLeader(const PacketEvent<PartyChangeLeaderRequest>& acPacket) noexcept
{
    auto& message = acPacket.Packet;
    Player* const player = acPacket.pPlayer;
    Player* const pNewLeader = m_world.GetPlayerManager().GetById(message.PartyMemberPlayerId);

    spdlog::debug("[PartyService]: Received request to change party leader to {}", message.PartyMemberPlayerId);

    if (!pNewLeader)
    {
        spdlog::error("[PartyService]: Player {} does not exist. Cannot change party leader", message.PartyMemberPlayerId);
        return;
    }

    auto& inviterPartyComponent = player->GetParty();
    if (IsPlayerInParty(player))
    {
        Party& party = m_parties[*inviterPartyComponent.JoinedPartyId];
        if (party.LeaderPlayerId == player->GetId())
        {
            for (auto& pPlayer : party.Members)
            {
                if (pPlayer->GetId() == pNewLeader->GetId())
                {
                    party.LeaderPlayerId = pPlayer->GetId();
                    party.CachedWeather={};
                    party.CachedWeatherCell={};party.CachedWeatherWorld={};
                    spdlog::debug("[PartyService]: Changed party leader to {}, updating party members.", party.LeaderPlayerId);
                    BroadcastPartyInfo(*inviterPartyComponent.JoinedPartyId);
                    break;
                }
            }
        }
    }
}

void PartyService::OnPartyKick(const PacketEvent<PartyKickRequest>& acPacket) noexcept
{
    auto& message = acPacket.Packet;
    Player* const player = acPacket.pPlayer;
    Player* const pKick = m_world.GetPlayerManager().GetById(message.PartyMemberPlayerId);

    spdlog::debug("[PartyService]: Received request to change party leader to {}", message.PartyMemberPlayerId);

    if (!pKick || pKick==player || !IsPlayerInParty(player) || !IsPlayerInParty(pKick) ||
        player->GetParty().JoinedPartyId!=pKick->GetParty().JoinedPartyId)
    {
        spdlog::error("[PartyService]: Player {} does not exist. Cannot kick", message.PartyMemberPlayerId);
        return;
    }

    auto& inviterPartyComponent = player->GetParty();
    if (IsPlayerInParty(player))
    {
        Party& party = m_parties[*inviterPartyComponent.JoinedPartyId];
        if (party.LeaderPlayerId == player->GetId())
        {
            spdlog::debug("[PartyService]: Kicking player {} from party", pKick->GetId());
            RemovePlayerFromParty(pKick);
            BroadcastPlayerList(pKick);
        }
    }
}

void PartyService::OnPlayerJoin(const PlayerJoinEvent& acEvent) noexcept
{
    BroadcastPlayerList();

    NotifyPlayerJoined notify{};
    notify.PlayerId = acEvent.pPlayer->GetId();
    notify.Username = acEvent.pPlayer->GetUsername();

    notify.WorldSpaceId = acEvent.WorldSpaceId;
    notify.CellId = acEvent.CellId;

    notify.Level = acEvent.pPlayer->GetLevel();

    spdlog::debug("[Party] New notify player {:x} {}", notify.PlayerId, notify.Username.c_str());

    GameServer::Get()->SendToPlayers(notify, acEvent.pPlayer);

    if (!acEvent.pPlayer->GetParty().JoinedPartyId && m_parties.size() == 1 && GameServer::Get()->AllowsAutoPartyJoin())
    {
        for (Player* player : m_world.GetPlayerManager())
        {
            if (IsPlayerInParty(player))
            {
                auto& playerPartyComponent = player->GetParty();
                Party& party = m_parties[*playerPartyComponent.JoinedPartyId];

                party.QuestStages.clear();
                party.SelectedQuickInitiator=0;
                party.NativeQuestRuns.clear();
                if(party.Save.Token)SendPairedSave(party,party.Save.Stage==PairedSave::Write?PairedSave::Partial:PairedSave::Cancelled);
                party.Save={};party.NextSave=0;
                party.Members.push_back(acEvent.pPlayer);
                acEvent.pPlayer->GetParty().JoinedPartyId = *playerPartyComponent.JoinedPartyId;

                SendPartyJoinedEvent(party, acEvent.pPlayer);

                BroadcastPartyInfo(*playerPartyComponent.JoinedPartyId);

                break;
            }
        }
        
    }
}

void PartyService::OnPartyInvite(const PacketEvent<PartyInviteRequest>& acPacket) noexcept
{
    auto& message = acPacket.Packet;

    // Make sure the player we invite exists
    Player* const pInvitee = m_world.GetPlayerManager().GetById(message.PlayerId);
    Player* const pInviter = acPacket.pPlayer;

    // If both players are available and they are different
    if (pInvitee && pInvitee != pInviter)
    {
        auto& inviterPartyComponent = pInviter->GetParty();
        auto& inviteePartyComponent = pInvitee->GetParty();

        spdlog::debug("[PartyService]: Got party invite from {}", pInviter->GetId());

        if (!IsPlayerInParty(pInviter))
        {
            spdlog::debug("[PartyService]: Inviter not in party, cancelling invite.");
            return;
        }
        else if (inviteePartyComponent.JoinedPartyId)
        {
            spdlog::debug("[PartyService]: Invitee in party already, cancelling invite.");
            return;
        }

        auto& party = m_parties[*inviterPartyComponent.JoinedPartyId];
        if (party.LeaderPlayerId != pInviter->GetId())
        {
            spdlog::debug("[PartyService]: Inviter not party leader, cancelling invite.");
            return;
        }

        // Expire in 60 seconds
        const auto cExpiryTick = GameServer::Get()->GetTick() + 60000;
        inviteePartyComponent.Invitations[pInviter] = cExpiryTick;

        NotifyPartyInvite notification;
        notification.InviterId = pInviter->GetId();
        notification.ExpiryTick = cExpiryTick;

        spdlog::debug("[PartyService]: Sending party invite to {}", pInvitee->GetId());
        pInvitee->Send(notification);
    }
}

void PartyService::OnPartyAcceptInvite(const PacketEvent<PartyAcceptInviteRequest>& acPacket) noexcept
{
    auto& message = acPacket.Packet;

    Player* const pInviter = m_world.GetPlayerManager().GetById(message.InviterId);
    Player* pSelf = acPacket.pPlayer;

    spdlog::debug("[PartyService]: Got party accept request from {}", pSelf->GetId());

    // If both players are available and they are different
    if (pInviter && pInviter != pSelf)
    {
        auto& inviterPartyComponent = pInviter->GetParty();
        auto& selfPartyComponent = pSelf->GetParty();

        // Check if we have this invitation so people don't invite themselves
        auto invitation=selfPartyComponent.Invitations.find(pInviter);
        if (invitation==selfPartyComponent.Invitations.end()) return;
        const auto expires=invitation->second;
        selfPartyComponent.Invitations.erase(invitation);
        if (expires<=GameServer::Get()->GetTick()) return;

        spdlog::debug("[PartyService]: Invite found, processing.");
        if (!inviterPartyComponent.JoinedPartyId) // Ensure inviter is in a party otherwise break
        {
            spdlog::debug("[PartyService]: Inviter not in party. Cancelling.");
            return;
        }

        auto partyId = *inviterPartyComponent.JoinedPartyId;
        if (!GetPlayerParty(pInviter)) return;
        Party& party = m_parties[partyId];

        if (party.LeaderPlayerId != pInviter->GetId())
        {
            spdlog::debug("[PartyService]: Inviter is not party leader. Cancelling.");
            return;
        }

        if (selfPartyComponent.JoinedPartyId) // Remove from party if in one already. TODO: Decide if player needs to be out of party first
        {
            spdlog::debug("[PartyService]: Invitee already in party, cancelling.");
            // RemovePlayerFromParty(pSelf, false); // skip sending left event, will override with SendPartyJoinedEvent
            return;
        }

        party.QuestStages.clear();
        party.SelectedQuickInitiator=0;
        party.NativeQuestRuns.clear();
        if(party.Save.Token)SendPairedSave(party,party.Save.Stage==PairedSave::Write?PairedSave::Partial:PairedSave::Cancelled);
        party.Save={};party.NextSave=0;
        party.Members.push_back(pSelf);
        selfPartyComponent.JoinedPartyId = partyId;

        spdlog::debug("[PartyService]: Added invitee to party, sending events");
        SendPartyJoinedEvent(party, pSelf);
        BroadcastPartyInfo(partyId);
    }
}

void PartyService::OnPartyLeave(const PacketEvent<PartyLeaveRequest>& acPacket) noexcept
{
    RemovePlayerFromParty(acPacket.pPlayer);
}

void PartyService::OnPlayerLeave(const PlayerLeaveEvent& acEvent) noexcept
{
    RemovePlayerFromParty(acEvent.pPlayer);
    BroadcastPlayerList(acEvent.pPlayer);
}

void PartyService::RemovePlayerFromParty(Player* apPlayer) noexcept
{
    if (!apPlayer) return;
    // The key is a Player pointer. Retire invitations before its address
    // can be reused, including when a leader leaves and creates a new party.
    for (auto* other:m_world.GetPlayerManager())
        other->GetParty().Invitations.erase(apPlayer);
    auto* pPartyComponent = &apPlayer->GetParty();
    pPartyComponent->Invitations.clear();
    spdlog::debug("[PartyService]: Removing player from party.");

    if (pPartyComponent->JoinedPartyId)
    {
        auto id = *pPartyComponent->JoinedPartyId;

        auto* current=GetPlayerParty(apPlayer);
        if (!current)
        {
            pPartyComponent->JoinedPartyId.reset();
            apPlayer->Send(NotifyPartyLeft{});
            GameServer::Get()->SendGameplaySettings(apPlayer->GetConnectionId());
            return;
        }
        Party& party=*current;
        auto& members = party.Members;
        if(party.Save.Token)SendPairedSave(party,party.Save.Stage==PairedSave::Write?PairedSave::Partial:PairedSave::Cancelled);
        party.Save={};party.NextSave=0;

        members.erase(std::find(std::begin(members), std::end(members), apPlayer));
        party.NativeQuestRuns.clear();
        party.RewardStages.clear();
        party.QuestStages.clear();
        party.SelectedQuickInitiator=0;
        party.Lumber={};

        if (members.empty())
        {
            m_parties.erase(id);
        }
        else
        {
            if (party.LeaderPlayerId == apPlayer->GetId())
            {
                party.LeaderPlayerId = members.at(0)->GetId(); // Reassign party leader
                party.CachedWeather={};
                party.CachedWeatherCell={};party.CachedWeatherWorld={};
                spdlog::debug("[PartyService]: Leader left, reassigned party leader to {}", party.LeaderPlayerId);
            }
            spdlog::debug("[PartyService]: Updating other party players of removal.");
            BroadcastPartyInfo(id);
        }

        pPartyComponent->JoinedPartyId.reset();

        spdlog::debug("[PartyService]: Sending party left event to player.");
        NotifyPartyLeft leftMessage;
        apPlayer->Send(leftMessage);
        GameServer::Get()->SendGameplaySettings(apPlayer->GetConnectionId());
    }
}

void PartyService::BroadcastPlayerList(Player* apPlayer) const noexcept
{
    auto pIgnoredPlayer = apPlayer;
    for (auto pSelf : m_world.GetPlayerManager())
    {
        if (pIgnoredPlayer == pSelf)
            continue;

        NotifyPlayerList playerList;
        for (auto pPlayer : m_world.GetPlayerManager())
        {
            if (pSelf == pPlayer)
                continue;

            if (pIgnoredPlayer == pPlayer)
                continue;

            playerList.Players[pPlayer->GetId()] = pPlayer->GetUsername();
        }

        pSelf->Send(playerList);
    }
}

void PartyService::BroadcastPartyInfo(uint32_t aPartyId) const noexcept
{
    auto itor = m_parties.find(aPartyId);
    if (itor == std::end(m_parties))
        return;

    auto& party = itor->second;
    auto& members = party.Members;

    NotifyPartyInfo message;
    message.LeaderPlayerId = party.LeaderPlayerId;

    for (auto pPlayer : members)
    {
        message.PlayerIds.push_back(pPlayer->GetId());
    }

    for (auto pPlayer : members)
    {
        message.IsLeader = pPlayer->GetId() == party.LeaderPlayerId;
        pPlayer->Send(message);
        GameServer::Get()->SendGameplaySettings(pPlayer->GetConnectionId());
    }
}

void PartyService::SendPartyJoinedEvent(Party& aParty, Player* aPlayer) noexcept
{
    NotifyPartyJoined joinedMessage;
    joinedMessage.LeaderPlayerId = aParty.LeaderPlayerId;
    joinedMessage.IsLeader = aParty.LeaderPlayerId == aPlayer->GetId();
    for (auto pPlayer : aParty.Members)
    {
        joinedMessage.PlayerIds.push_back(pPlayer->GetId());
    }
    spdlog::debug("[PartyService]: Sending party join event to player");
    aPlayer->Send(joinedMessage);
}

void PartyService::SendPairedSave(Party& party,PairedSave::Phase phase) noexcept
{
    NotifyPairedSave message;message.Token=party.Save.Token;message.Phase=phase;
    message.Quick=party.Save.Quick;message.Initiator=party.Save.Quick?party.Save.First:0;
    unsigned delivered=0;
    for(auto* player:party.Members)
    {
        if(!player||(player->GetId()!=party.Save.First&&player->GetId()!=party.Save.Second))continue;
        if(player->Send(message))++delivered;
        else if(phase==PairedSave::Write)break; // no reason to start the other write after refusal
    }
    RuntimeDiagnostics::RecordLazy("paired_save_dispatch",[&]{return
        "token="+std::to_string(message.Token)+" phase="+std::to_string(static_cast<unsigned>(phase))+
        " quick="+std::to_string(message.Quick)+" queued="+std::to_string(delivered);});
    if(delivered!=2 && (phase==PairedSave::Prepare || phase==PairedSave::Write))
    {
        // A refused enqueue cannot yield two replies. Never retry a write.
        SendPairedSave(party,phase==PairedSave::Prepare?PairedSave::Cancelled:PairedSave::Partial);
        party.Save={};
    }
}

void PartyService::OnPairedSave(const PacketEvent<RequestPairedSave>& event) noexcept
{
    auto* player=event.pPlayer;
    auto* party=player?GetPlayerParty(player):nullptr;
    if(!player)return;
    const auto& msg=event.Packet;
    if(msg.Phase==PairedSave::QuickStart)
    {
        auto* server=GameServer::Get();
        auto reject=[&]{
            NotifyPairedSave reply;reply.Token=msg.Token;reply.Phase=PairedSave::Cancelled;
            reply.Quick=true;reply.Initiator=player->GetId();player->Send(reply);
        };
        const auto wall=static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
        if(!PairedSave::ValidQuickToken(msg.Token,party?party->LastSaveToken:0,wall)||!msg.Success||!party||party->Members.size()!=2||
            !server->PairQuickSavesEnabled()||
            !player->GetCharacter())
        {reject();return;}
        auto* peer=party->Members[0]==player?party->Members[1]:party->Members[0];
        if(!peer||peer==player||!peer->GetCharacter()||
            PairedSave::QuickInitiator(party->SelectedQuickInitiator,player->GetId(),peer->GetId(),
                server->IsLocalSaveHost(player->GetConnectionId()),server->IsLocalSaveHost(peer->GetConnectionId()))!=player->GetId()||
            party->Save.Stage==PairedSave::Write)
        {reject();return;}
        if(party->Save.Token)SendPairedSave(*party,PairedSave::Cancelled);
        // Host's native quicksave already exists. Never wait for the guest
        // before preserving it, and do not write the host twice.
        party->LastSaveToken=msg.Token;
        party->Save.Start(msg.Token,player->GetId(),peer->GetId(),server->GetTick(),true);
        SendPairedSave(*party,PairedSave::Prepare);
        return;
    }
    if(!party||party->Members.size()!=2||!party->Save.Token||
        !party->Save.SameMembers(party->Members[0]->GetId(),party->Members[1]->GetId()))return;
    const auto phase=party->Save.Reply(msg.Token,player->GetId(),msg.Phase,msg.Success,GameServer::Get()->GetTick());
    if(phase==PairedSave::Idle)return;
    SendPairedSave(*party,phase);
    PairedSave::RetryPreparation(phase,party->Save.Quick||party->Save.Retry,GameServer::Get()->GetTick(),party->NextSave,party->SaveRetried);
    if(phase!=PairedSave::Write)party->Save={};
}

void PartyService::UpdatePairedSave(Party& party,uint64_t now) noexcept
{
    const auto minutes=GameServer::Get()->GetPeriodicSaveMinutes();
    const bool duo=party.Members.size()==2&&party.Members[0]&&party.Members[1]&&
        party.Members[0]->GetCharacter()&&party.Members[1]->GetCharacter();
    const bool intervalChanged=minutes!=party.SaveMinutes;
    if(!duo||intervalChanged){party.NextSave=0;party.SaveMinutes=minutes;}
    if(party.Save.Token&&(!duo||(party.Save.Quick?!GameServer::Get()->PairQuickSavesEnabled():intervalChanged)))
    {
        SendPairedSave(party,party.Save.Stage==PairedSave::Write?PairedSave::Partial:PairedSave::Cancelled);
        party.Save={};
    }
    if(!duo)return;
    if(party.Save.Token)
    {
        const auto phase=party.Save.Expired(now);
        PairedSave::RetryPreparation(phase,party.Save.Quick||party.Save.Retry,now,party.NextSave,party.SaveRetried);
        if(phase!=PairedSave::Idle){SendPairedSave(party,phase);party.Save={};}
        return;
    }
    if(!minutes)return;
    const auto interval=uint64_t(minutes)*60000;
    if(!party.NextSave)
    {
        party.NextSave=now+interval;
        party.SaveRetried=false;
        RuntimeDiagnostics::RecordLazy("periodic_save_scheduled",[minutes]{return "minutes="+std::to_string(minutes);});
        return;
    }
    if(now<party.NextSave)return;
    // After the retry, restore the normal cadence even on a second refusal.
    party.NextSave=now+interval;
    const auto wall=static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    party.LastSaveToken=(std::max)(party.LastSaveToken+1,wall);
    party.Save.Start(party.LastSaveToken,party.Members[0]->GetId(),party.Members[1]->GetId(),now);
    party.Save.Retry=party.SaveRetried;
    party.SaveRetried=false;
    SendPairedSave(party,PairedSave::Prepare);
}

void PartyService::ResetPlayerWorld(Player& player) noexcept
{
    auto* party=GetPlayerParty(&player);
    if(!party)return;
    if(party->Save.Token)
        SendPairedSave(*party,party->Save.Stage==PairedSave::Write?PairedSave::Partial:PairedSave::Cancelled);
    party->Save={};party->NextSave=0;
    auto& runs=party->NativeQuestRuns;
    runs.erase(std::remove_if(runs.begin(),runs.end(),[&](const auto& run){return run.PlayerId==player.GetId();}),runs.end());
    // A reward round is only pending evidence about two native copies.
    // After an ESS reload it must not authorize removal on the other
    // client. Keep actual inventory and observed shared stages untouched.
    std::erase_if(party->RewardStages,[&](const auto& reward){
        return reward.Source==player.GetId()||reward.Peer==player.GetId();
    });
    // Completed shared stages and live lumber balance survive a reload.
    // Old local reports need a new ticket.
    if(auto* report=party->Lumber.Find(player.GetId()))
    {report->Ticket=0;report->Sequence=0;report->Count.reset();}
}

void PartyService::RefreshPlayer(Player& player) noexcept
{
    NotifyPlayerList list;
    for(auto* peer:m_world.GetPlayerManager())
        if(peer!=&player)list.Players[peer->GetId()]=peer->GetUsername();
    player.Send(list);
    if(auto* party=GetPlayerParty(&player))SendPartyJoinedEvent(*party,&player);
    else player.Send(NotifyPartyLeft{});
}
