#include <GameServer.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <Components.h>
#include <World.h>
#include <Services/TradeService.h>
#include <Events/PlayerLeaveEvent.h>
#include <Events/UpdateEvent.h>
#include <Messages/NotifyTrade.h>
#include <SharedContainerDelta.h>
#include <algorithm>
#include <limits>

using namespace std::chrono_literals;
namespace
{
int64_t Count(const Inventory& inv,const Inventory::Entry& key) noexcept
{
    int64_t n=0;
    for (const auto& item:inv.Entries)
        if (item.Count>0 && item.CanBeMerged(key)) n+=item.Count;
    return n;
}
}

TradeService::TradeService(World& world,entt::dispatcher& dispatcher):m_world(world)
{
    m_request=dispatcher.sink<PacketEvent<RequestTrade>>().connect<&TradeService::OnRequest>(this);
    m_leave=dispatcher.sink<PlayerLeaveEvent>().connect<&TradeService::OnLeave>(this);
    m_update=dispatcher.sink<UpdateEvent>().connect<&TradeService::OnUpdate>(this);
}
bool TradeService::Near(Player* a,Player* b) noexcept
{
    if (!a || !b || a==b || !a->GetCharacter() || !b->GetCharacter()) return false;
    const auto& cell=a->GetCellComponent();
    if (!cell.Cell || !b->GetCellComponent().Cell || !cell.IsInRange(b->GetCellComponent(),false)) return false;
    const auto* x=m_world.try_get<MovementComponent>(*a->GetCharacter());
    const auto* y=m_world.try_get<MovementComponent>(*b->GetCharacter());
    const auto* ax=m_world.try_get<CharacterComponent>(*a->GetCharacter());
    const auto* by=m_world.try_get<CharacterComponent>(*b->GetCharacter());
    return x && y && ax && by && !ax->IsDead() && !by->IsDead() &&
        glm::distance(x->Position,y->Position)<=350.f;
}
uint32_t TradeService::Find(uint32_t player) const noexcept
{
    for (const auto& [id,s]:m_sessions)
        if (s.Players[0]==player || s.Players[1]==player) return id;
    return 0;
}
bool TradeService::Send(uint32_t player,TradeWire::Event event) noexcept
{
    if (auto* p=m_world.GetPlayerManager().GetById(player))
    {
        NotifyTrade message{};message.Trade=std::move(event);return p->Send(message);
    }
    return false;
}
void TradeService::Publish(uint32_t id,Session& s,uint32_t ackPlayer,uint32_t ack) noexcept
{
    NotifyTrade message{};message.Trade.Op=TradeWire::Stock;message.Trade.Session=id;
    for (const auto& inventory:s.Contributions)
        for (const auto& item:inventory.Entries) ApplySharedContainerDelta(message.Contents,item);
    for (const auto player:s.Players)
    {
        auto* p=m_world.GetPlayerManager().GetById(player);
        message.Trade.Nonce=player==ackPlayer?ack:0;
        if(!p || !p->Send(message))
        {
            // A concurrent deposit can overlap an outstanding receipt.
            if(s.Grant)s.Closing=true;
            else Finish(id);
            return;
        }
    }
}
void TradeService::Finish(uint32_t id) noexcept
{
    auto it=m_sessions.find(id);
    if (it==m_sessions.end()) return;
    const auto players=it->second.Players;
    RuntimeDiagnostics::RecordLazy("trade_session_close",[&]{return fmt::format(
        "session={} player_a={} player_b={}",id,players[0],players[1]);});
    m_sessions.erase(it);
    for (const auto player:players) Send(player,{TradeWire::Close,id});
}
void TradeService::NextGrant(uint32_t id,Session& s) noexcept
{
    if (s.Pending.empty())
    {
        const auto who=s.Recipient,ack=s.TakeRequest;
        s.Recipient=s.Grant=s.TakeRequest=0;
        Publish(id,s,s.Healing?s.Players[0]:who,ack);
        return;
    }
    if (++m_nextGrant==0) ++m_nextGrant;
    s.Grant=m_nextGrant;
    s.Deadline=std::chrono::steady_clock::now()+10s;
    const auto& part=s.Pending.front();
    if(!Send(s.Recipient,{TradeWire::Grant,id,part.Owner,s.Grant,part.Item}))
    {Finish(id);return;}
    RuntimeDiagnostics::RecordLazy("trade_grant_dispatched",[&]{return fmt::format(
        "session={} player={} owner={} grant={} base={} mod={} count={}",id,s.Recipient,part.Owner,s.Grant,
        part.Item.BaseId.BaseId,part.Item.BaseId.ModId,part.Item.Count);});
}
void TradeService::OnRequest(const PacketEvent<RequestTrade>& packet) noexcept
{
    using namespace TradeWire;
    const auto& e=packet.Packet.Trade;
    auto* player=packet.pPlayer;
    if (!player) return;
    const auto who=player->GetId();
    RuntimeDiagnostics::RecordLazy("trade_request",[&]{return fmt::format(
        "session={} player={} peer={} op={} nonce={} base={} mod={} count={}",
        e.Session,who,e.Peer,static_cast<unsigned>(e.Op),e.Nonce,e.Item.BaseId.BaseId,e.Item.BaseId.ModId,e.Item.Count);});
    auto& manager=m_world.GetPlayerManager();
    const auto existing=Find(who);
    if (e.Op==Invite || e.Op==RescueInvite)
    {
        auto* peer=manager.GetById(e.Peer);
        if (existing || !peer || Find(e.Peer) || !Near(player,peer))
        {Send(who,{Close,0});return;}
        const bool healing=e.Op==RescueInvite;
        if (healing && (!player->GetParty().JoinedPartyId ||
            player->GetParty().JoinedPartyId!=peer->GetParty().JoinedPartyId))
        {Send(who,{Close,0});return;}
        if (++m_nextSession==0) ++m_nextSession;
        auto& s=m_sessions[m_nextSession];
        s.Players={who,e.Peer};
        s.Deadline=std::chrono::steady_clock::now()+20s;
        s.Healing=healing;
        RuntimeDiagnostics::RecordLazy("trade_session_created",[&]{return fmt::format(
            "session={} player={} peer={} healing={}",m_nextSession,who,e.Peer,healing);});
        if (healing)
        {
            s.Open=true;
            // Nonce is role on RescueOpen only: helper=0, patient=1.
            if(!Send(e.Peer,{RescueOpen,m_nextSession,who,1}) ||
               !Send(who,{RescueOpen,m_nextSession,e.Peer,0}))
            {Finish(m_nextSession);Send(who,{Close,0});return;}
            Publish(m_nextSession,s);
        }
        else
        {
            if(!Send(who,{Invited,m_nextSession,e.Peer}) ||
               !Send(e.Peer,{Offer,m_nextSession,who}))
            {Finish(m_nextSession);Send(who,{Close,0});return;}
        }
        return;
    }
    if (!existing || e.Session!=existing) return;
    auto& s=m_sessions.at(existing);
    const unsigned index=s.Players[0]==who?0:1;
    const auto other=s.Players[1-index];
    if (e.Op==Close)
    {
        if(s.Grant) s.Closing=true; // settle the current native receipt before returning escrow
        else Finish(existing);
        return;
    }
    if (!Near(player,manager.GetById(other)))
    {
        if (!s.Grant) {Finish(existing);return;}
        s.Closing=true;
    }
    if (s.Closing && e.Op!=Received) return;
    if (e.Op==Accept && !s.Open && index==1)
    {
        s.Open=true;
        if(!Send(who,{Open,existing,other}) || !Send(other,{Open,existing,who}))
        {Finish(existing);return;}
        Publish(existing,s);
        return;
    }
    if (!s.Open) return;
    if (e.Op==Received)
    {
        if (who!=s.Recipient || e.Nonce!=s.Grant || s.Pending.empty()) return;
        const auto part=s.Pending.front();
        if (e.Item.Count<=0 || e.Item.Count>part.Item.Count ||
            !e.Item.CanBeMerged(part.Item))
        {Finish(existing);return;}
        auto item=part.Item;item.Count=-e.Item.Count;
        auto& source=s.Contributions[s.Players[0]==part.Owner?0:1];
        const auto applied=ApplySharedContainerDelta(source,item);
        RuntimeDiagnostics::RecordLazy("trade_receipt_applied",[&]{return fmt::format(
            "session={} player={} owner={} grant={} expected={} actual={} base={} mod={}",existing,who,
            part.Owner,e.Nonce,item.Count,applied,item.BaseId.BaseId,item.BaseId.ModId);});
        if (applied!=item.Count)
        {Finish(existing);return;}
        if (part.Owner!=who)
        {
            item.Count=-item.Count;
            if(!Send(part.Owner,{Debit,existing,who,e.Nonce,item}))
            {Finish(existing);return;}
        }
        // No repeated native grant on partial or uncertain delivery.
        if (e.Item.Count!=part.Item.Count || s.Closing) {Finish(existing);return;}
        s.Pending.erase(s.Pending.begin());
        NextGrant(existing,s);
        return;
    }
    if (e.Op!=Deposit && e.Op!=Take && e.Op!=TakeAll) return;
    if (!e.Nonce || e.Nonce<=s.LastRequest[index]) return;
    s.LastRequest[index]=e.Nonce;
    if (s.Healing && (index!=0 || e.Op!=Deposit || s.Grant)) {Finish(existing);return;}
    if (e.Op==Deposit)
    {
        if (!Supported(e.Item) || (s.Healing && e.Item.ContainsExtraData()) || s.Contributions[0].Entries.size()+s.Contributions[1].Entries.size()>=MaxStacks ||
            Count(s.Contributions[0],e.Item)+Count(s.Contributions[1],e.Item)+e.Item.Count>std::numeric_limits<int32_t>::max())
        {Finish(existing);return;} // the actual unaccepted deposit is still in the local escrow
        const auto applied=ApplySharedContainerDelta(s.Contributions[index],e.Item);
        RuntimeDiagnostics::RecordLazy("trade_deposit_applied",[&]{return fmt::format(
            "session={} player={} nonce={} base={} mod={} expected={} actual={}",existing,who,e.Nonce,
            e.Item.BaseId.BaseId,e.Item.BaseId.ModId,e.Item.Count,applied);});
        if(applied!=e.Item.Count){Finish(existing);return;}
        if(s.Healing)
        {
            // The same current-take path is used, but only the helper can
            // contribute and the patient receives the actual consumable.
            s.Pending.push_back({who,e.Item});
            s.Recipient=other;s.TakeRequest=e.Nonce;
            NextGrant(existing,s);
        }
        else Publish(existing,s,who,e.Nonce);
        return;
    }
    if (s.Grant) {Publish(existing,s,who,e.Nonce);return;}
    if (e.Op==Take && !Supported(e.Item)) {Finish(existing);return;}
    // The original owner is retained for every unclaimed contribution.
    // Prefer taking one's own actual item, then the peer's stock.
    int64_t remaining=e.Item.Count;
    for (const unsigned i:{index,1-index})
        for (const auto& item:s.Contributions[i].Entries)
        {
            if (e.Op==Take && (remaining<=0 || !item.CanBeMerged(e.Item))) continue;
            auto chunk=item;
            if (e.Op==Take) {chunk.Count=static_cast<int32_t>(std::min<int64_t>(remaining,item.Count));remaining-=chunk.Count;}
            s.Pending.push_back({s.Players[i],chunk});
        }
    if (s.Pending.empty()) {Publish(existing,s,who,e.Nonce);return;}
    s.Recipient=who;s.TakeRequest=e.Nonce;
    NextGrant(existing,s);
}
void TradeService::OnLeave(const PlayerLeaveEvent& e) noexcept
{if (e.pPlayer) Finish(Find(e.pPlayer->GetId()));}
void TradeService::OnUpdate(const UpdateEvent&) noexcept
{
    const auto now=std::chrono::steady_clock::now();
    for (auto it=m_sessions.begin();it!=m_sessions.end();)
    {
        const auto id=it->first;
        auto& s=it->second;
        ++it;
        if ((!s.Open || s.Grant) && now>=s.Deadline)
        {Finish(id);continue;}
        if (!Near(m_world.GetPlayerManager().GetById(s.Players[0]),m_world.GetPlayerManager().GetById(s.Players[1])))
        {
            if(s.Grant)s.Closing=true;
            else Finish(id);
        }
    }
}
