#include <TiltedOnlinePCH.h>
#include <Services/WeatherService.h>
#include <Services/PartyService.h>
#include <Services/TransportService.h>
#include <World.h>
#include <PlayerCharacter.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>
#include <Forms/TESWeather.h>
#include <Sky/Sky.h>
#include <Interface/UI.h>
#include <Structs/GridCellCoords.h>

#include <Events/UpdateEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/PartyJoinedEvent.h>
#include <Events/PartyLeftEvent.h>
#include <Messages/RequestWeatherChange.h>
#include <Messages/NotifyWeatherChange.h>
#include <Messages/RequestCurrentWeather.h>

namespace
{
bool NearbyPeer(World& world, PlayerCharacter* player, uint32_t peer) noexcept
{
    auto* cell=player->GetParentCellEx();
    auto* space=player->GetWorldSpace();
    for(auto entity:world.view<PlayerComponent,FormIdComponent>())
    {
        if(world.get<PlayerComponent>(entity).Id!=peer)continue;
        auto* actor=Cast<Actor>(TESForm::GetById(world.get<FormIdComponent>(entity).Id));
        if(!actor||actor==player||actor->IsDisabled()||actor->IsDeleted()||
            actor->IsStillLoading()||!actor->GetNiNode()||actor->GetWorldSpace()!=space)
            return false;
        if(!space)return actor->GetParentCellEx()==cell;
        const auto origin=GridCellCoords::CalculateGridCellCoords(player->position.x,player->position.y);
        const auto target=GridCellCoords::CalculateGridCellCoords(actor->position.x,actor->position.y);
        return GridCellCoords::IsCellInGridCell(target,origin,false);
    }
    return false;
}
bool MapOpen() noexcept
{
    auto* ui=UI::Get();
    return ui&&ui->GetMenuOpen(BSFixedString("MapMenu"));
}
}

WeatherService::WeatherService(World& aWorld, TransportService& aTransport, entt::dispatcher& aDispatcher)
    :m_world(aWorld),m_transport(aTransport)
{
    m_updateConnection=aDispatcher.sink<UpdateEvent>().connect<&WeatherService::OnUpdate>(this);
    m_disconnectConnection=aDispatcher.sink<DisconnectedEvent>().connect<&WeatherService::OnDisconnected>(this);
    m_partyJoinedConnection=aDispatcher.sink<PartyJoinedEvent>().connect<&WeatherService::OnPartyJoinedEvent>(this);
    m_partyLeftConnection=aDispatcher.sink<PartyLeftEvent>().connect<&WeatherService::OnPartyLeftEvent>(this);
    m_weatherChangeConnection=aDispatcher.sink<NotifyWeatherChange>().connect<&WeatherService::OnWeatherChange>(this);
}

void WeatherService::ReleaseOverride() noexcept
{
    if(!m_weatherOverride)return;
    if(auto* sky=Sky::Get())
    {
        sky->ReleaseWeatherOverride();
        m_weatherOverride=false;
    }
}

void WeatherService::ResetWeather() noexcept
{
    ReleaseOverride();
    m_cachedWeatherId=m_followingLeader=m_scopeCell=m_scopeWorld=0;
    m_publishing=m_nearbyPeer=false;
    m_retry={};
}
void WeatherService::OnDisconnected(const DisconnectedEvent&) noexcept {ResetWeather();}
void WeatherService::OnPartyJoinedEvent(const PartyJoinedEvent&) noexcept {ResetWeather();}
void WeatherService::OnPartyLeftEvent(const PartyLeftEvent&) noexcept {ResetWeather();}

void WeatherService::RefreshScope() noexcept
{
    const auto& party=m_world.GetPartyService();
    auto* player=PlayerCharacter::Get();
    const auto& members=party.GetPartyMembers();
    if(!m_transport.IsOnline()||m_world.IsLoadingSave()||!party.IsInParty()||
        !player||!player->GetParentCellEx()||!player->GetParentCellEx()->IsAttached()||
        members.size()!=2)
    {ResetWeather();return;}

    const auto own=m_transport.GetLocalPlayerId();
    uint32_t peer{};
    for(auto id:members)if(id!=own)peer=id;
    if(!peer){ResetWeather();return;}
    const bool peerNearby=NearbyPeer(m_world,player,peer);
    const bool leader=party.IsLeader();
    const auto follower=(!leader&&peerNearby&&peer==party.GetLeaderPlayerId())?peer:0u;
    const auto cell=player->GetParentCellEx()->formID;
    auto* space=player->GetWorldSpace();
    const auto world=space?space->formID:0u;

    // Existing frame weather observer also observes actual role/proximity
    // transitions. No additional polling loop or persistent weather registry.
    if(m_followingLeader!=follower||m_publishing!=leader)
    {
        ReleaseOverride();
        m_retry={};
        m_cachedWeatherId=0;
    }
    if(!follower)ReleaseOverride();
    if(leader&&(m_scopeCell!=cell||m_scopeWorld!=world||peerNearby!=m_nearbyPeer))
        m_cachedWeatherId=0;
    const bool entered=follower&&follower!=m_followingLeader;
    m_followingLeader=follower;m_publishing=leader;m_nearbyPeer=peerNearby;
    m_scopeCell=cell;m_scopeWorld=world;
    if(follower && (entered || (m_retry!=std::chrono::steady_clock::time_point{} &&
        std::chrono::steady_clock::now()>=m_retry)))
    {
        m_retry={};
        if(!m_transport.Send(RequestCurrentWeather()))
            m_retry=std::chrono::steady_clock::now()+std::chrono::seconds(1);
    }
}

void WeatherService::OnWeatherChange(const NotifyWeatherChange& msg) noexcept
{
    RefreshScope();
    if(!m_followingLeader||!msg.Id)return;
    const auto id=m_world.GetModSystem().GetGameId(msg.Id);
    if(!id||id==0xA6858||!Cast<TESWeather>(TESForm::GetById(id)))return;
    // The existing update path applies only in a live, non-map scope.
    m_retry={};
    m_cachedWeatherId=id;
}

void WeatherService::OnUpdate(const UpdateEvent&) noexcept
{
    RefreshScope();
    if(!m_publishing&&!m_followingLeader)return;
    auto* sky=Sky::Get();
    if(!sky||MapOpen())return;
    auto* weather=sky->GetWeather();
    if(weather&&weather->formID==0xA6858)return;
    if(m_publishing)
    {
        if(!weather){m_cachedWeatherId=0;return;}
        if(weather->formID==m_cachedWeatherId || std::chrono::steady_clock::now()<m_retry)return;
        RequestWeatherChange request{};
        if(m_world.GetModSystem().GetServerModId(weather->formID,request.Id) && m_transport.Send(request))
            m_cachedWeatherId=weather->formID;
        else m_retry=std::chrono::steady_clock::now()+std::chrono::seconds(1);
    }
    else if(!weather||weather->formID!=m_cachedWeatherId)
        SetCachedWeather();
}

void WeatherService::SetCachedWeather() noexcept
{
    if(!m_followingLeader||!m_cachedWeatherId)return;
    auto* sky=Sky::Get();
    auto* weather=Cast<TESWeather>(TESForm::GetById(m_cachedWeatherId));
    if(!sky||!weather)return;
    sky->ForceWeather(weather);
    m_weatherOverride=true;
}
