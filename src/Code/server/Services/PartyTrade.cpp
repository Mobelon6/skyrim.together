#include <GameServer.h>
#include <World.h>
#include <Game/Player.h>
#include <Services/OverlayService.h>
#include <Messages/RequestPartyTrade.h>
#include <Messages/NotifyPartyTrade.h>
#include <TradeLedger.h>
#include <Services/CampaignAccess.h>
#include <memory>
#include <cstdlib>
#include <InventoryEvidence.h>
#include <Services/HomeVisit.h>
#include <HomeEstateConstruction.h>
#include <HomeInn.h>

namespace
{
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
struct Session {uint32_t a,b; bool open{}; Clock::time_point expires; std::string accountA,accountB;uint32_t RescueFall{};uint64_t AConnection{},BConnection{};};
std::map<uint32_t,Session> sessions;
struct HomeSession {uint32_t Connection{},Slot{};uint64_t Character{};TradeProperties::FormKey Ref;Clock::time_point Until;uint32_t SharedCell{},AssignmentRevision{};const HomeInn::Room* Inn{};uint64_t InnConnection{},InnLocation{};};
std::map<uint32_t,HomeSession> homeSessions;
struct SharedSeedUpload
{
    uint64_t Campaign{},Character{},Connection{},Location{};
    std::string Account;
    HomeSnapshot::Upload Data;
    Clock::time_point Until;
};
std::map<uint32_t,SharedSeedUpload> sharedSeeds;
uint32_t serial{};
TradeLedger legacy("config/CoopTrade");
std::unique_ptr<TradeLedger> persistent;
TradeLedger& Ledger()
{
    auto& link=CampaignAccess::Authority();
    using Mode=CampaignReplication::Link::Mode;
    if (link.State()==Mode::Disabled) return legacy;
    if (link.State()!=Mode::Ready) throw std::runtime_error("campaign storage unavailable");
    const auto* flag=std::getenv("STM_CAMPAIGN_TRADE");
    if (!link.Automatic()&&(!flag || std::string_view(flag)!="1")) throw std::runtime_error("experimental campaign trade disabled");
    // Until an explicit migration is implemented, do not switch an existing
    // legacy account to a fresh stream. Keep its files untouched.
    if (!link.Automatic()&&std::filesystem::exists("config/CoopTrade") && !std::filesystem::is_empty("config/CoopTrade"))
        throw std::runtime_error("legacy trade history requires migration");
    if (!persistent) persistent=std::make_unique<TradeLedger>(link.Journal,link.Campaign);
    return *persistent;
}
std::string Name(Player& player)
{
    if (CampaignAccess::Authority().State()==CampaignReplication::Link::Mode::Disabled)
        return {player.GetUsername().begin(),player.GetUsername().end()};
    const auto id=CampaignAccess::Character(player);
    return id?std::to_string(id):std::string{};
}
bool Near(World& world, Player& a, Player& b)
{
    if (!a.GetCharacter() || !b.GetCharacter() || Name(a).empty() || Name(b).empty() ||
        !a.GetCellComponent().IsInRange(b.GetCellComponent(),false)) return false;
    auto* p=world.try_get<MovementComponent>(*a.GetCharacter());
    auto* q=world.try_get<MovementComponent>(*b.GetCharacter());
    return p && q && glm::distance(p->Position,q->Position)<=420.f;
}
bool RescuePair(World& world,Player& a,Player& b,uint32_t fall)
{
    auto* party=world.GetPartyService().GetPlayerParty(&a);
    if(!fall||!party||party!=world.GetPartyService().GetPlayerParty(&b)||party->Members.size()!=2||
        party->Downed.contains(a.GetId())||!Near(world,a,b)||a.GetCellComponent().Cell!=b.GetCellComponent().Cell)return false;
    const auto it=party->Downed.find(b.GetId());
    if(it==party->Downed.end()||it->second!=fall)return false;
    const auto* p=world.try_get<MovementComponent>(*a.GetCharacter());
    const auto* q=world.try_get<MovementComponent>(*b.GetCharacter());
    return p&&q&&glm::distance(p->Position,q->Position)<=250.f;
}
bool Downed(World& world,Player& player)
{
    const auto* party=world.GetPartyService().GetPlayerParty(&player);
    return party&&party->Downed.contains(player.GetId());
}
void Send(Player& to, PartyTrade event)
{
    auto& link=CampaignAccess::Authority();
    if (link.State()!=CampaignReplication::Link::Mode::Disabled)
    {
        event.Campaign=link.Campaign;
        event.Character=CampaignAccess::Character(to);
    }
    NotifyPartyTrade n; n.Event=std::move(event); to.Send(n);
}
bool ActiveAccount(const std::string& user)
{
    for (const auto& [_,s]:sessions)
        if (s.accountA==user || s.accountB==user) return true;
    for (const auto& [_,h]:homeSessions)
        if (std::to_string(h.Character)==user) return true;
    return false;
}
std::string Plugin(World& w,uint32_t mod)
{
    auto& mods=w.ctx().at<ModsComponent>();
    for (const auto* list:{&mods.GetStandardMods(),&mods.GetLiteMods()})
        for (const auto& [name,entry]:*list) if (entry.id==mod) return {name.begin(),name.end()};
    return {};
}
void ShowStock(TradeLedger& ledger,Player& p,Player& q,uint32_t session,
               uint32_t depositor=0,uint32_t receipt=0)
{
    const auto& items=ledger.Stock(Name(p),Name(q));
    PartyTrade reset{TradeOp::Reset,q.GetId(),session};
    // These fields are unused by ordinary trade Reset on older clients.
    // Tag only the snapshot published for a newly confirmed deposit.
    reset.BeforePlusOne=depositor;
    reset.Cursor=receipt;
    for (const auto& [_,count]:items) if (count>0) ++reset.Count;
    Send(p,reset);
    for (const auto& [item,count]:items)
    {
        if (count<=0) continue;
        PartyTrade event{TradeOp::Entry,q.GetId(),session};
        event.Count=static_cast<uint32_t>(std::min<int64_t>(count,INT32_MAX));
        event.Item.BaseId=item.second; event.Text=item.first.c_str(); event.Variant=item.variant.c_str(); Send(p,event);
    }
}
// The recipient still checks its own saved cursor and live fall token.
// A stale recipient ignores the offer and can request it through Poll.
void OfferRescueStock(TradeLedger& ledger,Player& recipient,const Session& session,uint32_t token,uint64_t stream,uint32_t cursor)
{
    if(!session.RescueFall||!session.open||recipient.GetId()!=session.b||
        cursor!=ledger.History(session.accountB).size()||
        cursor!=ledger.ConfirmedCursor(session.accountB)) return;
    for(const auto& [item,count]:ledger.Stock(session.accountA,session.accountB))
        if(count>0)
        {
            PartyTrade offer{TradeOp::RescueOffer,session.a,token,cursor,
                static_cast<uint32_t>(std::min<int64_t>(count,9999)),stream};
            offer.Item.BaseId=item.second;offer.Text=item.first.c_str();offer.Variant=item.variant.c_str();
            offer.BeforePlusOne=session.RescueFall;Send(recipient,offer);break;
        }
}
std::optional<HomeSnapshot::Ref> HomeContainer(TradeLedger& ledger,World& world,Player& player,const HomeSession& h)
{
    const auto& cell=player.GetCellComponent();
    if(h.Inn)
    {
        const auto& room=*h.Inn;
        if(!HomeEstateConstruction::SharedMode()||h.Connection!=player.GetId()||
            h.Character!=CampaignAccess::Character(player)||!player.GetCharacter()||
            h.InnConnection!=uint64_t(player.GetConnectionId())||h.InnLocation!=player.LocationEpoch()||
            cell.WorldSpaceId||HomeScope::Private(cell.Cell.ModId)||cell.Cell.BaseId!=room.Cell||
            InventoryEvidence::CanonicalPlugin(Plugin(world,cell.Cell.ModId))!=room.Plugin||
            !world.GetPartyService().GetPlayerParty(&player))return {};
        const auto* movement=world.try_get<MovementComponent>(*player.GetCharacter());
        if(!movement||!HomeInn::Near(room,movement->Position.x,movement->Position.y,movement->Position.z))return {};
        return ledger.InnContainer(h.Character,room);
    }
    if(h.SharedCell)
    {
        if(!HomeEstateConstruction::SharedMode()||h.Connection!=player.GetId()||
            h.Character!=CampaignAccess::Character(player)||!player.GetCharacter()||
            cell.WorldSpaceId||HomeScope::Private(cell.Cell.ModId)||
            !world.GetPartyService().GetPlayerParty(&player))return {};
        const HomeSharedStorage::Address address{h.SharedCell,h.Ref};
        const TradeProperties::FormKey room{InventoryEvidence::CanonicalPlugin(Plugin(world,cell.Cell.ModId)),cell.Cell.BaseId};
        if(!HomeSharedStorage::InRoom(CampaignAccess::Authority().Journal,address,room)||ledger.PersonalState(address).Revision!=h.AssignmentRevision)return {};
        auto row=ledger.SharedContainer(address,h.Character);
        const auto* movement=world.try_get<MovementComponent>(*player.GetCharacter());
        if(!row||!movement)return {};
        const glm::vec3 pos{std::bit_cast<float>(row->Transform[0]),std::bit_cast<float>(row->Transform[1]),std::bit_cast<float>(row->Transform[2])};
        return glm::distance(movement->Position,pos)<=420.f?row:std::nullopt;
    }
    if (h.Connection!=player.GetId() || h.Character!=CampaignAccess::Character(player) ||
        !HomeVisit::CanEnter(player,cell.Cell.ModId,cell.Cell.BaseId) ||
        (cell.Cell.ModId&HomeRegistry::MaxSlot)!=h.Slot || !player.GetCharacter()) return {};
    auto state=ledger.HomeState(h.Slot);
    if (!state) return {};
    auto* movement=world.try_get<MovementComponent>(*player.GetCharacter());
    if (!movement) return {};
    for (const auto& r:state->Refs)
        if (r.Key.Encode()==h.Ref.Encode() && (r.Inventory==1 || r.Inventory==3) && !(r.Flags&3) && r.LockState!=2)
        {
            const glm::vec3 position{std::bit_cast<float>(r.Transform[0]),std::bit_cast<float>(r.Transform[1]),std::bit_cast<float>(r.Transform[2])};
            if (glm::distance(movement->Position,position)<=420.f) return r;
        }
    return {};
}
bool PlacementNear(World& world,Player& player,uint32_t slot,const HomePlacement::Pose& pose)
{
    const auto& cell=player.GetCellComponent();
    if (!slot || !HomeRegistry::Scoped(cell.Cell.ModId) ||
        (cell.Cell.ModId&HomeRegistry::MaxSlot)!=slot ||
        !HomeVisit::CanEnter(player,cell.Cell.ModId,cell.Cell.BaseId) ||
        !player.GetCharacter() || !HomePlacement::Valid(pose)) return false;
    const auto* movement=world.try_get<MovementComponent>(*player.GetCharacter());
    if (!movement) return false;
    const glm::vec3 position{std::bit_cast<float>(pose[0]),std::bit_cast<float>(pose[1]),std::bit_cast<float>(pose[2])};
    return glm::distance(movement->Position,position)<=420.f;
}
std::optional<TradeProperties::FormKey> OrdinaryPlacementCell(World& world,Player& player)
{
    const auto& c=player.GetCellComponent();
    if (!c.Cell||HomeScope::Private(c.Cell.ModId)||c.HasExteriorEstate()) return {};
    TradeProperties::FormKey key{InventoryEvidence::CanonicalPlugin(Plugin(world,c.Cell.ModId)),c.Cell.BaseId};
    return key.Valid()?std::optional{key}:std::nullopt;
}
bool OrdinaryPlacementNear(World& world,Player& player,const HomePlacement::Pose& pose)
{
    if (!player.GetCharacter()||!HomePlacement::Valid(pose)) return false;
    const auto* movement=world.try_get<MovementComponent>(*player.GetCharacter());
    if (!movement) return false;
    const glm::vec3 position{std::bit_cast<float>(pose[0]),std::bit_cast<float>(pose[1]),std::bit_cast<float>(pose[2])};
    return glm::distance(movement->Position,position)<=420.f;
}
bool OtherHomeSession(uint32_t token,const HomeSession& home)
{
    for(const auto& [id,h]:homeSessions)
        if(id!=token&&h.SharedCell==home.SharedCell&&h.Ref.Encode()==home.Ref.Encode())return true;
    return false;
}
void ShowHomeStock(Player& p,uint32_t session,const HomeSnapshot::Ref& ref,
                   TradeLedger* ledger=nullptr,const HomeSession* home=nullptr)
{
    PartyTrade reset{TradeOp::Reset,0,session};
    if(ledger&&home&&home->SharedCell)
    {
        const HomeSharedStorage::Address address{home->SharedCell,home->Ref};
        const auto state=ledger->PersonalState(address);
        reset.Cursor=state.Revision;reset.Peer=state.Owner?1u:0u;
        reset.Text=std::to_string(ledger->HomeStockVersion()).c_str();
        if(!OtherHomeSession(session,*home))
            reset.BeforePlusOne=ledger->PersonalAction(home->Character,address);
    }
    reset.Count=static_cast<uint32_t>(ref.Items.size());Send(p,reset);
    for (const auto& item:ref.Items)
    {
        PartyTrade e{TradeOp::Entry,0,session};
        e.Count=item.Count;e.Text=item.Base.Plugin.c_str();e.Item.BaseId=item.Base.Local;
        e.Variant=item.Variant.c_str();Send(p,e);
    }
}
// Reuse authorized sessions and stock messages; only the exact common
// account is visible to other players, never personal or legacy balances.
void PublishCommonStock(TradeLedger& ledger,World& world,const std::string& account,uint32_t source)
{
    const auto address=HomeSharedStorage::Decode(account);
    if(!address||ledger.PersonalState(*address).Owner)return;
    for(const auto& [token,h]:homeSessions)
    {
        if(h.Connection==source||h.Inn||h.SharedCell!=address->Cell||
            h.Ref.Encode()!=address->Ref.Encode())continue;
        auto* recipient=world.GetPlayerManager().GetById(h.Connection);
        if(!recipient)continue;
        if(auto stock=HomeContainer(ledger,world,*recipient,h))
            ShowHomeStock(*recipient,token,*stock,&ledger,&h);
    }
}
}

