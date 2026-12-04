#include <Components.h>
#include <Game/Player.h>
#include <HomeScope.h>
#include <Messages/WorldEncounterMessages.h>
#include <Services/CampaignAccess.h>
#include <Services/OverlayService.h>
#include <Services/PartyService.h>
#include <Events/PlayerLeaveEvent.h>
#include <World.h>
#include <cstdlib>

void OverlayService::OnWorldEncounter(const PacketEvent<RequestWorldEncounter>& event) noexcept
{
    using WorldEncounter::Reply;
    using WorldEncounter::Request;
    auto& player = *event.pPlayer;
    const auto& request = event.Packet;
    const auto campaign = CampaignAccess::Authority().Campaign;
    const auto playerId = player.GetId();
    if (!campaign || !CampaignAccess::Character(player)) return;

    try
    {
        auto* party = m_world.GetPartyService().GetPlayerParty(&player);
        const auto groupReady = [&]
        {
            if (!party || party->Members.size() != 2) return false;
            for (const auto* member : party->Members)
                if (!member || !m_encounterReady.contains(member->GetId()) ||
                    !CampaignAccess::Character(*member)) return false;
            return true;
        };
        if (request.Kind == Request::Ready)
        {
            m_encounterReady.insert(playerId);
            if (groupReady())
            {
                NotifyWorldEncounter response{};
                response.Kind = Reply::Enabled;
                for (auto* member : party->Members) member->Send(response);
            }
            return;
        }

        if (!request.Trigger || !request.Nonce || HomeScope::Private(request.Trigger.ModId) ||
            request.Nonce > INT32_MAX || request.Trigger.ModId == UINT32_MAX || !m_encounterReady.contains(playerId)) return;

        const auto key = std::pair{campaign, request.Trigger.LogFormat()};
        auto run = m_encounters.find(key);
        if (request.Kind != Request::Start)
        {
            if (run == m_encounters.end() || run->second.PlayerId != playerId || run->second.Nonce != request.Nonce)
                return;
            if (request.Kind == Request::Entered)
                run->second.Entered = true;
            else if ((request.Kind == Request::Cancel && !run->second.Entered) ||
                     (request.Kind == Request::Rearm && run->second.Entered))
                m_encounters.erase(run);
            return;
        }

        NotifyWorldEncounter response{};
        response.Kind = Reply::Denied;
        response.Trigger = request.Trigger;
        response.Nonce = request.Nonce;
        const auto& presence = player.GetCellComponent();
        const auto distance = GridCellCoords::m_gridsToLoad / 2;
        const bool nearTrigger =
            std::abs(int64_t{presence.CenterCoords.X} - request.Grid.X) <= distance &&
            std::abs(int64_t{presence.CenterCoords.Y} - request.Grid.Y) <= distance;
        if (groupReady() && nearTrigger && request.LocationEpoch && request.LocationEpoch == player.LocationEpoch() &&
            player.GetCharacter() && request.Cell && request.WorldSpace && !presence.HasExteriorEstate() &&
            !HomeScope::Private(request.Cell.ModId) && !HomeScope::Private(request.WorldSpace.ModId) &&
            presence.IsInRange(CellIdComponent{request.Cell, request.WorldSpace, request.Grid}, false))
        {
            if (run == m_encounters.end())
                run = m_encounters.emplace(key, EncounterRun{playerId, request.Nonce, false}).first;
            if (run->second.PlayerId == playerId && run->second.Nonce == request.Nonce && !run->second.Entered)
                response.Kind = Reply::Granted;
        }
        player.Send(response);
    }
    catch (const std::exception& e)
    {
        spdlog::error("STM encounter request failed: {}", e.what());
    }
}

void OverlayService::OnEncounterPlayerLeft(const PlayerLeaveEvent& event) noexcept
{
    m_encounterReady.erase(event.pPlayer->GetId());
    // A grant can have reached Papyrus before a connection failed. Only a
    // cancel from the client that revoked its permit proves it did not enter.
}
