#include <HomeRoomChoice.h>
#include <GameServer.h>
#include <World.h>
#include <Game/Player.h>
#include <Services/OverlayService.h>
#include <Services/CampaignAccess.h>
#include <HomeRegistry.h>
#include <HomeSnapshot.h>
#include <HomePermissions.h>
#include <HomeLinkedAccess.h>
#include <HomeEstateCatalog.h>
#include <HomeEstateConstruction.h>
#include <HomeCityPurchase.h>
#include <HomeLocks.h>
#include <HomeResidents.h>
#include <HomeObjects.h>
#include <HomeSeatLeases.h>
#include <HomeLumber.h>
#include <HomeStewardArrival.h>
#include <Services/HomeVisit.h>
#include <chrono>
#include <map>
#include <sstream>
#include <iomanip>
#include <InventoryEvidence.h>
#include <Messages/RequestPartyHome.h>
#include <Messages/NotifyPartyHome.h>

namespace
{
using Clock=std::chrono::steady_clock;
struct PendingSnapshot {uint64_t Campaign{},Owner{};uint32_t Connection{};Clock::time_point Until;HomeSnapshot::Upload Data;};
std::map<uint32_t,PendingSnapshot> pendingSnapshots;
struct Lease {uint64_t Campaign{},Character{},Connection{};uint32_t Slot{};Clock::time_point Until;};
std::map<uint32_t,Lease> visits;

std::optional<GameId> WorkbenchForm(World& world,std::string_view raw)
{
    const auto key=TradeProperties::DecodeForm(raw);
    if (!key||!key->Valid()||key->Encode()!=raw) return {};
    const auto& mods=world.ctx().at<ModsComponent>();
    for (const auto* list:{&mods.GetStandardMods(),&mods.GetLiteMods()})
        for (const auto& [name,entry]:*list)
            if (InventoryEvidence::CanonicalPlugin({name.data(),name.size()})==key->Plugin&&
                (list!=&mods.GetLiteMods()||key->Local<=0xFFFu))
                return GameId(entry.id,key->Local);
    return {};
}
HomeSeatLeases::Table seats;
struct ConstructionUpload
{
    uint64_t Campaign{},Character{},Connection{},Location{},Nonce{};
    uint32_t Base{};
    Clock::time_point Until;
    HomeSnapshot::Upload Data;
};
std::map<uint32_t,ConstructionUpload> constructionUploads;
void ConstructionPart(Player& owner,const PartyHome& e)
{
    if(e.House||e.Owner||e.AccessRight||!e.AccessGuest||!e.AccessRevision||!e.SnapshotParts||
        !e.SnapshotDigest||e.SnapshotPart>=e.SnapshotParts||!owner.GetCharacter()||
        !owner.GetParty().JoinedPartyId)return;
    const auto group=uint64_t(*owner.GetParty().JoinedPartyId)+1;
    const auto now=Clock::now();
    if(!seats.HoldsConstruction(group,owner.GetId(),uint64_t(owner.GetConnectionId()),
        e.AccessGuest,owner.LocationEpoch(),now))return;
    const auto lease=seats.Seats.find(HomeSeatLeases::Key{group,HomeSeatLeases::ConstructionScope,std::string{}});
    if(lease==seats.Seats.end()||lease->second.ConstructionRevision!=e.AccessRevision)return;
    const auto character=CampaignAccess::Character(owner);
    if(!character||character!=e.Character)return;
    std::erase_if(constructionUploads,[&](const auto& entry){return entry.second.Until<=now;});
    if(!e.SnapshotPart)
    {
        if(!constructionUploads.contains(owner.GetId())&&constructionUploads.size()>=16)return;
        constructionUploads[owner.GetId()]={e.Campaign,character,uint64_t(owner.GetConnectionId()),
            owner.LocationEpoch(),e.AccessGuest,e.AccessRevision,now+std::chrono::seconds(30),{}};
    }
    auto found=constructionUploads.find(owner.GetId());
    if(found==constructionUploads.end())return;
    auto& u=found->second;
    if(u.Campaign!=e.Campaign||u.Character!=character||u.Connection!=uint64_t(owner.GetConnectionId())||
        u.Location!=owner.LocationEpoch()||u.Nonce!=e.AccessGuest||u.Base!=e.AccessRevision||
        !u.Data.Add(e.SnapshotDigest,e.SnapshotParts,e.SnapshotPart,{e.Visible.data(),e.Visible.size()}))
    {constructionUploads.erase(found);return;}
    u.Until=now+std::chrono::seconds(30);
    if(u.Data.Next!=u.Data.Parts)return;
    if(u.Data.Complete())
        if(const auto c=HomeLumber::DecodeConstruction(u.Data.Bytes);c&&c->Materials&&c->Character==character&&
            c->Lease==u.Nonce&&c->Base==u.Base)
        {
            bool valid=true;
            for(const auto& build:c->Builds)if(build.Trophy&&
                lease->second.Who.Ref!=TradeProperties::FormKey{"hearthfires.esm",build.Marker}.Encode())valid=false;
            if(valid)HomeLumber::PublishConstruction(CampaignAccess::Authority().Journal,*c);
        }
    constructionUploads.erase(found);
}
// Transient evidence; only admitted returns enter the construction journal.
std::map<std::pair<uint64_t,uint32_t>,HomeStewardArrival::Cohort> stewardCohorts;
void StewardPresence(World& world,Player& owner,const PartyHome& e)
{
    if(e.House||e.Owner||e.SnapshotPart||e.SnapshotParts!=1||!e.SnapshotDigest||
        e.AccessRevision||e.AccessRight>1||!e.Visible.empty()||
        e.AccessGuest>UINT32_MAX||(e.AccessRight&&e.AccessGuest)||
        (e.AccessGuest&&!HomeCityPurchase::PlotByQuest(static_cast<uint32_t>(e.AccessGuest))))return;
    const auto partyId=owner.GetParty().JoinedPartyId;
    auto* party=world.GetPartyService().GetPlayerParty(&owner);
    if(!partyId||!party||party->Members.size()!=2||!owner.GetCharacter())return;
    const auto cell=WorkbenchForm(world,{e.Root.data(),e.Root.size()});
    const auto& loc=owner.GetCellComponent();
    if(!cell||loc.Cell!=*cell||loc.HasExteriorEstate()||HomeScope::Private(loc.Cell.ModId))return;
    const auto key=TradeProperties::DecodeForm({e.Root.data(),e.Root.size()});
    if(!key)return;
    if(key->Plugin=="hearthfires.esm")
        if(const auto plot=HomeCityPurchase::PlotByInteriorCell(key->Local);plot&&!e.AccessRight&&plot!=e.AccessGuest)return;
    std::array<Player*,2> players{party->Members[0],party->Members[1]};
    if(!players[0]||!players[1]||players[0]==players[1])return;
    std::array<HomeStewardArrival::Peer,2> members{};
    for(unsigned i=0;i<2;++i)
    {
        const auto* p=players[i];
        if(!p->GetCharacter())return;
        members[i]={CampaignAccess::Character(*p),uint64_t(p->GetConnectionId())};
        if(!members[i].Character)return;
    }
    if(members[0].Character==members[1].Character)return;
    if(members[0].Character>members[1].Character){std::swap(members[0],members[1]);std::swap(players[0],players[1]);}
    const unsigned index=players[0]==&owner?0:players[1]==&owner?1:2;
    if(index>=2||members[index].Character!=e.Character)return;
    const auto now=Clock::now();
    for(auto it=stewardCohorts.begin();it!=stewardCohorts.end();)
        if(now-it->second.Last>HomeStewardArrival::Freshness)it=stewardCohorts.erase(it);else ++it;
    auto& cohort=stewardCohorts[{e.Campaign,*partyId}];
    if(cohort.Members!=members){cohort={};cohort.Members=members;}
    cohort.Report(index,{true,e.AccessRight==0,e.SnapshotDigest,owner.LocationEpoch(),
        static_cast<uint32_t>(e.AccessGuest),now},now);
    if(!cohort.Ready({players[0]->LocationEpoch(),players[1]->LocationEpoch()},now))return;
    const auto days=world.GetCalendarService().StewardDays();
    if(!days){cohort.Reset();return;}
    constexpr std::array<uint32_t,3> plots{HomeCityPurchase::Plots[0].EstateQuest,
        HomeCityPurchase::Plots[1].EstateQuest,HomeCityPurchase::Plots[2].EstateQuest};
    const auto returns=cohort.Observe(plots,*days);
    for(unsigned i=0;i<plots.size();++i)
        for(unsigned p=0;p<2;++p)if(returns[i]&(1u<<p))
            spdlog::info("STM steward arrival evidence: plot {:X}, character {}, cycle {}, shared days {}",
                plots[i],members[p].Character,cohort.Plots[i].Number,cohort.Plots[i].Elapsed);
    // Do not interleave automatic furnishing with an active construction
    // lease. Pending returns belong only to the current absence cycle.
    const auto lease=seats.Seats.find(HomeSeatLeases::Key{uint64_t(*partyId)+1,HomeSeatLeases::ConstructionScope,std::string{}});
    if(lease!=seats.Seats.end()&&lease->second.Until>now)return;
    auto& journal=CampaignAccess::Authority().Journal;
    for(unsigned i=0;i<plots.size();++i)
    {
        auto& cycle=cohort.Plots[i];
        if(!cycle.Pending||cycle.Away)continue;
        const auto paid=HomeLumber::PaidStewardRooms(journal,plots[i]);
        if(!paid)continue;
        if(!*paid){cycle.Pending=0;continue;}
        for(unsigned p=0;p<2;++p)if(cycle.Pending&(1u<<p))
        {
            const auto stock=HomeLumber::Read(journal);
            if(!stock)return;
            HomeStewardArrival::Step step{stock->NextSteward(),plots[i],
                std::bit_cast<uint32_t>(static_cast<float>(cycle.Elapsed)),*paid,members[p].Character};
            if(!HomeLumber::PublishSteward(journal,step))return;
            cycle.Pending&=static_cast<uint8_t>(~(1u<<p));
        }
    }
}
void PublicWorkbench(World& world,Player& owner,const PartyHome& e)
{
    if (e.Owner||e.House>HomeSeatLeases::ConstructionFlag||e.Campaign||e.Character||e.SaveRevision||e.SaveTag||
        !e.Profile.empty()||!e.Credential.empty()||e.SnapshotDigest>UINT32_MAX||e.SnapshotPart||e.SnapshotParts||
        e.AccessRevision||!e.AccessGuest||e.AccessRight>2||e.Root.size()>220||
        e.Visible.empty()||e.Visible.size()>220) return;
    const bool construction=e.House==HomeSeatLeases::ConstructionFlag;
    if(e.SnapshotDigest&&(!construction||e.AccessRight!=1))return;
    if(construction&&(!HomeEstateConstruction::SharedMode()||
        CampaignAccess::Authority().State()!=CampaignReplication::Link::Mode::Ready||
        !CampaignAccess::Character(owner)))return;
    const auto stock=construction?HomeLumber::Read(CampaignAccess::Authority().Journal):std::nullopt;
    if(construction&&!stock)return;
    const auto now=Clock::now();
    seats.Prune(now,[&](const HomeSeatLeases::Claim& c)
    {
        auto* p=world.GetPlayerManager().GetById(c.Player);
        if (!p||uint64_t(p->GetConnectionId())!=c.Connection||!p->GetCharacter()||
            !world.GetPartyService().GetPlayerParty(p)||p->LocationEpoch()!=c.Location) return false;
        if(c.Group&&(!p->GetParty().JoinedPartyId||
            uint64_t(*p->GetParty().JoinedPartyId)+1!=c.Group))return false;
        const auto& loc=p->GetCellComponent();
        return !loc.HasExteriorEstate()&&!HomeScope::Private(loc.Cell.ModId)&&
            loc.Cell.ModId==c.CellMod&&loc.Cell.BaseId==c.Cell;
    });
    const auto cell=WorkbenchForm(world,{e.Root.data(),e.Root.size()});
    const auto ref=WorkbenchForm(world,{e.Visible.data(),e.Visible.size()});
    const auto& loc=owner.GetCellComponent();
    if (!cell||!ref||!owner.GetCharacter()||!world.GetPartyService().GetPlayerParty(&owner)||
        loc.HasExteriorEstate()||HomeScope::Private(loc.Cell.ModId)||loc.Cell!=*cell) return;
    // Separate in-memory table for ordinary shared references. The authenticated
    // live connection/player and its location epoch are the temporary identity;
    // no campaign admission, property registration or durable record is needed.
    const auto party=owner.GetParty().JoinedPartyId;
    if(!party)return;
    // Use the stable server party ID, not its mutable leader or the
    // requested reference/cell. Ordinary workbench scope is unchanged.
    HomeSeatLeases::Claim claim{1,uint64_t(owner.GetId())+1,uint64_t(owner.GetConnectionId()),
        e.AccessGuest,owner.GetId(),construction?HomeSeatLeases::ConstructionScope:HomeSeatLeases::WorkbenchScope,cell->BaseId,
        std::string(e.Visible.data(),e.Visible.size()),cell->ModId,owner.LocationEpoch(),
        construction?uint64_t(*party)+1:0};
    const bool stale=construction&&e.AccessRight==1&&(!stock->Plots||stock->Revision!=e.SnapshotDigest);
    const bool granted=!stale&&seats.Change(e.AccessRight,claim,now);
    NotifyPartyHome reply;auto& r=reply.Event;
    r.Owner=owner.GetId();r.Root=e.Root;r.Visible=e.Visible;r.House=e.House;
    r.AccessOp=HomeSeatLeases::WorkbenchOperation;r.AccessGuest=e.AccessGuest;
    r.AccessRevision=e.AccessRight;r.AccessRight=stale?2u:granted?1u:0u;
    if(construction&&e.AccessRight==1&&granted)
    {
        auto& admitted=seats.Seats.at(HomeSeatLeases::Key{uint64_t(*party)+1,HomeSeatLeases::ConstructionScope,std::string{}});
        if(!admitted.ConstructionRevision)admitted.ConstructionRevision=stock->Revision;
        r.SnapshotDigest=admitted.ConstructionRevision;r.SnapshotPart=stock->Count;
    }
    owner.Send(reply);
}
}
bool HomeVisit::CanEnter(Player& player,uint32_t mod,uint32_t base)
{
    if (HomeEstateConstruction::SharedMode()) return false;
    auto& link=CampaignAccess::Authority();
    const auto character=CampaignAccess::Character(player);
    if (link.State()!=CampaignReplication::Link::Mode::Ready || !HomeRegistry::Scoped(mod) || !character) return false;
    if (HomeRegistry::OwnsCell(link.Journal,character,mod,base)) return true;
    const auto slot=mod&HomeRegistry::MaxSlot;
    const auto home=HomeRegistry::BySlot(link.Journal,slot);
    const auto found=visits.find(player.GetId());
    return home && home->Root.Local==base && found!=visits.end() &&
        found->second.Campaign==link.Campaign && found->second.Character==character &&
        found->second.Connection==uint64_t(player.GetConnectionId()) &&
        found->second.Slot==slot && Clock::now()<found->second.Until &&
        HomePermissions::Effective(link.Journal,slot,character)!=HomePermissions::Right::None;
}
HomeScope::EstateContext HomeVisit::EstateFor(Player& player,uint32_t mod,uint32_t base) noexcept
{
    try
    {
        if (!CanEnter(player,mod,base)) return {};
        auto& link=CampaignAccess::Authority();
        const auto& catalog=HomeEstateCatalog::Host();
        const auto room=HomeRegistry::BySlot(link.Journal,mod&HomeRegistry::MaxSlot);
        if (!catalog||!room) return {};
        return HomeEstateCatalog::Identity(*catalog,link.Journal,link.Campaign,*room).value_or(HomeScope::EstateContext{});
    }
    catch (...) {return {};}
}
void OverlayService::OnHome(const PacketEvent<RequestPartyHome>& packet) noexcept
{
    try
    {
        auto* owner=packet.pPlayer;
        if (!owner) return;
        const auto& e=packet.Packet.Event;
        if (e.AccessOp==HomeSeatLeases::WorkbenchOperation)
        {PublicWorkbench(m_world,*owner,e);return;}
        auto& link=CampaignAccess::Authority();
        if (link.State()!=CampaignReplication::Link::Mode::Disabled)
        {
            // Only the authenticated character may register its observed home.
            // This is not a guest grant or a write to an existing house snapshot.
            if (link.State()!=CampaignReplication::Link::Mode::Ready || e.Owner ||
                !e.Campaign || !e.Character || e.Root.size()>220 ||
                e.Profile.size()>128 || e.Credential.size()!=64 ||
                e.Visible.size()>HomeSnapshot::PartBytes) return;
            const CampaignIdentity::Stamp stamp{e.Campaign,e.Character,{e.SaveRevision,e.SaveTag}};
            if (!CampaignAccess::Admit(m_world,*owner,stamp,{e.Profile.data(),e.Profile.size()},
                {e.Credential.data(),e.Credential.size()})) return;
            // Purchases also accept canonical plot+room operation keys.
            // All other home routes still require an original FormKey.
            const bool shared=HomeEstateConstruction::SharedMode();
            if(e.AccessOp==HomeRoomChoice::Operation)
            {
                const auto* room=HomeRoomChoice::Find(e.House);
                if(shared&&room&&e.Root.empty()&&e.Visible.empty()&&!e.AccessGuest&&e.AccessRight<=1&&
                    !e.SnapshotDigest&&!e.SnapshotPart&&!e.SnapshotParts&&owner->GetCharacter()&&
                    m_world.GetPartyService().GetPlayerParty(owner)&&CampaignAccess::Character(*owner)==e.Character)
                    HomeRoomChoice::Publish(link.Journal,*room,e.AccessRevision,e.AccessRight!=0);
                return;
            }
            if(e.AccessOp==HomeStewardArrival::Operation)
            {if(shared)StewardPresence(m_world,*owner,e);return;}
            if (e.AccessOp==HomeCityPurchase::Operation)
            {
                if (!shared||e.House||e.Owner||e.SnapshotDigest||e.SnapshotPart||e.SnapshotParts||
                    !e.Visible.empty()||e.AccessRight>2||!e.AccessGuest||e.AccessGuest>INT32_MAX||
                    !owner->GetCharacter()||!m_world.GetPartyService().GetPlayerParty(owner)) return;
                const auto* house=HomeCityPurchase::FromKey({e.Root.data(),e.Root.size()});
                const auto character=CampaignAccess::Character(*owner);
                if (!house||!character||character!=e.Character) return;
                HomeCityPurchase::Publish(link.Journal,{house->Cell,e.AccessRevision,
                    static_cast<uint32_t>(e.AccessGuest),character,
                    static_cast<HomeCityPurchase::Action>(e.AccessRight)});
                return;
            }
            auto root=TradeProperties::DecodeForm({e.Root.data(),e.Root.size()});
            if (!root || !root->Valid()) return;
            if(e.AccessOp==HomeLumber::ConstructionOperation)
            {
                if(shared&&root->Plugin=="hearthfires.esm"&&root->Local==HomeCityPurchase::Logs)
                    ConstructionPart(*owner,e);
                return;
            }
            // Legacy rows remain readable, but new construction effects
            // cannot be admitted separately from the workbench transaction.
            if(e.AccessOp==HomeLumber::ExteriorOperation)return;
            if(e.AccessOp==HomeLumber::Operation)
            {
                if(!shared||e.House||e.Owner||e.SnapshotDigest||e.SnapshotPart||e.SnapshotParts||
                    e.AccessRevision||e.AccessGuest||e.AccessRight||
                    root->Plugin!="hearthfires.esm"||root->Local!=HomeCityPurchase::Logs||
                    !owner->GetCharacter()||!owner->GetParty().JoinedPartyId)return;
                const auto c=HomeLumber::Decode({e.Visible.data(),e.Visible.size()});
                const auto character=CampaignAccess::Character(*owner);
                if(!c||!character||c->Character!=character||character!=e.Character)return;
                // A delivered receipt is idempotent even if the native menu
                // has since closed. A new debit requires the current lease.
                if(HomeLumber::Recorded(link.Journal,*c))return;
                if(c->Delta<0)return; // construction debits require the atomic batch
                HomeLumber::Publish(link.Journal,*c);return;
            }
            if (shared&&e.AccessOp!=10) return; // no private registration/visit in transition campaign
            if (e.AccessOp==9||e.AccessOp==10)
            {
                if (shared!=(e.AccessOp==10)||e.House||e.AccessGuest||e.AccessRight||
                    e.SnapshotPart||e.SnapshotParts||!e.SnapshotDigest) return;
                const std::string_view raw(e.Visible.data(),e.Visible.size());
                const auto proposal=shared?HomeEstateConstruction::Proposal(raw):std::nullopt;
                if (shared?!proposal:!HomeEstateConstruction::ValidBits(raw)) return;
                const auto& catalog=HomeEstateCatalog::Host();
                if (!catalog||!owner->GetCharacter()) return;
                const auto found=catalog->Estates.find(root->Encode());
                if (found==catalog->Estates.end()) return;
                const auto& estate=found->second;
                const auto world=TradeProperties::DecodeForm(estate.World);
                const auto& location=owner->GetCellComponent();
                if (!world||!location.WorldSpaceId||location.WorldSpaceId.BaseId!=world->Local||
                    location.HasExteriorEstate()) return;
                const auto& mods=m_world.ctx().at<ModsComponent>();
                bool sameWorld=false;
                for (const auto* list:{&mods.GetStandardMods(),&mods.GetLiteMods()})
                    for (const auto& [name,entry]:*list)
                        if (entry.id==location.WorldSpaceId.ModId&&
                            InventoryEvidence::CanonicalPlugin({name.data(),name.size()})==world->Plugin) sameWorld=true;
                const auto* movement=m_world.try_get<MovementComponent>(*owner->GetCharacter());
                if (!sameWorld||!movement||!movement->LastMovement.Seen||
                    movement->LastMovement.Location!=owner->LocationEpoch()||
                    !estate.ContainsCandidate(estate.World,movement->Position.x,movement->Position.y)) return;
                const auto character=CampaignAccess::Character(*owner);
                if (shared)
                {
                    HomeEstateConstruction::ObserveShared(link.Journal,estate,character,e.AccessRevision,
                        e.SaveRevision,e.SnapshotDigest,proposal->first,proposal->second);
                    return;
                }
                HomeEstateConstruction::Publish(link.Journal,estate,character,e.AccessRevision,
                    e.SaveRevision,e.SnapshotDigest,{e.Visible.data(),e.Visible.size()});
                return;
            }
            if (e.AccessOp==8)
            {
                if (!e.House||!e.AccessGuest||e.AccessRight>2||e.AccessRevision||
                    e.SnapshotDigest||e.SnapshotPart||e.SnapshotParts||e.Visible.empty()||e.Visible.size()>220) return;
                const auto key=TradeProperties::DecodeForm({e.Visible.data(),e.Visible.size()});
                if (!key||!key->Valid()||key->Encode()!=std::string(e.Visible.data(),e.Visible.size())) return;
                const auto character=CampaignAccess::Character(*owner);
                const auto home=HomeRegistry::BySlot(link.Journal,e.House);
                if (!home||home->Root.Encode()!=root->Encode()) return;
                static HomeSeatLeases::Table seats;
                const auto now=Clock::now();
                seats.Prune(now,[&](const HomeSeatLeases::Claim& c)
                {
                    auto* p=m_world.GetPlayerManager().GetById(c.Player);
                    if (!p||c.Campaign!=link.Campaign||uint64_t(p->GetConnectionId())!=c.Connection||
                        CampaignAccess::Character(*p)!=c.Character) return false;
                    const auto& cell=p->GetCellComponent().Cell;
                    return cell.ModId==(HomeRegistry::ScopePrefix|c.Slot)&&cell.BaseId==c.Cell&&
                        HomeVisit::CanEnter(*p,cell.ModId,cell.BaseId);
                });
                HomeSeatLeases::Claim claim{link.Campaign,character,uint64_t(owner->GetConnectionId()),e.AccessGuest,
                    owner->GetId(),e.House,home->Root.Local,key->Encode()};
                const auto& cell=owner->GetCellComponent().Cell;
                bool eligible=e.AccessRight==0;
                if (e.AccessRight&&cell.ModId==(HomeRegistry::ScopePrefix|e.House)&&
                    cell.BaseId==claim.Cell&&HomeVisit::CanEnter(*owner,cell.ModId,cell.BaseId)&&owner->GetCharacter())
                {
                    if (e.AccessRight==2) eligible=true;
                    else
                    {
                        const auto objects=HomeObjects::Read(link.Journal,e.House);
                        const auto* movement=m_world.try_get<MovementComponent>(*owner->GetCharacter());
                        if (objects&&movement)
                        {
                            const auto it=objects->find(claim.Ref);
                            if (it!=objects->end()&&it->second.Type==40&&!it->second.Value.Disabled&&!it->second.Inventory)
                            {
                                const auto& pose=it->second.Value.Transform;
                                const double x=double(movement->Position.x)-std::bit_cast<float>(pose[0]);
                                const double y=double(movement->Position.y)-std::bit_cast<float>(pose[1]);
                                const double z=double(movement->Position.z)-std::bit_cast<float>(pose[2]);
                                eligible=std::isfinite(x+y+z)&&x*x+y*y+z*z<=350.0*350.0;
                            }
                        }
                    }
                }
                const bool granted=eligible&&seats.Change(e.AccessRight,claim,now);
                NotifyPartyHome result;auto& r=result.Event;
                r.Campaign=link.Campaign;r.Character=character;r.Owner=owner->GetId();r.House=e.House;
                r.Root=root->Encode().c_str();r.Visible=claim.Ref.c_str();r.AccessOp=8;
                r.AccessGuest=e.AccessGuest;r.AccessRevision=e.AccessRight;r.AccessRight=granted?1u:0u;
                owner->Send(result);return;
            }
            if (e.AccessOp==7)
            {
                if (!e.House || e.AccessGuest || (e.AccessRight!=1 && e.AccessRight!=3) ||
                    e.SnapshotDigest || e.SnapshotPart || e.SnapshotParts || e.Visible.empty()) return;
                const auto character=CampaignAccess::Character(*owner);
                const auto home=HomeRegistry::BySlot(link.Journal,e.House);
                const auto& cell=owner->GetCellComponent().Cell;
                if (!home || home->Owner==character || home->Root.Encode()!=root->Encode() ||
                    cell.ModId!=(HomeRegistry::ScopePrefix|e.House) ||
                    !HomeVisit::CanEnter(*owner,cell.ModId,cell.BaseId) || !owner->GetCharacter()) return;
                const auto* movement=m_world.try_get<MovementComponent>(*owner->GetCharacter());
                if (!movement) return;
                HomeObjects::SetGuestDoor(link.Journal,character,e.House,
                    std::string(e.Visible.data(),e.Visible.size()),e.AccessRevision,e.AccessRight,
                    {movement->Position.x,movement->Position.y,movement->Position.z});
                return;
            }
            if (e.AccessOp==6)
            {
                if (!e.House || e.AccessGuest || e.AccessRight || e.SnapshotDigest ||
                    e.SnapshotPart || e.SnapshotParts || e.Visible.empty()) return;
                const auto character=CampaignAccess::Character(*owner);
                const auto home=HomeRegistry::BySlot(link.Journal,e.House);
                const auto& cell=owner->GetCellComponent().Cell;
                if (!home || !home->Same(character,*root) || cell.ModId!=(HomeRegistry::ScopePrefix|e.House) ||
                    !HomeRegistry::OwnsCell(link.Journal,character,cell.ModId,cell.BaseId)) return;
                const auto change=HomeObjects::Decode({e.Visible.data(),e.Visible.size()});
                if (change && change->Slot==e.House && change->SaveRevision==e.SaveRevision)
                    HomeObjects::Set(link.Journal,character,*change,e.AccessRevision);
                return;
            }
            if (e.AccessOp==5)
            {
                if (!e.House || e.AccessGuest || e.AccessRight || e.SnapshotDigest ||
                    e.SnapshotPart || e.SnapshotParts || e.Visible.empty()) return;
                const auto character=CampaignAccess::Character(*owner);
                const auto home=HomeRegistry::BySlot(link.Journal,e.House);
                const auto& cell=owner->GetCellComponent().Cell;
                if (!home || !home->Same(character,*root) || cell.ModId!=(HomeRegistry::ScopePrefix|e.House) ||
                    !HomeRegistry::OwnsCell(link.Journal,character,cell.ModId,cell.BaseId)) return;
                auto resident=HomeResidents::Decode({e.Visible.data(),e.Visible.size()});
                if (resident) HomeResidents::Set(link.Journal,character,e.House,e.AccessRevision,e.SaveRevision,*resident);
                return;
            }
            if (e.AccessOp==4)
            {
                if (!e.House || e.AccessRight<1 || e.AccessRight>2 || e.AccessGuest>255 ||
                    e.SnapshotDigest || e.SnapshotPart || e.SnapshotParts || e.Visible.empty()) return;
                const auto character=CampaignAccess::Character(*owner);
                const auto home=HomeRegistry::BySlot(link.Journal,e.House);
                const auto& cell=owner->GetCellComponent().Cell;
                if (!home || !home->Same(character,*root) ||
                    cell.ModId!=(HomeRegistry::ScopePrefix|e.House) ||
                    !HomeRegistry::OwnsCell(link.Journal,character,cell.ModId,cell.BaseId)) return;
                HomeLocks::Set(link.Journal,character,e.House,{e.Visible.data(),e.Visible.size()},
                    e.AccessRevision,e.AccessRight,static_cast<uint32_t>(e.AccessGuest));
                return;
            }
            if (e.AccessOp==3)
            {
                if (!e.House || !e.AccessGuest || e.AccessGuest>UINT32_MAX || e.AccessRevision || e.AccessRight ||
                    e.SnapshotDigest || e.SnapshotPart || e.SnapshotParts || !e.Visible.empty()) return;
                const auto character=CampaignAccess::Character(*owner);
                const auto home=HomeRegistry::BySlot(link.Journal,e.House);
                auto right=HomePermissions::Right::None;
                if (home && home->Owner!=character && home->Root.Encode()==root->Encode() &&
                    HomeSnapshot::Read(link.Journal,e.House).State==HomeSnapshot::Status::Ready)
                    right=HomePermissions::Effective(link.Journal,e.House,character);
                const auto now=Clock::now();
                std::erase_if(visits,[&](const auto& row){return row.second.Until<=now;});
                if (right==HomePermissions::Right::None) visits.erase(owner->GetId());
                else visits[owner->GetId()]={link.Campaign,character,uint64_t(owner->GetConnectionId()),e.House,now+std::chrono::seconds(30)};
                NotifyPartyHome result;auto& r=result.Event;
                r.Campaign=link.Campaign;r.Character=character;r.Owner=owner->GetId();r.House=e.House;
                r.Root=root->Encode().c_str();r.AccessOp=3;r.AccessGuest=e.AccessGuest;r.AccessRight=static_cast<uint32_t>(right);
                owner->Send(result);return;
            }
            if (e.AccessOp)
            {
                if ((e.AccessOp!=1 && e.AccessOp!=2) || !e.House || e.AccessRight>2 || !e.AccessGuest ||
                    e.SnapshotDigest || e.SnapshotPart || e.SnapshotParts || !e.Visible.empty()) return;
                const auto character=CampaignAccess::Character(*owner);
                const auto home=HomeRegistry::BySlot(link.Journal,e.House);
                if (!home || !home->Same(character,*root)) return;
                const auto prior=HomePermissions::Read(link.Journal);
                const auto roomSlots=HomeLinkedAccess::RegisteredRooms(link.Journal,*home);
                if (!prior||roomSlots.empty()) return;
                const auto& estateCatalog=HomeEstateCatalog::Host();
                const auto* estate=estateCatalog?estateCatalog->ForRoom(home->Root.Encode()):nullptr;
                // Resolve stable character IDs on the authority. Include
                // existing grants even when the guest is not connected.
                std::map<uint64_t,std::string> candidates;
                for (const auto& [key,right]:prior->Guests)
                    if (std::binary_search(roomSlots.begin(),roomSlots.end(),key.first))
                        candidates[key.second]="персонаж "+std::to_string(key.second);
                if (auto* party=m_world.GetPartyService().GetPlayerParty(owner))
                    for (auto* member:party->Members)
                    {
                        const auto id=CampaignAccess::Character(*member);
                        if (!id || id==character) continue;
                        std::string name(member->GetUsername().begin(),member->GetUsername().end());
                        for (char& c:name) if (static_cast<unsigned char>(c)<32 || c==127) c=' ';
                        if (name.empty() || name.size()>128) name="персонаж "+std::to_string(id);
                        candidates[id]=std::move(name);
                    }
                if (e.AccessOp==2)
                {
                    if (e.AccessRevision || e.AccessRight || e.AccessGuest>UINT32_MAX) return;
                    std::ostringstream rows;
                    for (const auto& [id,name]:candidates)
                    {
                        const auto right=HomePermissions::Effective(link.Journal,e.House,id);
                        const auto estateRight=estate?HomePermissions::EstateRight(*prior,character,estate->Quest,id):right;
                        const bool mixed=(estate&&estateRight!=right)||std::any_of(roomSlots.begin(),roomSlots.end(),[&](uint32_t slot)
                            {return HomePermissions::Effective(link.Journal,slot,id)!=right;});
                        rows<<id<<' '<<(mixed?3u:static_cast<uint32_t>(right))
                            <<' '<<std::quoted(name+(mixed?" (частичные права)":estate?" (всё поместье, включая будущие помещения)":roomSlots.size()>1?" (все связанные помещения)":""))<<'\n';
                    }
                    const auto list=rows.str();
                    if (list.size()>HomeSnapshot::PartBytes) return;
                    NotifyPartyHome response;auto& r=response.Event;
                    r.Campaign=link.Campaign;r.Character=character;r.Owner=owner->GetId();
                    r.House=e.House;r.Root=home->Root.Encode().c_str();r.AccessOp=2;
                    r.AccessGuest=e.AccessGuest;r.AccessRevision=prior->Revision;r.Visible=list.c_str();
                    owner->Send(response);return;
                }
                if (!candidates.count(e.AccessGuest)) return;
                const auto right=static_cast<HomePermissions::Right>(e.AccessRight);
                const bool applied=estate?
                    HomePermissions::SetEstate(link.Journal,character,estate->Quest,estate->Rooms,e.AccessGuest,right,e.AccessRevision):
                    roomSlots.size()==1?
                    HomePermissions::Set(link.Journal,character,e.House,e.AccessGuest,right,e.AccessRevision):
                    HomePermissions::SetGroup(link.Journal,character,roomSlots,e.AccessGuest,right,e.AccessRevision);
                if (!applied) return;
                const auto rules=HomePermissions::Read(link.Journal);
                if (!rules) return;
                NotifyPartyHome result;
                result.Event.Campaign=link.Campaign;result.Event.Character=character;
                result.Event.Owner=owner->GetId();result.Event.House=e.House;
                result.Event.Root=home->Root.Encode().c_str();
                result.Event.AccessOp=1;result.Event.AccessGuest=e.AccessGuest;
                result.Event.AccessRight=e.AccessRight;result.Event.AccessRevision=rules->Revision;
                owner->Send(result);
                return;
            }
            if (e.AccessRevision || e.AccessRight || e.AccessGuest) return;
            if (e.SnapshotParts)
            {
                const auto home=HomeRegistry::BySlot(link.Journal,e.House);
                const auto character=CampaignAccess::Character(*owner);
                if (!home || !home->Same(character,*root) ||
                    !HomeRegistry::OwnsCell(link.Journal,character,owner->GetCellComponent().Cell.ModId,
                    owner->GetCellComponent().Cell.BaseId) ||
                    (owner->GetCellComponent().Cell.ModId&HomeRegistry::MaxSlot)!=e.House) return;
                if (HomeSnapshot::Read(link.Journal,e.House).State!=HomeSnapshot::Status::Missing) return;
                const auto now=Clock::now();
                std::erase_if(pendingSnapshots,[&](const auto& row){return row.second.Until<now;});
                if (!pendingSnapshots.count(e.House) && (e.SnapshotPart || pendingSnapshots.size()>=16)) return;
                auto& p=pendingSnapshots[e.House];
                if (!e.SnapshotPart) {p={};p.Campaign=e.Campaign;p.Owner=character;p.Connection=owner->GetId();}
                if (p.Campaign!=e.Campaign || p.Owner!=character || p.Connection!=owner->GetId()) return;
                p.Until=now+std::chrono::seconds(30);
                if (!p.Data.Add(e.SnapshotDigest,e.SnapshotParts,e.SnapshotPart,{e.Visible.data(),e.Visible.size()}))
                {pendingSnapshots.erase(e.House);return;}
                if (p.Data.Next==p.Data.Parts)
                {
                    if (p.Data.Complete() && HomeSnapshot::Publish(link.Journal,e.House,p.Data.Bytes))
                        spdlog::info("Initial static home baseline published for slot {}",e.House);
                    pendingSnapshots.erase(e.House);
                }
                return;
            }
            if (e.House || e.SnapshotDigest || e.SnapshotPart || !e.Visible.empty()) return;
            const auto& mods=m_world.ctx().at<ModsComponent>();
            bool known=false;
            for (const auto* list:{&mods.GetStandardMods(),&mods.GetLiteMods()})
                for (const auto& [name,entry]:*list)
                {
                    (void)entry;
                    if (InventoryEvidence::CanonicalPlugin({name.data(),name.size()})==root->Plugin &&
                        (list!=&mods.GetLiteMods() || root->Local<=0xFFFu)) known=true;
                }
            if (!known) return;
            // Existing registration is immutable, including across stale saves
            // and reconnects. The normal campaign replica delivers this record.
            auto home=HomeRegistry::Register(link.Journal,CampaignAccess::Character(*owner),*root);
            if (!home) return;
            NotifyPartyHome accepted;
            accepted.Event.Campaign=link.Campaign;
            accepted.Event.Character=home->Owner;
            accepted.Event.Owner=owner->GetId();
            accepted.Event.House=home->Slot;
            accepted.Event.Root=home->Root.Encode().c_str();
            owner->Send(accepted); // Never echo the credential.
            return;
        }
        if (e.Campaign || e.Character || e.SaveRevision || e.SaveTag ||
            !e.Profile.empty() || !e.Credential.empty() || !e.Root.empty() ||
            e.SnapshotDigest || e.SnapshotPart || e.SnapshotParts ||
            e.AccessOp || e.AccessRevision || e.AccessRight || e.AccessGuest) return;
        auto* party=m_world.GetPartyService().GetPlayerParty(owner);
        if (!party || !e.House || e.Visible.size()>16384 ||
            std::any_of(e.Visible.begin(),e.Visible.end(),[](char c){return c!='1' && c!='0' && c!='?';})) return;
        NotifyPartyHome msg;
        msg.Event=e; msg.Event.Owner=owner->GetId();
        for (auto* other:party->Members) if (other!=owner) other->Send(msg);
    }
    catch (const std::exception& e) {spdlog::error("Home registration: {}",e.what());}
}
