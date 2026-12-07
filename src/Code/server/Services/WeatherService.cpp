#include <Services/WeatherService.h>
#include <Services/PartyService.h>
#include <Components.h>
#include <GameServer.h>
#include <World.h>
#include "Game/Player.h"
#include <Messages/RequestWeatherChange.h>
#include <Messages/NotifyWeatherChange.h>
#include <Messages/RequestCurrentWeather.h>

WeatherService::WeatherService(World& aWorld, entt::dispatcher& aDispatcher) noexcept
    :m_world(aWorld)
{
    m_weatherChangeConnection=aDispatcher.sink<PacketEvent<RequestWeatherChange>>().connect<&WeatherService::OnWeatherChange>(this);
    m_currentWeatherConnection=aDispatcher.sink<PacketEvent<RequestCurrentWeather>>().connect<&WeatherService::OnRequestCurrentWeather>(this);
}

void WeatherService::OnWeatherChange(const PacketEvent<RequestWeatherChange>& event) const noexcept
{
    auto* player=event.pPlayer;
    auto* party=player?m_world.GetPartyService().GetPlayerParty(player):nullptr;
    if(!party||party->LeaderPlayerId!=player->GetId()||!player->GetCharacter()||
        !player->GetCellComponent()||!event.Packet.Id)return;

    const auto& origin=player->GetCellComponent();
    party->CachedWeather=event.Packet.Id;
    party->CachedWeatherCell=origin.Cell;
    party->CachedWeatherWorld=origin.WorldSpaceId;
    NotifyWeatherChange notify{};
    notify.Id=party->CachedWeather;
    GameServer::Get()->SendToPartyInRange(notify,player->GetParty(),*player->GetCharacter(),player);
}

void WeatherService::OnRequestCurrentWeather(const PacketEvent<RequestCurrentWeather>& event) const noexcept
{
    auto* player=event.pPlayer;
    auto* party=player?m_world.GetPartyService().GetPlayerParty(player):nullptr;
    if(!party||!party->CachedWeather||party->LeaderPlayerId==player->GetId()||
        !player->GetCharacter()||!player->GetCellComponent())return;

    for(auto* leader:party->Members)
    {
        if(!leader||leader->GetId()!=party->LeaderPlayerId||!leader->GetCharacter())continue;
        const auto& origin=leader->GetCellComponent();
        if(!origin||origin.Cell!=party->CachedWeatherCell||
            origin.WorldSpaceId!=party->CachedWeatherWorld||
            !origin.IsInRange(player->GetCellComponent(),false))return;
        NotifyWeatherChange notify{};
        notify.Id=party->CachedWeather;
        player->Send(notify);
        return;
    }
}
