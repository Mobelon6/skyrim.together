#include <HomeRoomChoice.h>
#include <GameServer.h>
#include <World.h>
#include <Game/Player.h>
#include <Services/OverlayService.h>
#include <Services/CampaignAccess.h>
#include <HomeRegistry.h>
#include <HomeSnapshot.h>
#include <HomeEstateCatalog.h>
#include <HomeEstateConstruction.h>
#include <HomeCityPurchase.h>
#include <HomeSeatLeases.h>
#include <HomeLumber.h>
#include <HomeStewardArrival.h>
#include <Services/HomeVisit.h>
#include <chrono>
#include <map>
#include <InventoryEvidence.h>
#include <Messages/RequestPartyHome.h>
#include <Messages/NotifyPartyHome.h>

namespace
{
using Clock=std::chrono::steady_clock;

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
bool HomeVisit::CanEnter(Player&,uint32_t,uint32_t)
{
    return false;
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
        if (shared && e.AccessOp==10)
        {
            if (e.House||e.AccessGuest||e.AccessRight||
                e.SnapshotPart||e.SnapshotParts||!e.SnapshotDigest) return;
            const std::string_view raw(e.Visible.data(),e.Visible.size());
            const auto proposal=HomeEstateConstruction::Proposal(raw);
            if (!proposal) return;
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
            HomeEstateConstruction::ObserveShared(link.Journal,estate,character,e.AccessRevision,
                e.SaveRevision,e.SnapshotDigest,proposal->first,proposal->second);
        }
    }
    catch (const std::exception& e) {spdlog::error("Home registration: {}",e.what());}
}