void OverlayService::OnTrade(const PacketEvent<RequestPartyTrade>& packet) noexcept
{
    try
    {
        auto& p=*packet.pPlayer; const auto& e=packet.Packet.Event; const auto id=p.GetId();
        if (!p.GetCharacter()) return;
        auto& link=CampaignAccess::Authority();
        const bool campaign=link.State()!=CampaignReplication::Link::Mode::Disabled;
        if (campaign)
        {
            const CampaignIdentity::Stamp stamp{e.Campaign,e.Character,{e.SaveRevision,e.SaveTag}};
            if (!CampaignAccess::Admit(m_world,p,stamp,{e.Profile.data(),e.Profile.size()},{e.Credential.data(),e.Credential.size()})) return;
        }
        else if (e.Campaign || e.Character || !e.Credential.empty()) return;
        const auto user=Name(p);
        if (user.empty()) return;
        if (!campaign)
            for (auto* other:m_world.GetPlayerManager())
                if (other!=&p && other->GetUsername()==p.GetUsername()) return;
        auto& ledger=Ledger();
        const auto uuid=ledger.Stream();
        auto next=[&] {
            const auto& log=ledger.History(user);
            if (e.Cursor<log.size())
            {
                const auto& r=log[e.Cursor];
                PartyTrade op{TradeOp::Receipt,static_cast<uint32_t>(r.count>0),r.rescueFall,e.Cursor+1,static_cast<uint32_t>(std::abs(r.count)),uuid};
                op.Text=r.plugin.c_str(); op.Item.BaseId=r.base;op.Variant=r.variant.c_str();
                if (r.before>=0) op.BeforePlusOne=static_cast<uint32_t>(r.before+1);
                Send(p,op);
            }
        };
        const auto now=Clock::now();
        std::erase_if(sharedSeeds,[&](const auto& entry)
        {
            const auto* player=m_world.GetPlayerManager().GetById(entry.first);
            const auto& u=entry.second;
            return !player||now>=u.Until||u.Campaign!=link.Campaign||
                u.Connection!=uint64_t(player->GetConnectionId())||u.Location!=player->LocationEpoch();
        });
        for (auto it=sessions.begin();it!=sessions.end();)
        {
            auto* a=m_world.GetPlayerManager().GetById(it->second.a);
            auto* b=m_world.GetPlayerManager().GetById(it->second.b);
            if (!a || !b || Name(*a)!=it->second.accountA || Name(*b)!=it->second.accountB ||
                now>=it->second.expires || !Near(m_world,*a,*b) ||
                (it->second.RescueFall?(!RescuePair(m_world,*a,*b,it->second.RescueFall)||
                    uint64_t(a->GetConnectionId())!=it->second.AConnection||uint64_t(b->GetConnectionId())!=it->second.BConnection):
                    (Downed(m_world,*a)||Downed(m_world,*b))))
            {
                if (a) Send(*a,{TradeOp::Close,0,it->first});
                if (b) Send(*b,{TradeOp::Close,0,it->first});
                it=sessions.erase(it);
            } else ++it;
        }
        for (auto it=homeSessions.begin();it!=homeSessions.end();)
        {
            auto* player=m_world.GetPlayerManager().GetById(it->second.Connection);
            if (!player || now>=it->second.Until || !HomeContainer(ledger,m_world,*player,it->second))
            {
                if (player) Send(*player,{TradeOp::Close,0,it->first});
                it=homeSessions.erase(it);
            }
            else ++it;
        }
        if (e.Op!=TradeOp::Close && !ledger.AcceptCursor(user,e.Stream,e.Cursor))
        { Send(p,{TradeOp::RecoveryConflict,0,e.Session,e.Cursor,0,uuid});return; }
        if (e.Op==TradeOp::Poll)
        {
            const auto priorConfirmed=ledger.ConfirmedCursor(user);
            if (!ledger.Ack(user,e.Cursor)) return;
            // A deposit enters escrow only after the actual inventory debit
            // has been acknowledged. Publish that change to the other player
            // immediately instead of waiting for their next wallet poll.
            if(e.Cursor>priorConfirmed&&e.Cursor<=ledger.History(user).size())
            {
                const auto& row=ledger.History(user)[e.Cursor-1];
                if(row.count<0)
                    for(const auto& [token,active]:sessions)
                    {
                        if(!active.open) continue;
                        const bool fromA=id==active.a&&user==active.accountA&&row.peer==active.accountB;
                        const bool fromB=id==active.b&&user==active.accountB&&row.peer==active.accountA;
                        if(!fromA&&!fromB) continue;
                        auto* other=m_world.GetPlayerManager().GetById(fromA?active.b:active.a);
                        if(!other) break;
                        if(!active.RescueFall)
                        {
                            ShowStock(ledger,p,*other,token,id,e.Cursor);
                            ShowStock(ledger,*other,p,token,id,e.Cursor);
                            spdlog::info("STM native trade stock acknowledged: session {}, player {}, cursor {}, peer {}, rows {}",token,id,e.Cursor,other->GetId(),ledger.Stock(user,row.peer).size());
                        }
                        else if(fromA) OfferRescueStock(ledger,*other,active,token,uuid,ledger.ConfirmedCursor(active.accountB));
                        break;
                    }
                // Deposits become available only after the actual debit ACK.
                if(row.count<0) PublishCommonStock(ledger,m_world,row.peer,id);
            }
            if (e.Cursor<ledger.History(user).size())
            {
                // A stale save receives one receipt at a time. Ack of an already
                // confirmed receipt is a no-op and never credits escrow again.
                next();
                return;
            }
            if (!ActiveAccount(user))
                if (const auto refund=ledger.NextRefund(user))
                {
                    PartyTrade offer{TradeOp::ReturnOffer,0,0,e.Cursor,refund->count,uuid};
                    offer.Item.BaseId=refund->base;offer.Text=refund->plugin.c_str();offer.Variant=refund->variant.c_str();
                    Send(p,offer);return;
                }
            Send(p,{TradeOp::Ready,0,e.Session,e.Cursor,0,uuid});
            // Only confirmed helper contributions are offered for consumption.
            for(const auto& [token,s]:sessions)
                if(s.RescueFall&&s.b==id&&s.open)
                {
                    OfferRescueStock(ledger,p,s,token,uuid,e.Cursor);
                    break;
                }
        }
        else if (e.Op!=TradeOp::Close && e.Cursor<ledger.History(user).size())
        {
            next();
            return;
        }
        if (e.Op==TradeOp::Return)
        {
            // The server chooses the return, never a client-specified owner.
            // A replay with an old cursor has already been routed to next().
            if (ActiveAccount(user) || e.Session || !e.BeforePlusOne ||
                e.BeforePlusOne>0x80000000u) return;
            const auto refund=ledger.NextRefund(user);
            if (!refund || refund->base!=e.Item.BaseId || refund->count!=e.Count ||
                refund->plugin!=Plugin(m_world,e.Item.ModId) || refund->variant!=std::string(e.Variant.data(),e.Variant.size())) return;
            const auto before=static_cast<int64_t>(e.BeforePlusOne)-1;
            if (!ledger.Ack(user,e.Cursor) || !ledger.Commit(
                {user,refund->peer,refund->plugin,refund->base,int(refund->count),before,true,refund->variant},e.Cursor))
            {
                Send(p,{TradeOp::Error,0,0});return;
            }
            next();return;
        }
        // Zero slot selects the ordinary world, not a private home.
        // Authenticate against the sender's live cell, never trust a
        // client-provided cell or an FF runtime reference as identity.
        if (!e.Peer&&(e.Op==TradeOp::HomePlace||e.Op==TradeOp::HomeTake||e.Op==TradeOp::HomeMove))
        {
            if (!campaign||e.Session||e.Text.size()>480||ActiveAccount(user)||ledger.HasOutstanding(user))
            {Send(p,{TradeOp::Error,0,0});return;}
            const auto cell=OrdinaryPlacementCell(m_world,p);
            const auto character=CampaignAccess::Character(p);
            const std::string_view payload(e.Text.data(),e.Text.size());
            bool ok=false;
            if (cell&&character)
            {
                if (e.Op==TradeOp::HomeMove)
                {
                    const auto move=HomePlacement::DecodeMove(payload);
                    const auto stack=move?ledger.PlacedStack(move->Account):std::nullopt;
                    if (move&&stack&&!stack->Id.Slot&&stack->Id.WorldCell.Encode()==cell->Encode()&&
                        !e.Count&&!e.BeforePlusOne&&OrdinaryPlacementNear(m_world,p,stack->Position)&&
                        OrdinaryPlacementNear(m_world,p,move->Position))
                        ok=ledger.MovePlacement(character,*move);
                }
                else if (e.Count&&e.Count<=9999&&e.BeforePlusOne&&e.BeforePlusOne<=0x80000000u)
                {
                    const TradeProperties::FormKey item{InventoryEvidence::CanonicalPlugin(Plugin(m_world,e.Item.ModId)),e.Item.BaseId};
                    const std::string variant(e.Variant.data(),e.Variant.size());
                    if (e.Op==TradeOp::HomePlace)
                    {
                        const auto sep=payload.find(' ');
                        const auto pose=sep!=std::string_view::npos?HomePlacement::DecodePose(payload.substr(sep+1)):std::nullopt;
                        if (pose&&payload.substr(0,sep)==cell->Encode()&&OrdinaryPlacementNear(m_world,p,*pose)&&ledger.Ack(user,e.Cursor))
                            ok=ledger.CommitWorldPlacement(character,*cell,item,variant,e.Count,int64_t(e.BeforePlusOne)-1,e.Cursor,*pose);
                    }
                    else
                    {
                        const auto stack=ledger.PlacedStack(payload);
                        if (stack&&!stack->Id.Slot&&stack->Id.WorldCell.Encode()==cell->Encode()&&
                            OrdinaryPlacementNear(m_world,p,stack->Position)&&ledger.Ack(user,e.Cursor))
                            ok=ledger.TakeWorldPlacement(character,*cell,payload,item,variant,e.Count,int64_t(e.BeforePlusOne)-1,e.Cursor);
                    }
                }
            }
            if (!ok) Send(p,{TradeOp::Error,0,0});
            else if (e.Op!=TradeOp::HomeMove) next();
            return;
        }
        // A zero-session Take is a direct pickup from a stable house ref.
        // It never enters the ordinary trade or native container session.
        if (e.Op==TradeOp::HomePlace || e.Op==TradeOp::HomeTake || e.Op==TradeOp::HomeMove)
        {
            // All placed stacks are scoped to the admitted home instance.
            // Use the existing authenticated wallet cursor, not native drop replication.
            if (!campaign || e.Session || !e.Peer || e.Peer>HomeRegistry::MaxSlot ||
                e.Text.size()>320 || ActiveAccount(user) || ledger.HasOutstanding(user))
            {Send(p,{TradeOp::Error,0,0});return;}
            const auto character=CampaignAccess::Character(p);
            const std::string_view payload(e.Text.data(),e.Text.size());
            bool ok=false;
            if (e.Op==TradeOp::HomeMove)
            {
                const auto move=HomePlacement::DecodeMove(payload);
                const auto key=move?HomePlacement::Decode(move->Account):std::nullopt;
                const auto stack=move?ledger.PlacedStack(move->Account):std::nullopt;
                if (key && stack && key->Slot==e.Peer && !e.Count && !e.BeforePlusOne &&
                    PlacementNear(m_world,p,e.Peer,stack->Position) &&
                    PlacementNear(m_world,p,e.Peer,move->Position))
                    ok=ledger.MovePlacement(character,*move);
            }
            else if (e.Count && e.Count<=9999 && e.BeforePlusOne && e.BeforePlusOne<=0x80000000u)
            {
                const TradeProperties::FormKey item{InventoryEvidence::CanonicalPlugin(Plugin(m_world,e.Item.ModId)),e.Item.BaseId};
                const std::string variant(e.Variant.data(),e.Variant.size());
                if (e.Op==TradeOp::HomePlace)
                {
                    const auto pose=HomePlacement::DecodePose(payload);
                    if (pose && PlacementNear(m_world,p,e.Peer,*pose) && ledger.Ack(user,e.Cursor))
                        ok=ledger.CommitPlacement(character,e.Peer,item,variant,e.Count,
                            int64_t(e.BeforePlusOne)-1,e.Cursor,*pose);
                }
                else
                {
                    const auto key=HomePlacement::Decode(payload);
                    const auto stack=ledger.PlacedStack(payload);
                    if (key && stack && key->Slot==e.Peer && PlacementNear(m_world,p,e.Peer,stack->Position) &&
                        ledger.Ack(user,e.Cursor))
                        ok=ledger.TakePlacement(character,payload,item,variant,e.Count,
                            int64_t(e.BeforePlusOne)-1,e.Cursor);
                }
            }
            if (!ok) Send(p,{TradeOp::Error,0,0});
            else if (e.Op!=TradeOp::HomeMove) next();
            return;
        }
        if (e.Op==TradeOp::Take && !e.Session)
        {
            if (!campaign || !e.Peer || e.Peer>HomeRegistry::MaxSlot ||
                ActiveAccount(user) || ledger.HasOutstanding(user) ||
                e.Text.size()>220 || !e.Count || e.Count>9999 ||
                !e.BeforePlusOne || e.BeforePlusOne>0x80000000u) return;
            auto ref=TradeProperties::DecodeForm({e.Text.data(),e.Text.size()});
            if (!ref || !ref->Valid()) return;
            HomeSession h{id,e.Peer,CampaignAccess::Character(p),*ref,now+20s};
            const auto row=HomeContainer(ledger,m_world,p,h);
            const TradeProperties::FormKey item{InventoryEvidence::CanonicalPlugin(Plugin(m_world,e.Item.ModId)),e.Item.BaseId};
            const std::string variant(e.Variant.data(),e.Variant.size());
            if (!row || row->Inventory!=3 || row->Items.size()!=1 ||
                row->Items.front().Base.Encode()!=item.Encode() || row->Items.front().Count!=e.Count ||
                row->Items.front().Variant!=variant || !ledger.Ack(user,e.Cursor) ||
                !ledger.CommitHome(h.Character,h.Slot,h.Ref,item,variant,int(e.Count),
                    int64_t(e.BeforePlusOne)-1,e.Cursor))
            {Send(p,{TradeOp::Error,0,0});return;}
            next();return;
        }
        if(e.Op==TradeOp::InnOpen)
        {
            // The local engine owns personal RentRoomScript state in ESS.
            // The authenticated client requests this only with native bed
            // ownership. The server independently checks canonical point,
            // connection/location, distance and character; never accepts an
            // account supplied by the requester or imports original NPC stock.
            if(!campaign||!HomeEstateConstruction::SharedMode()||e.Session||e.Peer||e.Count||
                e.BeforePlusOne||e.Text.empty()||e.Text.size()>1400||!e.Variant.empty()||!e.Item.BaseId||
                ActiveAccount(user)||ledger.HasOutstanding(user))return;
            const auto& cell=p.GetCellComponent();
            const auto* room=HomeInn::Storage(InventoryEvidence::CanonicalPlugin(Plugin(m_world,cell.Cell.ModId)),
                cell.Cell.BaseId,InventoryEvidence::CanonicalPlugin(Plugin(m_world,e.Item.ModId)),e.Item.BaseId);
            if(!room||room->Binding()!=std::string(e.Text.data(),e.Text.size())||
                (room->Plugin=="skyrim.esm"&&HomeCityPurchase::Find(room->Cell))||
                room->Plugin=="hearthfires.esm")
            {Send(p,{TradeOp::Error,0,0});return;}
            HomeSession h{id,0,CampaignAccess::Character(p),room->RefKey(),now+20s};
            h.Inn=room;h.InnConnection=uint64_t(p.GetConnectionId());h.InnLocation=p.LocationEpoch();
            auto container=HomeContainer(ledger,m_world,p,h);
            if(!container){Send(p,{TradeOp::Error,0,0});return;}
            do{if(!++serial)++serial;}while(sessions.count(serial)||homeSessions.count(serial));
            homeSessions.emplace(serial,std::move(h));
            PartyTrade open{TradeOp::Open,0,serial,0,0,uuid};open.Item=e.Item;
            open.Text="Личное хранилище";Send(p,open);
            ShowHomeStock(p,serial,*container);return;
        }
        if((e.Op==TradeOp::HomeOpen&&e.Peer==0)||e.Op==TradeOp::HomeStockPart)
        {
            const bool part=e.Op==TradeOp::HomeStockPart;
            if(!campaign||!HomeEstateConstruction::SharedMode()||e.Session||
                !e.Item.BaseId||ActiveAccount(user)||ledger.HasOutstanding(user)||
                e.Text.size()>HomeSnapshot::PartBytes||!m_world.GetPartyService().GetPlayerParty(&p)||
                (!part&&(e.Count||!e.Variant.empty()))||
                (part&&(!e.Count||e.Count>HomeSnapshot::MaxParts||e.Peer>=e.Count)))return;
            const auto& cell=p.GetCellComponent();
            if(cell.WorldSpaceId||HomeScope::Private(cell.Cell.ModId))return;
            const auto character=CampaignAccess::Character(p);
            const TradeProperties::FormKey room{InventoryEvidence::CanonicalPlugin(Plugin(m_world,cell.Cell.ModId)),cell.Cell.BaseId};
            const TradeProperties::FormKey ref{InventoryEvidence::CanonicalPlugin(Plugin(m_world,e.Item.ModId)),e.Item.BaseId};
            const auto& catalog=HomeEstateCatalog::Host();
            const auto selected=HomeSharedStorage::FromRoom(room,ref,catalog?&*catalog:nullptr);
            auto& j=link.Journal;
            if(!selected||!character||!HomeSharedStorage::CanOpen(j,*selected,room))
            {Send(p,{TradeOp::Error,0,0});return;}
            const auto& address=*selected;
            if(!HomeSharedStorage::Read(j,address))
            {
                std::string_view bytes(e.Text.data(),e.Text.size());
                if(!part&&bytes.empty())
                {
                    if(!sharedSeeds.contains(id)&&sharedSeeds.size()>=16)
                    {Send(p,{TradeOp::Error,0,0});return;}
                    sharedSeeds[id]={link.Campaign,character,uint64_t(p.GetConnectionId()),
                        p.LocationEpoch(),address.Encode(),{},now+30s};
                    PartyTrade needed{TradeOp::HomeStockNeeded,0,0,e.Cursor,0,uuid};
                    needed.Item=e.Item;Send(p,needed);return;
                }
                if(part)
                {
                    auto found=sharedSeeds.find(id);
                    if(found==sharedSeeds.end())return;
                    auto& u=found->second;
                    const std::string_view raw(e.Variant.data(),e.Variant.size());
                    uint64_t digest{};
                    const auto parsed=std::from_chars(raw.data(),raw.data()+raw.size(),digest);
                    if(u.Character!=character||u.Account!=address.Encode()||
                        parsed.ec!=std::errc{}||parsed.ptr!=raw.data()+raw.size()||
                        std::to_string(digest)!=raw||!u.Data.Add(digest,e.Count,e.Peer,bytes))
                    {sharedSeeds.erase(found);Send(p,{TradeOp::Error,0,0});return;}
                    u.Until=now+30s;
                    if(u.Data.Next!=u.Data.Parts)return;
                    if(!u.Data.Complete())
                    {sharedSeeds.erase(found);Send(p,{TradeOp::Error,0,0});return;}
                    bytes=u.Data.Bytes;
                }
                const auto row=HomeSharedStorage::Validate(address,bytes);
                const auto* movement=m_world.try_get<MovementComponent>(*p.GetCharacter());
                bool seeded=false;
                if(row&&movement)
                {
                    const glm::vec3 pos{std::bit_cast<float>(row->Transform[0]),std::bit_cast<float>(row->Transform[1]),std::bit_cast<float>(row->Transform[2])};
                    seeded=glm::distance(movement->Position,pos)<=420.f&&
                        HomeSharedStorage::Seed(j,address,bytes,&room);
                }
                sharedSeeds.erase(id);
                if(!seeded){Send(p,{TradeOp::Error,0,0});return;}
            }
            else
            {
                // A competing complete upload may have registered the same
                // account first. Never overwrite it; finish the open once.
                if(part&&e.Peer+1!=e.Count)return;
                sharedSeeds.erase(id);
            }
            const auto assignment=ledger.PersonalState(address);
            if(assignment.Owner&&assignment.Owner!=character)
            {
                PartyTrade denied{TradeOp::Error,0,0};denied.Text="Это личный сундук другого игрока.";Send(p,denied);return;
            }
            HomeSession h{id,0,character,address.Ref,now+20s,address.Cell,assignment.Revision};
            auto container=HomeContainer(ledger,m_world,p,h);
            if(!container){Send(p,{TradeOp::Error,0,0});return;}
            do{if(!++serial)++serial;}while(sessions.count(serial)||homeSessions.count(serial));
            homeSessions.emplace(serial,std::move(h));
            PartyTrade open{TradeOp::Open,0,serial,0,0,uuid};
            open.Item=e.Item;open.Text=assignment.Owner?"Личный сундук":"Общий сундук";Send(p,open);
            ShowHomeStock(p,serial,*container,&ledger,&homeSessions.at(serial));return;
        }
        if (e.Op==TradeOp::HomeOpen)
        {
            if (!campaign || e.Session || e.Count || !e.Peer || e.Peer>HomeRegistry::MaxSlot ||
                ActiveAccount(user) || ledger.HasOutstanding(user) || e.Text.size()>220) return;
            auto key=TradeProperties::DecodeForm({e.Text.data(),e.Text.size()});
            if (!key || !key->Valid()) return;
            HomeSession h{id,e.Peer,CampaignAccess::Character(p),*key,now+20s};
            auto container=HomeContainer(ledger,m_world,p,h);
            if (!container || container->Inventory!=1) {Send(p,{TradeOp::Error,0,0});return;}
            do {if (!++serial) ++serial;} while (sessions.count(serial)||homeSessions.count(serial));
            homeSessions.emplace(serial,std::move(h));
            PartyTrade open{TradeOp::Open,0,serial,0,0,uuid};
            open.Text="Домашний контейнер";Send(p,open);
            ShowHomeStock(p,serial,*container);return;
        }
        if (auto found=homeSessions.find(e.Session);found!=homeSessions.end())
        {
            auto& h=found->second;
            if (h.Connection!=id || h.Character!=CampaignAccess::Character(p)) return;
            if (e.Op==TradeOp::Close)
            {Send(p,{TradeOp::Close,0,e.Session});homeSessions.erase(found);return;}
            auto container=HomeContainer(ledger,m_world,p,h);
            if (!container)
            {Send(p,{TradeOp::Close,0,e.Session});homeSessions.erase(found);return;}
            h.Until=now+20s;
            if(e.Op==TradeOp::HomePersonal)
            {
                if(h.Inn){Send(p,{TradeOp::Error,0,e.Session});return;}
                uint32_t version{};
                const HomeSharedStorage::Address address{h.SharedCell,h.Ref};
                const bool ok=h.SharedCell&&e.Peer==h.AssignmentRevision&&e.Count<=1&&
                    !e.BeforePlusOne&&!e.Item.BaseId&&e.Variant.empty()&&
                    TradeProperties::Number({e.Text.data(),e.Text.size()},version)&&
                    !OtherHomeSession(e.Session,h)&&!ledger.HasOutstanding(user)&&
                    ledger.SwitchPersonal(h.Character,address,e.Peer,e.Count==1,version);
                if(ok)h.AssignmentRevision=ledger.PersonalState(address).Revision;
                PartyTrade reply{TradeOp::HomePersonal,0,e.Session,h.AssignmentRevision,ok?1u:0u,uuid};Send(p,reply);
                if(auto updated=HomeContainer(ledger,m_world,p,h))ShowHomeStock(p,e.Session,*updated,&ledger,&h);
                else {Send(p,{TradeOp::Close,0,e.Session});homeSessions.erase(found);}
                return;
            }
            if (e.Op==TradeOp::Deposit || e.Op==TradeOp::Take)
            {
                if(h.SharedCell&&e.Peer!=h.AssignmentRevision)
                {Send(p,{TradeOp::Error,0,e.Session});return;}
                if (!e.Count || e.Count>9999 || !e.Item.BaseId || !e.BeforePlusOne || e.BeforePlusOne>0x80000000u) return;
                auto plugin=Plugin(m_world,e.Item.ModId);
                TradeProperties::FormKey key{InventoryEvidence::CanonicalPlugin(plugin),e.Item.BaseId};
                const std::string variant(e.Variant.data(),e.Variant.size());
                const auto count=(e.Op==TradeOp::Take?1:-1)*int(e.Count);
                const auto before=int64_t(e.BeforePlusOne)-1;
                const bool committed=ledger.Ack(user,e.Cursor)&&(h.Inn?
                    ledger.CommitInn(h.Character,*h.Inn,key,variant,count,before,e.Cursor):h.SharedCell?
                    ledger.CommitShared(h.Character,{h.SharedCell,h.Ref},key,variant,count,before,e.Cursor):
                    ledger.CommitHome(h.Character,h.Slot,h.Ref,key,variant,count,before,e.Cursor));
                if(!committed)
                    Send(p,{TradeOp::Error,0,e.Session});
                next();
                // A committed withdrawal has already reserved stock.
                if(committed&&count>0&&h.SharedCell)
                    PublishCommonStock(ledger,m_world,HomeSharedStorage::Address{h.SharedCell,h.Ref}.Encode(),id);
            }
            if (e.Op==TradeOp::Poll || e.Op==TradeOp::Deposit || e.Op==TradeOp::Take)
                if (auto updated=HomeContainer(ledger,m_world,p,h))
                {
                    if(h.SharedCell)ShowHomeStock(p,e.Session,*updated,&ledger,&h);
                    else ShowHomeStock(p,e.Session,*updated);
                }
            return;
        }
        if(e.Op==TradeOp::RescueOpen)
        {
            auto* other=m_world.GetPlayerManager().GetById(e.Peer);
            const char* reason=nullptr;
            if(e.Session||!other) reason="invalid request or target unavailable";
            else if(!RescuePair(m_world,p,*other,e.Count)||Name(*other)==user)
                reason="live pair or fall token not eligible";
            else if(ActiveAccount(user)||ActiveAccount(Name(*other))) reason="account already active";
            else if(ledger.HasOutstanding(user)||ledger.HasOutstanding(Name(*other))) reason="inventory receipt outstanding";
            if(reason)
            {
                spdlog::info("STM rescue open blocked: player {}, token {}, helper {}, reason {}",e.Peer,e.Count,id,reason);
                Send(p,{TradeOp::Error,0,0});return;
            }
            do {if(!++serial)++serial;}while(sessions.count(serial)||homeSessions.count(serial));
            sessions[serial]={id,e.Peer,true,now+20s,user,Name(*other),e.Count,
                uint64_t(p.GetConnectionId()),uint64_t(other->GetConnectionId())};
            Send(p,{TradeOp::Open,e.Peer,serial,e.Cursor,e.Count,uuid,{},other->GetUsername()});
            spdlog::info("STM rescue open accepted: player {}, token {}, helper {}, session {}",e.Peer,e.Count,id,serial);
            ShowStock(ledger,p,*other,serial);return;
        }
        if (e.Op==TradeOp::Invite)
        {
            auto* other=m_world.GetPlayerManager().GetById(e.Peer);
            if (!other || other==&p || Name(*other)==user || !Near(m_world,p,*other)||Downed(m_world,p)||Downed(m_world,*other)) return;
            if (ledger.HasOutstanding(user) || ledger.HasOutstanding(Name(*other)))
            {Send(p,{TradeOp::Error,0,0});return;}
            if (ActiveAccount(user) || ActiveAccount(Name(*other))) return;
            do {if (!++serial) ++serial;} while (sessions.count(serial)||homeSessions.count(serial));
            sessions[serial]={id,e.Peer,false,now+30s,user,Name(*other)};
            Send(*other,{TradeOp::Offer,id,serial,static_cast<uint32_t>(ledger.History(Name(*other)).size()),0,uuid,{},p.GetUsername()});
            return;
        }
        // Only reached after the cursor check: a previously committed
        // consumption is replayed above, never reported as a rejection.
        const auto rejectRescue=[&] {
            Send(p,{TradeOp::Error,0,e.Session,e.Cursor,0,uuid});
        };
        auto found=sessions.find(e.Session);
        if (found==sessions.end())
        {
            if(e.Op==TradeOp::RescueTake)rejectRescue();
            return;
        }
        auto& s=found->second;
        if (id!=s.a && id!=s.b)
        {
            if(e.Op==TradeOp::RescueTake)rejectRescue();
            return;
        }
        if(e.Op==TradeOp::RescueTake&&(!s.RescueFall||id!=s.b))
        {rejectRescue();return;}
        auto& peer=*m_world.GetPlayerManager().GetById(id==s.a?s.b:s.a);
        if (e.Op==TradeOp::Close)
        {
            Send(p,{TradeOp::Close,0,e.Session}); Send(peer,{TradeOp::Close,0,e.Session}); sessions.erase(found); return;
        }
        if(s.RescueFall)
        {
            if(id==s.b)
            {
                if(e.Op!=TradeOp::RescueTake||e.Peer!=s.RescueFall||!e.Count||e.Count>9999||!e.Item.BaseId||
                    !e.BeforePlusOne||e.BeforePlusOne>0x80000000u||!e.Variant.empty())
                {if(e.Op==TradeOp::RescueTake)rejectRescue();return;}
                const auto plugin=Plugin(m_world,e.Item.ModId);
                TradeLedger::Row r{user,s.accountA,plugin,e.Item.BaseId,int(e.Count),int64_t(e.BeforePlusOne)-1,false,{},s.RescueFall};
                if(!ledger.Ack(user,e.Cursor)||!ledger.CommitRescue(r,e.Cursor))
                {rejectRescue();return;}
                next();ShowStock(ledger,peer,p,e.Session);return;
            }
            if(e.Op!=TradeOp::Deposit&&e.Op!=TradeOp::Poll)return;
            if(e.Op==TradeOp::Deposit&&!e.Variant.empty())return;
        }
        else if(e.Op==TradeOp::RescueTake)return;
        if (e.Op==TradeOp::Accept && id==s.b && !s.open)
        {
            // An invitation does not authorize a transfer. Recheck both
            // accounts before issuing their actual, current receipt cursors.
            if(ledger.HasOutstanding(user)||ledger.HasOutstanding(Name(peer)))
            {
                Send(p,{TradeOp::Close,0,e.Session});Send(peer,{TradeOp::Close,0,e.Session});
                sessions.erase(found);return;
            }
            s.open=true;
            Send(p,{TradeOp::Open,peer.GetId(),e.Session,e.Cursor,0,uuid,{},peer.GetUsername()});
            Send(peer,{TradeOp::Open,id,e.Session,static_cast<uint32_t>(ledger.History(Name(peer)).size()),0,uuid,{},p.GetUsername()});
        }
        if (!s.open) return;
        s.expires=now+20s;
        if (e.Op==TradeOp::Deposit || e.Op==TradeOp::Take)
        {
            if (!e.Count || e.Count>9999 || !e.Item.BaseId) return;
            const auto plugin=Plugin(m_world,e.Item.ModId);
            if (!e.BeforePlusOne || e.BeforePlusOne>0x80000000u)
            { Send(p,{TradeOp::Error,0,e.Session});return; }
            const int64_t before=static_cast<int64_t>(e.BeforePlusOne)-1;
            const std::string variant(e.Variant.data(),e.Variant.size());
            const char* refusal=nullptr;
            if(!TradeProperties::Decode(variant)) refusal="invalid item properties";
            else if(!ledger.Ack(user,e.Cursor)) refusal="cursor acknowledgement refused";
            else if(!ledger.Commit({user,Name(peer),plugin,e.Item.BaseId,(e.Op==TradeOp::Take?1:-1)*int(e.Count),before,false,variant},e.Cursor))
                refusal="inventory ledger commit refused";
            if(e.Op==TradeOp::Deposit&&!s.RescueFall)
                spdlog::info("STM native trade deposit checked: session {}, player {}, cursor {}, committed {}, reason {}",e.Session,id,e.Cursor+1,!refusal,refusal?refusal:"none");
            if (refusal) Send(p,{TradeOp::Error,0,e.Session});
            next();
        }
        // A pending deposit is not yet in escrow. Publishing its old
        // stock here can only overwrite the displayed buffer with stale
        // data; the verified debit ACK publishes the new stock to both.
        // Takes reserve stock at Commit and remain immediately visible.
        if (e.Op==TradeOp::Poll || e.Op==TradeOp::Accept || e.Op==TradeOp::Take)
        {
            ShowStock(ledger,p,peer,e.Session);
            if (e.Op!=TradeOp::Poll&&!s.RescueFall) ShowStock(ledger,peer,p,e.Session);
        }
    }
    catch(const std::exception& ex) {spdlog::error("Co-op trade: {}",ex.what()); Send(*packet.pPlayer,{TradeOp::Error,0,packet.Packet.Event.Session});}
}
