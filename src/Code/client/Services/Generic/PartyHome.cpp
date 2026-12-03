#include <TiltedOnlinePCH.h>
#include <World.h>
#include <Services/HomeInstance.h>
#include <Services/Workbench.h>
#include <HomeSeatLeases.h>
#include <HomeLumber.h>
#include <HomeStewardArrival.h>
#include <Games/Overrides.h>
#include <Forms/TESBoundObject.h>
#include <Events/ActivateEvent.h>
#include <AI/AIProcess.h>
#include <Misc/MiddleProcess.h>
#include <Services/PapyrusService.h>
#include <HomeEstateConstruction.h>
#include <HomeCityPurchase.h>
#include <Services/CityHomeClient.h>
#include <Services/ScriptedTravelClient.h>
#include <Games/Misc/MenuTopicManager.h>
#include <Forms/TESGlobal.h>
#include <cmath>
#include <Forms/TESWorldSpace.h>
#include <cstdlib>
#include <Services/HomePlacementClient.h>
#include <Services/CampaignAccess.h>
#include <HomeRegistry.h>
#include <HomeSnapshot.h>
#include <HomeCatalog.h>
#include <Services/NativeTrade.h>
#include <InventoryEvidence.h>
#include <Services/OverlayClient.h>
#include <Services/OverlayService.h>
#include <OverlayApp.hpp>
#include <PlayerCharacter.h>
#include <Games/TES.h>
#include <Forms/TESFaction.h>
#include <Forms/TESNPC.h>
#include <Games/ActorExtension.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/BGSEncounterZone.h>
#include <ExtraData/ExtraDataList.h>
#include <cstring>
#include <Messages/NotifyPartyHome.h>
#include <Messages/RequestPartyHome.h>
#include <Interface/UI.h>
#include <Utils.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <set>

namespace
{
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
// Quarantine a CELL from the retired projection plugin if an older ESS loads it.
std::atomic_uint64_t activeHomeRoute{};

std::optional<HomeCatalog::Catalog> projectionCatalog;
bool LoadProjectionCatalog()
{
    if (projectionCatalog) return true;
    auto* mods=ModManager::Get();
    auto* plugin=mods?mods->GetByName("SkyrimCoopHomeInstances.esp"):nullptr;
    if (!plugin || !plugin->IsLoaded() || plugin->IsLite()) return false;
    std::ifstream input(std::filesystem::path("Data")/"SkyrimTogetherReborn"/"config"/"CoopHomeInstances.txt");
    auto catalog=HomeCatalog::Read(input);
    if (!catalog) return false;
    projectionCatalog=std::move(catalog);
    return true;
}
uint32_t CatalogForm(const TradeProperties::FormKey& key)
{
    auto* mods=ModManager::Get();
    auto* plugin=mods?mods->GetByName(key.Plugin.c_str()):nullptr;
    if (!key.Valid() || !plugin || !plugin->IsLoaded() || (plugin->IsLite()&&key.Local>0xFFF)) return 0;
    return plugin->GetFormId(key.Local);
}
const HomeCatalog::Cell* CatalogCell(uint32_t id)
{
    if (!LoadProjectionCatalog()) return nullptr;
    for (const auto& [_,cell]:*projectionCatalog)
        if (CatalogForm(cell.Root)==id) return &cell;
    return nullptr;
}
std::optional<TradeProperties::FormKey> NativeFormKey(uint32_t form)
{
    std::vector<InventoryEvidence::PluginSlot> slots;
    if (auto* mods=ModManager::Get())
        for (const auto* mod:mods->mods)
        {
            if (!mod || !mod->IsLoaded()) continue;
            const auto* end=std::find(mod->filename,mod->filename+sizeof(mod->filename),'\0');
            if (end!=mod->filename+sizeof(mod->filename))
                slots.push_back({mod->GetId(),mod->IsLite(),std::string(mod->filename,end)});
        }
    const auto key=InventoryEvidence::Resolve(form,slots);
    if (!key) return {};
    TradeProperties::FormKey root{key->Plugin,key->Local};
    return root.Valid()?std::optional<TradeProperties::FormKey>(std::move(root)):std::nullopt;
}
bool NativeStanding(World& world,const Actor& actor)
{
    // Same ActorState sit/sleep field used by Interaction02's interpolation.
    if (((actor.actorState.flags1 >> 14) & 15u)!=0) return false;
    const auto* get=world.ctx().at<PapyrusService>().Get("Actor","GetSitState");
    return !get || PapyrusFunction<int32_t,Actor>(get)(&actor)==0;
}
struct WorkbenchRequest
{
    uint64_t Nonce{};
    uint32_t Form{},Cell{},Await{};
    std::string Root,Ref;
    uint8_t Unk{};
    bool DefaultProcessing{},Started{},Warned{},Construction{};
    Clock::time_point Deadline{},Next{},Expires{};
    HomeSeatLeases::Usage Use;
    uint64_t Epoch{};
    uint32_t BaseRevision{};
    bool Closing{},Interrupted{},Committed{};
    uint32_t MaterialCursor{},LogsSpent{};
    bool MaterialSeen{},MaterialInvalid{};
    std::map<std::pair<std::string,std::string>,HomeSnapshot::Item> Materials;
    Clock::time_point Changed{};
};
WorkbenchRequest workbench;
uint64_t workbenchNonce{};
std::atomic_uint64_t materialLease{};
std::atomic_uint32_t materialThread{};
std::optional<uint32_t> PersonalMaterialCursor();
bool WritePersonalMaterialCursor(World&,uint32_t expected,uint32_t next);
bool LumberReady();
uint32_t LumberRevision();
bool LumberGrant(uint32_t revision,uint32_t count);
bool LumberSettled();
bool LumberFailed();
void UpdateLumber(World&);
std::atomic_bool lumberBusy{};
struct ExteriorTrack
{
    uint64_t Epoch{},Campaign{},Character{};
    uint32_t Revision{};
    std::vector<HomeLumber::Exterior> Pending;
    std::string Dispatched,StructureDone,InteriorSeen;
    std::set<std::string> InteriorDone,TrophyApplied,Confirmed;
    std::optional<HomeLumber::Construction> Batch;
    std::string BatchBytes;
    uint32_t UploadNext{},MaterialWaiting{};
    Clock::time_point Next{};
    bool Ready{},Conflict{};
};
ExteriorTrack exterior;
std::atomic_bool exteriorBusy{};
bool ExteriorSettled(){return exterior.Pending.empty()&&!exterior.Conflict&&!exteriorBusy.load(std::memory_order_acquire);}
void UpdateExterior(World&);
bool WorkbenchContext(World& world,PlayerCharacter& player,TESObjectREFR& object,bool construction) noexcept
{
    auto* cell=player.GetParentCellEx();
    auto* target=object.GetParentCellEx();
    if (!world.GetTransport().IsOnline()||!world.GetPartyService().IsInParty()||
        world.IsLoadingSave()||!CampaignAccess::GameReady()||!cell||!cell->IsAttached()||
        !target||!target->IsAttached()||(!construction&&!Workbench::OrdinaryRoute(&object))||
        (construction&&(object.IsTemporary()||object.IsDeleted()||object.IsDisabled()||
            !HomeEstateConstruction::SharedMode()||CampaignAccess::Mode()!=CampaignReplication::Link::Mode::Ready||
            HomeInstance::ProjectionForm(target->formID)||HomeInstance::PrivateCell(target->formID)))||
        HomeInstance::PrivateCell(cell->formID)||
        HomeInstance::ProjectionForm(cell->formID)||
        (cell!=target&&(!cell->worldspace||cell->worldspace!=target->worldspace))) return false;
    return glm::distance(static_cast<const glm::vec3&>(player.position),
        static_cast<const glm::vec3&>(object.position))<=350.f;
}
bool SendWorkbench(World& world,uint32_t action)
{
    if (!workbench.Nonce||!world.GetTransport().IsOnline()) return false;
    RequestPartyHome request;auto& e=request.Event;
    e.AccessOp=HomeSeatLeases::WorkbenchOperation;e.AccessGuest=workbench.Nonce;
    e.House=workbench.Construction?HomeSeatLeases::ConstructionFlag:0;
    if(workbench.Construction&&action==1)e.SnapshotDigest=LumberRevision();
    e.AccessRight=action;e.Root=workbench.Root.c_str();e.Visible=workbench.Ref.c_str();
    if (!world.GetTransport().Send(request)) return false;
    if (action) {workbench.Await=action;workbench.Deadline=Clock::now()+4s;}
    return true;
}
void ReleaseWorkbench(World& world,bool settled=false)
{
    materialLease.store(0,std::memory_order_release);
    if(workbench.Started&&workbench.Construction)
        if(auto* ui=UI::Get())ui->CloseCraftingMenu();
    if (workbench.Nonce&&!workbench.Interrupted) SendWorkbench(world,0);
    // Keep interrupted native state protected until the exact commit
    // is found in the replica or the last valid ESS is loaded.
    if(workbench.Started&&workbench.Construction&&!settled&&!world.IsLoadingSave()&&
        workbench.Epoch==ScriptedTravelEpoch())
    {
        if(!workbench.Interrupted)Utils::ShowHudMessage("Строительство прервано. Дождитесь сверки или загрузите последнее сохранение.");
        workbench.Interrupted=true;workbench.Closing=true;
        lumberBusy.store(true,std::memory_order_release);exteriorBusy.store(true,std::memory_order_release);
        return;
    }
    workbench={};
}
bool RequestWorkbench(World& world,TESObjectREFR& object,PlayerCharacter& player,uint8_t unk,bool processing)
{
    const bool construction=HomeEstateConstruction::SharedMode()&&
        CampaignAccess::Mode()!=CampaignReplication::Link::Mode::Disabled&&Workbench::Construction(&object);
    if(construction&&(!world.GetTransport().IsOnline()||!world.GetPartyService().IsInParty()||
        CampaignAccess::Mode()!=CampaignReplication::Link::Mode::Ready))
    {
        Utils::ShowHudMessage("Строительство: ожидается связь с кампанией.");return true;
    }
    if (!world.GetTransport().IsOnline()||!world.GetPartyService().IsInParty()||
        (!construction&&!Workbench::OrdinaryRoute(&object))) return false;
    if (workbench.Nonce) return true; // one pending or active native use per player
    if(construction&&(!LumberReady()||!exterior.Ready||!ExteriorSettled()))
    {Utils::ShowHudMessage("Общий запас брёвен ещё обновляется.");return true;}
    if (!WorkbenchContext(world,player,object,construction)||!NativeStanding(world,player)) return true;
    const auto root=NativeFormKey(player.GetParentCellEx()->formID),ref=NativeFormKey(object.formID);
    if (!root||!ref) return construction; // never bypass the group lease for recognized construction
    if (!++workbenchNonce) ++workbenchNonce;
    workbench.Nonce=workbenchNonce;workbench.Form=object.formID;
    workbench.Cell=player.GetParentCellEx()->formID;workbench.Root=root->Encode();workbench.Ref=ref->Encode();
    workbench.Unk=unk;workbench.DefaultProcessing=processing;workbench.Construction=construction;
    if (!SendWorkbench(world,1))
    {
        workbench={};Utils::ShowHudMessage("Не удалось проверить занятость станка.");
    }
    return true;
}
bool WorkbenchCurrent(World& world,PlayerCharacter* player,TESObjectREFR* object) noexcept
{
    return player&&object&&player->GetParentCellEx()&&
        player->GetParentCellEx()->formID==workbench.Cell&&WorkbenchContext(world,*player,*object,workbench.Construction);
}
bool ObservedWorkbenchUse(PlayerCharacter& player,TESObjectREFR& object)
{
    // Keep the reservation through the native crafting menu and furniture
    // entry/exit. NPC occupancy is intentionally not an admission criterion.
    static const BSFixedString crafting("Crafting Menu");
    if (auto* ui=UI::Get();ui&&ui->GetMenuOpen(crafting)) return true;
    if (!player.currentProcess||!player.currentProcess->middleProcess||
        !player.currentProcess->middleProcess->occupiedFurniture) return false;
    const auto handle=player.currentProcess->middleProcess->occupiedFurniture.handle.iBits;
    return ((player.actorState.flags1>>14)&15u)!=0&&TESObjectREFR::GetByHandle(handle)==&object;
}
bool ClosingWorkbenchHere(World& world,PlayerCharacter* player)
{
    return workbench.Construction&&workbench.Closing&&player&&
        player->GetParentCellEx()&&player->GetParentCellEx()->formID==workbench.Cell&&
        world.GetTransport().IsOnline()&&world.GetPartyService().IsInParty()&&
        !world.IsLoadingSave()&&CampaignAccess::GameReady();
}
void WorkbenchReply(World& world,const PartyHome& e)
{
    if (workbench.Interrupted||!workbench.Nonce||!workbench.Await||e.AccessGuest!=workbench.Nonce||
        e.AccessRevision!=workbench.Await||e.Owner!=world.GetTransport().GetLocalPlayerId()||
        e.House!=(workbench.Construction?HomeSeatLeases::ConstructionFlag:0)||
        std::string_view(e.Root.data(),e.Root.size())!=workbench.Root||
        std::string_view(e.Visible.data(),e.Visible.size())!=workbench.Ref||e.AccessRight>(workbench.Construction?2u:1u)||
        Clock::now()>=workbench.Deadline) return;
    const auto action=workbench.Await;workbench.Await=0;
    if(e.AccessRight!=1)
    {
        if (!workbench.Started)
        {
            const bool construction=workbench.Construction;
            workbench={};
            if(construction&&e.AccessRight==2)Utils::ShowHudMessage("Общий запас брёвен ещё обновляется.");
            else if(construction)Utils::ShowHudMessage("Другой игрок занимается строительством");
            else Utils::ShowHudMessage("Станок пока занят");
        }
        else if(workbench.Construction)
        {
            ReleaseWorkbench(world);
            Utils::ShowHudMessage("Связь со строительством потеряна.");
        }
        else
        {
            workbench.Next=Clock::now()+5s;
            if (!workbench.Warned)
            {workbench.Warned=true;Utils::ShowHudMessage("Связь с бронью станка потеряна. Завершите работу.");}
        }
        return;
    }
    auto* player=PlayerCharacter::Get();
    auto* object=Cast<TESObjectREFR>(TESForm::GetById(workbench.Form));
    if(!ClosingWorkbenchHere(world,player)&&!WorkbenchCurrent(world,player,object)){ReleaseWorkbench(world);return;}
    const auto now=Clock::now();
    workbench.Expires=now+25s;workbench.Next=now+5s;
    if (action==2) return;
    if(workbench.Construction&&(e.SnapshotDigest>UINT32_MAX||
        !LumberGrant(static_cast<uint32_t>(e.SnapshotDigest),e.SnapshotPart)))
    {
        ReleaseWorkbench(world);Utils::ShowHudMessage("Общий запас брёвен ещё обновляется.");return;
    }
    if (!NativeStanding(world,*player)) {ReleaseWorkbench(world);return;}
    if(workbench.Construction)
    {
        const auto cursor=PersonalMaterialCursor();
        if(!cursor||!Workbench::MaterialObserverReady())
        {
            ReleaseWorkbench(world);
            Utils::ShowHudMessage("Строительство: недоступен учёт личных материалов.");
            return;
        }
        workbench.MaterialCursor=*cursor;
    }
    // Use the original activation arguments. Activate bypasses HookActivate,
    // so publish the same ordinary STR event after successful native activation.
    workbench.Started=true;workbench.Use.Grace=now+10s;
    workbench.Epoch=ScriptedTravelEpoch();workbench.BaseRevision=static_cast<uint32_t>(e.SnapshotDigest);workbench.Changed=now;
    if(workbench.Construction)
    {
        lumberBusy.store(true,std::memory_order_release);
        materialThread.store(GetCurrentThreadId(),std::memory_order_relaxed);
        materialLease.store(workbench.Nonce,std::memory_order_release);
    }
    if (!object->Activate(player,workbench.Unk,nullptr,1,workbench.DefaultProcessing))
    {ReleaseWorkbench(world,true);return;}
    world.GetRunner().Trigger(ActivateEvent(object,player,nullptr,1,workbench.DefaultProcessing,
        workbench.Unk,TESObjectREFR::kNone));
}
void UpdateWorkbench(World& world)
{
    if (!workbench.Nonce) return;
    if(workbench.Committed){ReleaseWorkbench(world,true);return;}
    if(workbench.Interrupted)return;
    if(workbench.Construction&&workbench.Started&&(exterior.Conflict||LumberFailed()))
    {ReleaseWorkbench(world);return;}
    auto* player=PlayerCharacter::Get();
    auto* object=Cast<TESObjectREFR>(TESForm::GetById(workbench.Form));
    const auto now=Clock::now();
    if(workbench.Construction&&workbench.Started&&player&&object&&
        !workbench.Use.Keep(ObservedWorkbenchUse(*player,*object),now)&&!workbench.Closing)
    {workbench.Closing=true;workbench.Changed=now;}
    // After leaving the menu the player may walk away within this CELL.
    // The existing group lease still covers the pending receipt.
    if(!ClosingWorkbenchHere(world,player)&&!WorkbenchCurrent(world,player,object)){ReleaseWorkbench(world);return;}
    if (!workbench.Started)
    {
        if (now>=workbench.Deadline)
        {ReleaseWorkbench(world);Utils::ShowHudMessage("Не удалось проверить занятость станка.");}
        return;
    }
    if(!workbench.Construction&&!workbench.Use.Keep(ObservedWorkbenchUse(*player,*object),now))
    {ReleaseWorkbench(world);return;}
    if(workbench.Construction&&workbench.Closing&&object&&ObservedWorkbenchUse(*player,*object))
        if(auto* ui=UI::Get())ui->CloseCraftingMenu();
    if (workbench.Await&&now>=workbench.Deadline) workbench.Await=0;
    if(workbench.Construction&&now>=workbench.Expires)
    {ReleaseWorkbench(world);Utils::ShowHudMessage("Связь со строительством потеряна.");return;}
    if (now>=workbench.Expires&&!workbench.Warned)
    {workbench.Warned=true;Utils::ShowHudMessage("Связь с бронью станка потеряна. Завершите работу.");}
    if (!workbench.Await&&now>=workbench.Next)
    {workbench.Next=now+5s;SendWorkbench(world,2);}
}

}

namespace HomeInstance
{
bool Tagged(uint32_t mod) noexcept
{
    return HomeRegistry::Scoped(mod) || HomeRegistry::Pending(mod) || (mod&0xFFFF0000u)==0xFFFE0000u;
}

bool Foreign(uint32_t mod) noexcept
{
    return Tagged(mod) && uint32_t(activeHomeRoute.load()>>32)!=mod;
}

bool Encode(uint32_t local,uint32_t& mod,uint32_t& base) noexcept
{
    const auto route=activeHomeRoute.load();
    if (!route || local!=uint32_t(route)) return false;
    mod=uint32_t(route>>32);
    base=local;
    return true;
}

uint32_t Decode(uint32_t mod,uint32_t base) noexcept
{
    const auto route=activeHomeRoute.load();
    return route && mod==uint32_t(route>>32) && base==uint32_t(route)?base:0;
}

bool PrivateCell(uint32_t local) noexcept {return ProjectionForm(local);}
}
namespace
{
namespace City=HomeCityPurchase;
struct CityPending
{
    uint64_t Campaign{},Character{},Epoch{};
    uint32_t Cell{},Info{},Target{},Cost{},Expected{},Paid{};
    bool Started{},Replay{},Waive{},Warned{};
    Clock::time_point Deadline{},Next{};
    int64_t GoldBefore{};
    bool NativeTif{};
    int64_t LogsBefore{-1};
    bool PlotDone{};
};
CityPending cityPending;
std::set<uint32_t> cityAttempted;
uint64_t cityEpoch{};
Clock::time_point cityPoll{};
std::atomic_uint64_t cityActiveEpoch{};
std::atomic_uint32_t cityWaive{};
void ClearCityPending()
{
    cityWaive.store(0,std::memory_order_release);
    cityActiveEpoch.store(0,std::memory_order_release);
    cityPending={};
}
void RefreshCityEpoch()
{
    const auto epoch=ScriptedTravelEpoch();
    if(cityEpoch!=epoch){ClearCityPending();cityAttempted.clear();cityEpoch=epoch;cityPoll={};}
}
uint32_t CityPrice(const City::House& house)
{
    if(house.EstateQuest)return CityHomeClient::PlotPrice(house.Cell);
    if(house.StewardRoom)return CityHomeClient::StewardPrice(house.Cell);
    const auto* form=TESForm::GetById(house.Price);
    if(!form||static_cast<unsigned>(form->formType)!=9)return 0;
    const auto value=static_cast<const TESGlobal*>(form)->f;
    if(!std::isfinite(value)||value<1.f||double(value)>INT32_MAX)return 0;
    return static_cast<uint32_t>(value);
}
int64_t CityGold()
{
    auto* p=PlayerCharacter::Get();auto* gold=TESForm::GetById(City::Gold);
    return p&&gold?p->GetItemCountInInventory(gold):0;
}
int64_t CityLogs()
{
    auto* player=PlayerCharacter::Get();
    auto* logs=TESForm::GetById(CatalogForm({"hearthfires.esm",City::Logs}));
    return player&&logs?player->GetItemCountInInventory(logs):-1;
}
// The native count is the recipe-facing projection. Sample actual changes,
// not inventory events (COBJ consumption can bypass those events).
struct LumberTrack
{
    uint64_t Epoch{},Campaign{},Character{},DebitLease{};
    uint32_t Revision{},Balance{};
    int64_t Last{},Unsent{};
    std::optional<HomeLumber::Change> Pending;
    Clock::time_point Next{};
    bool Armed{},Conflict{};
};
LumberTrack lumber;
bool LumberSettled()
{return !lumber.Conflict&&!lumber.Pending&&!lumber.Unsent&&(!lumber.Armed||CityLogs()==lumber.Last);}
bool LumberFailed(){return lumber.Conflict;}
bool LumberReady()
{
    return lumber.Epoch==ScriptedTravelEpoch()&&lumber.Armed&&!cityPending.Cell&&LumberSettled()&&
        lumber.Last==lumber.Balance&&exterior.Ready&&ExteriorSettled()&&
        exterior.Epoch==lumber.Epoch&&exterior.Campaign==lumber.Campaign&&
        exterior.Character==lumber.Character&&exterior.Revision==lumber.Revision;
}
uint32_t LumberRevision(){return lumber.Revision;}
bool LumberGrant(uint32_t revision,uint32_t count)
{return LumberReady()&&lumber.Revision==revision&&lumber.Balance==count;}
bool ProjectLumber(uint32_t count)
{
    auto* player=PlayerCharacter::Get();
    auto* item=Cast<TESBoundObject>(TESForm::GetById(CatalogForm({"hearthfires.esm",City::Logs})));
    const auto old=CityLogs();
    if(!player||!item||old<0||old>INT32_MAX)return false;
    if(old==count)return true;
    ScopedInventoryOverride suppress;
    const auto delta=int64_t(count)-old;
    if(delta>0)player->AddObjectToContainer(item,nullptr,static_cast<int32_t>(delta),nullptr);
    else player->RemoveItem(item,static_cast<int32_t>(-delta),ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
    // Refresh on both directions: the native removal event is not guaranteed.
    return CityLogs()==count&&Workbench::RefreshLumberCount();
}
void LumberConflict()
{
    if(!lumber.Conflict)Utils::ShowHudMessage("Не удалось сверить общий запас брёвен. Загрузите последнее сохранение.");
    lumber.Conflict=true;lumberBusy.store(true,std::memory_order_release);
}
bool LocalPlotsMatch(const HomeLumber::State& stock,uint64_t campaign)
{
    unsigned count=0;
    for(const auto& plot:City::Plots)
    {
        const auto state=CampaignAccess::CityHome(campaign,plot.Cell);
        if(!state)return false;
        const auto local=CityHomeClient::ReadNative(plot.Cell);
        if(state->Status==City::Phase::Purchased)
        {if(local!=CityHomeClient::Local::Owned)return false;++count;}
        else if(local==CityHomeClient::Local::Owned||local==CityHomeClient::Local::Partial)return false;
    }
    return count==stock.Plots;
}
// Append-only GLOB in SkyrimCoopTrade.esp, local to the loaded ESS.
// Unlike the replica head, this is advanced only after actual payment.
TESGlobal* PersonalMaterialGlobal()
{
    auto* mods=ModManager::Get();
    auto* mod=mods?mods->GetByName("SkyrimCoopTrade.esp"):nullptr;
    auto* form=mod&&mod->IsLoaded()?TESForm::GetById(mod->GetFormId(0x835)):nullptr;
    return form&&static_cast<unsigned>(form->formType)==9?static_cast<TESGlobal*>(form):nullptr;
}
std::optional<uint32_t> PersonalMaterialCursor()
{
    const auto* field=PersonalMaterialGlobal();
    if(!field||!std::isfinite(field->f)||field->f<0||
        field->f>HomeLumber::MaxPersonalCursor||std::floor(field->f)!=field->f)return {};
    return static_cast<uint32_t>(field->f);
}
bool WritePersonalMaterialCursor(World& world,uint32_t expected,uint32_t next)
{
    auto* field=PersonalMaterialGlobal();
    const auto cursor=PersonalMaterialCursor();
    const auto* setter=world.ctx().at<PapyrusService>().Get("GlobalVariable","SetValue");
    if(!field||!cursor||*cursor!=expected||next!=expected+1||
        next>HomeLumber::MaxPersonalCursor||!setter)return false;
    PapyrusFunction<void,TESGlobal,float> set(setter);
    set(field,static_cast<float>(next));
    return PersonalMaterialCursor()==std::optional<uint32_t>{next};
}
void UpdateExterior(World& world)
{
    const auto epoch=ScriptedTravelEpoch();
    if(exterior.Epoch!=epoch)
    {if(workbench.Started&&workbench.Construction&&workbench.Epoch!=epoch)ReleaseWorkbench(world,true);
     exterior={};exterior.Epoch=epoch;exteriorBusy.store(false,std::memory_order_release);}
    if(!HomeEstateConstruction::SharedMode()||world.IsLoadingSave()||!CampaignAccess::GameReady()||
        CampaignAccess::Mode()!=CampaignReplication::Link::Mode::Ready)return;
    const auto id=CampaignAccess::LocalIdentity(world);
    if(!id)return;
    if(exterior.Campaign!=id->Save.Campaign||exterior.Character!=id->Save.Character)
    {
        if(workbench.Started&&workbench.Construction){ReleaseWorkbench(world);return;}
        exterior={};exterior.Epoch=epoch;exterior.Campaign=id->Save.Campaign;exterior.Character=id->Save.Character;
        exteriorBusy.store(false,std::memory_order_release);
    }
    const auto stock=CampaignAccess::Lumber(exterior.Campaign);
    if(!stock)return;
    auto conflict=[]{
        if(!exterior.Conflict)Utils::ShowHudMessage("Не удалось подтвердить результат строительства.");
        exterior.Conflict=true;exterior.Ready=false;exteriorBusy.store(true,std::memory_order_release);
    };
    if(exterior.Conflict)return;
    if(workbench.Started&&workbench.Construction)
    {
        exterior.Ready=false;
        if(exterior.Batch)
        {
            if(workbench.MaterialInvalid){conflict();ReleaseWorkbench(world);return;}
            const auto& c=*exterior.Batch;
            const auto digest=HomeSnapshot::Digest(exterior.BatchBytes);
            if(CityLogs()!=lumber.Last||lumber.Unsent!=c.Delta||exterior.Pending!=c.Builds)
            {conflict();ReleaseWorkbench(world);return;}
            if(const auto old=stock->ConstructionReceipts.find(c.Id());old!=stock->ConstructionReceipts.end())
            {
                const auto receipts=stock->PersonalReceipts.find(exterior.Character);
                const auto index=workbench.MaterialCursor;
                if(old->second!=digest||!c.Materials||receipts==stock->PersonalReceipts.end()||
                    index>=receipts->second.size()||receipts->second[index].Id!=c.Id()||
                    !WritePersonalMaterialCursor(world,index,index+1))
                {conflict();ReleaseWorkbench(world);return;}
                // The live builder already paid in the native craft.
                // Only mark the payment in the ESS; never debit again.
                materialLease.store(0,std::memory_order_release);
                exterior.Batch.reset();exterior.BatchBytes.clear();exterior.UploadNext=0;
                exterior.Pending.clear();exterior.InteriorDone.clear();exterior.Confirmed.clear();exterior.Next={};
                lumber.Unsent=0;lumber.DebitLease=0;workbench.Committed=true;
                exteriorBusy.store(false,std::memory_order_release);return;
            }
            if(workbench.Interrupted||!world.GetTransport().IsOnline())return;
            if(Clock::now()<exterior.Next)return;
            const auto count=static_cast<uint32_t>((exterior.BatchBytes.size()+HomeSnapshot::PartBytes-1)/HomeSnapshot::PartBytes);
            for(unsigned n=0;n<8&&exterior.UploadNext<count;++n)
            {
                RequestPartyHome req;auto& e=req.Event;
                e.Campaign=id->Save.Campaign;e.Character=id->Save.Character;e.SaveTag=id->Save.Applied.Tag;
                e.SaveRevision=id->Save.Applied.Revision;e.Profile=id->Profile.c_str();e.Credential=id->Credential.Secret.c_str();
                e.Root=TradeProperties::FormKey{"hearthfires.esm",City::Logs}.Encode().c_str();
                e.AccessOp=HomeLumber::ConstructionOperation;e.AccessGuest=c.Lease;e.AccessRevision=c.Base;
                e.SnapshotDigest=digest;e.SnapshotParts=count;e.SnapshotPart=exterior.UploadNext;
                e.Visible=exterior.BatchBytes.substr(size_t(exterior.UploadNext)*HomeSnapshot::PartBytes,HomeSnapshot::PartBytes).c_str();
                if(!world.GetTransport().Send(req))return;
                ++exterior.UploadNext;
            }
            if(exterior.UploadNext==count){exterior.UploadNext=0;exterior.Next=Clock::now()+1s;}
            return;
        }
        if(workbench.Interrupted)return;
        if(workbench.MaterialInvalid){conflict();ReleaseWorkbench(world);return;}
        for(const auto& c:exterior.Pending)
        {
            if(c.Lease!=workbench.Nonce){conflict();ReleaseWorkbench(world);return;}
            if(exterior.Confirmed.contains(c.Id()))continue;
            if(c.Interior()&&!exterior.InteriorDone.contains(c.Id()))continue;
            // Keep the actual readback even if a later choice replaces it.
            const auto* evidence=&c;
            if(c.LayoutSequence)
                for(const auto& pending:exterior.Pending)
                    if(pending.Plot==c.Plot&&pending.LayoutSequence>evidence->LayoutSequence)evidence=&pending;
            if(c.ToggleSequence)
                for(const auto& pending:exterior.Pending)
                    if(pending.Plot==c.Plot&&pending.Marker==c.Marker&&pending.ToggleSequence>evidence->ToggleSequence)evidence=&pending;
            const auto state=Workbench::ReadExterior(*evidence);
            if(state!=Workbench::ExteriorState::Complete)continue;
            exterior.Confirmed.insert(c.Id());workbench.Changed=Clock::now();
            if(c.Trophy)exterior.TrophyApplied.insert(c.Id());
        }
        if(!workbench.Closing||!world.GetTransport().IsOnline()||
            !lumber.Armed||lumber.Pending||lumber.Conflict||CityLogs()!=lumber.Last)return;
        // Drain already queued native tails after menu exit. The quiet
        // interval is not proof of an unobserved craft or a furniture timer.
        const auto now=Clock::now();
        if(now-workbench.Changed<1s)return;
        if(exterior.Confirmed.size()!=exterior.Pending.size()||
            (exterior.Pending.empty()&&(lumber.Unsent<0||!workbench.Materials.empty()||workbench.LogsSpent))||
            (!exterior.Pending.empty()&&(!workbench.MaterialSeen||
                int64_t(workbench.LogsSpent)!=std::max<int64_t>(0,-lumber.Unsent))))
        {
            if(now-workbench.Changed>=10s){conflict();ReleaseWorkbench(world);}
            return;
        }
        if(exterior.Pending.empty()){workbench.Committed=true;return;}
        if(stock->PersonalCount(exterior.Character)!=workbench.MaterialCursor||
            workbench.MaterialCursor>=HomeLumber::MaxPersonalCursor||
            PersonalMaterialCursor()!=std::optional<uint32_t>{workbench.MaterialCursor})
        {conflict();ReleaseWorkbench(world);return;}
        const auto sequence=lumber.Unsent?stock->Next(exterior.Character):0;
        HomeLumber::Construction c{exterior.Character,workbench.Nonce,workbench.BaseRevision,sequence,
            static_cast<int32_t>(lumber.Unsent),exterior.Pending};
        c.Materials.emplace();
        for(const auto& [_,item]:workbench.Materials)c.Materials->push_back(item);
        if(!c.Valid()||c.Encode().size()>HomeSnapshot::MaxBytes)
        {conflict();ReleaseWorkbench(world);return;}
        exterior.BatchBytes=c.Encode();exterior.Batch=std::move(c);exterior.UploadNext=0;exterior.Next={};
        exteriorBusy.store(true,std::memory_order_release);return;
    }
    if(!exterior.Pending.empty()){conflict();return;}
    if(workbench.Nonce)return;
    exterior.Ready=false;
    // Do not touch the native inventory/VM during the player's own build,
    // a plot purchase, or until original local plot ownership is established.
    if(cityPending.Cell||!LocalPlotsMatch(*stock,exterior.Campaign))return;
    size_t buildIndex=0,stewardIndex=0;
    auto applyStewardBefore=[&]() {
        while(stewardIndex<stock->StewardSteps.size()&&stock->StewardSteps[stewardIndex].first==buildIndex)
        {
            const auto& step=stock->StewardSteps[stewardIndex++].second;
            const auto cursor=CityHomeClient::StewardRevision();
            if(!cursor)return false; // no compatible local PEX
            if(*cursor>stock->StewardSteps.size()){conflict();return false;}
            const auto key=step.Id();
            if(*cursor>=step.Sequence)
            {
                if(exterior.Dispatched==key){exterior.Dispatched.clear();exteriorBusy.store(false,std::memory_order_release);}
                continue;
            }
            if(*cursor+1!=step.Sequence||!exterior.Dispatched.empty())return false;
            // Keep the existing save guard active until the original
            // Papyrus method reaches its final saved cursor assignment.
            exteriorBusy.store(true,std::memory_order_release);
            const auto result=CityHomeClient::DispatchSteward(step);
            if(result==CityHomeClient::TifDispatch::Unavailable)
                exteriorBusy.store(false,std::memory_order_release);
            else
            {
                exterior.Dispatched=key;
                if(result==CityHomeClient::TifDispatch::Rejected)conflict();
            }
            return false;
        }
        return true;
    };
    for(const auto& c:stock->ExteriorBuilds)
    {
        if(!applyStewardBefore())return;
        ++buildIndex;
        using E=Workbench::ExteriorState;
        // Addition layout choices are replaceable previews. Preserve
        // the journal order, but don't recreate superseded choices.
        if(c.LayoutSequence&&exterior.Dispatched!=c.Id())
        {
            const auto* latest=stock->LatestLayout(c.Plot);
            if(latest&&latest->LayoutSequence!=c.LayoutSequence)continue;
        }
        if(c.ToggleSequence&&exterior.Dispatched!=c.Id())
        {
            const auto* latest=stock->LatestToggle(c.Plot,c.Marker);
            if(latest&&latest->ToggleSequence!=c.ToggleSequence)continue;
        }
        // The native remodel intentionally disables old room-1A furniture.
        // Never replay it after the corresponding remodel was applied.
        if(c.Room==1&&c.Variant==1)
            if(const auto* remodel=stock->RemodelFor(c.Plot))
            {
                const auto remodeled=Workbench::ReadExterior(*remodel);
                if(remodeled==E::Complete||
                    (remodeled==E::NeedsToken&&exterior.Dispatched==remodel->Id()&&
                     exterior.StructureDone==remodel->Id()))continue;
            }
        if(c.Interior()&&exterior.Dispatched==c.Id()&&exterior.StructureDone==c.Id()&&
            !Workbench::FinishInteriorContext(c))return;
        const auto state=Workbench::ReadExterior(c);
        if(c.Trophy&&state==E::Deferred)
        {
            if(exterior.Dispatched!=c.Id()&&exterior.TrophyApplied.contains(c.Id()))continue;
            return;
        }
        if(state==E::Complete)
        {
            if(exterior.Dispatched==c.Id())
            {
                if((c.Structure||c.Interior()||c.Remodel||c.Trophy)&&exterior.StructureDone!=c.Id())return;
                exterior.Dispatched.clear();exterior.StructureDone.clear();exterior.InteriorSeen.clear();
                exteriorBusy.store(false,std::memory_order_release);
            }
            if(c.Trophy)exterior.TrophyApplied.insert(c.Id());
            continue;
        }
        if(state==E::Unknown||state==E::Deferred)return;
        if(state==E::NeedsToken)
        {
            exteriorBusy.store(true,std::memory_order_release);
            // Do not create the structural token while original room
            // effects are still running, or infer success from an old marker.
            if((c.Structure||c.Interior()||c.Remodel||c.Trophy)&&exterior.StructureDone!=c.Id())
            {
                // Reciprocal bench choices have no room-start/finish
                // effects: a matching native ref permits token repair.
                // If replay is in flight, still wait for its master tail.
                if(!c.ToggleSequence||!exterior.Dispatched.empty())
                {
                    if(exterior.Dispatched!=c.Id())conflict();
                    return;
                }
            }
            if(Workbench::RestoreExteriorToken(c))
            {exterior.Dispatched.clear();exterior.StructureDone.clear();exterior.InteriorSeen.clear();exteriorBusy.store(false,std::memory_order_release);}
            return;
        }
        if(!exterior.Dispatched.empty())return; // do not re-dispatch accepted async VM call
        exteriorBusy.store(true,std::memory_order_release);
        if(Workbench::DispatchExterior(c))exterior.Dispatched=c.Id();
        else exteriorBusy.store(false,std::memory_order_release);
        return;
    }
    if(!applyStewardBefore())return;
    // Restore the shared buildings independently of personal payment.
    // Only the recorded builder owes the missing payment on an older ESS.
    const auto cursor=PersonalMaterialCursor();
    const auto personalCount=stock->PersonalCount(exterior.Character);
    if(!cursor)
    {
        if(exterior.MaterialWaiting!=UINT32_MAX)
        {
            exterior.MaterialWaiting=UINT32_MAX;
            Utils::ShowHudMessage("Строительство: требуется актуальный SkyrimCoopTrade.esp.");
        }
        return;
    }
    if(*cursor>personalCount){conflict();return;}
    if(*cursor<personalCount)
    {
        const auto& receipt=stock->PersonalReceipts.at(exterior.Character)[*cursor];
        exteriorBusy.store(true,std::memory_order_release);
        const auto result=Workbench::RecoverMaterials(receipt.Items);
        if(result==Workbench::MaterialRecovery::Waiting)
        {
            exteriorBusy.store(false,std::memory_order_release);
            if(exterior.MaterialWaiting!=*cursor+1)
            {
                exterior.MaterialWaiting=*cursor+1;
                Utils::ShowHudMessage("Не хватает личных материалов для сверки строительства. Новая стройка пока недоступна.");
            }
            return;
        }
        if(result!=Workbench::MaterialRecovery::Applied||
            !WritePersonalMaterialCursor(world,*cursor,*cursor+1))
        {conflict();return;}
        exterior.MaterialWaiting=0;
        exteriorBusy.store(false,std::memory_order_release);
        return;
    }
    exterior.Revision=stock->Revision;
    exterior.Ready=true;exteriorBusy.store(false,std::memory_order_release);
}
void UpdateLumber(World& world)
{
    const auto epoch=ScriptedTravelEpoch();
    if(lumber.Epoch!=epoch)
    {lumber={};lumber.Epoch=epoch;lumberBusy.store(false,std::memory_order_release);}
    if(!HomeEstateConstruction::SharedMode()||world.IsLoadingSave()||
        !CampaignAccess::GameReady()||CampaignAccess::Mode()!=CampaignReplication::Link::Mode::Ready)return;
    const bool building=workbench.Started&&workbench.Construction;
    // Keep sampling through native menu exit and temporary network loss.
    const auto id=CampaignAccess::LocalIdentity(world);
    if(!id)return;
    if(lumber.Campaign!=id->Save.Campaign||lumber.Character!=id->Save.Character)
    {
        if(building){LumberConflict();return;}
        lumber={};lumber.Epoch=epoch;lumber.Campaign=id->Save.Campaign;lumber.Character=id->Save.Character;
    }
    const auto stock=CampaignAccess::Lumber(lumber.Campaign);
    if(!stock)return;
    const auto actual=CityLogs();
    if(actual<0||actual>INT32_MAX)return;
    // Starter grants (including native replay) are accounted by the plot
    // purchase record, never inferred as a fresh acquisition on either PC.
    if(cityPending.Cell&&City::Find(cityPending.Cell)->EstateQuest)
    {
        if(lumber.Pending||lumber.Unsent||building){LumberConflict();return;}
        lumber.Armed=false;return;
    }
    if(lumber.Conflict||workbench.Interrupted||workbench.Committed)return;
    if(lumber.Armed&&actual!=lumber.Last)
    {
        const auto delta=actual-lumber.Last;
        if(delta<0)
        {
            if(!building||!workbench.Nonce||
                (lumber.DebitLease&&lumber.DebitLease!=workbench.Nonce))
            {LumberConflict();return;}
            lumber.DebitLease=workbench.Nonce;
        }
        lumber.Unsent+=delta;lumber.Last=actual;
        if(building)workbench.Changed=Clock::now();
        if(lumber.Unsent>INT32_MAX||lumber.Unsent< -INT32_MAX){LumberConflict();return;}
    }
    if(lumber.Pending)
    {
        if(stock->Has(*lumber.Pending))lumber.Pending.reset();
        else if(stock->Next(lumber.Character)!=lumber.Pending->Sequence)
        {LumberConflict();return;}
    }
    // Native workbench spends and effects are committed together after exit.
    if(building){lumberBusy.store(true,std::memory_order_release);return;}
    if(!lumber.Pending&&lumber.Unsent)
    {
        const auto sequence=stock->Next(lumber.Character);
        if(!sequence){LumberConflict();return;}
        const auto delta=static_cast<int32_t>(lumber.Unsent);
        if(delta<0){LumberConflict();return;}
        lumber.Pending=HomeLumber::Change{lumber.Character,sequence,delta,delta<0?lumber.DebitLease:0};
        lumber.Unsent=0;lumber.DebitLease=0;lumber.Next={};
    }
    lumberBusy.store(building||lumber.Pending.has_value()||lumber.Unsent!=0,std::memory_order_release);
    if(lumber.Pending)
    {
        if(!world.GetTransport().IsOnline()||!world.GetPartyService().IsInParty())return;
        if(lumber.Pending->Delta<0&&(!building||lumber.Pending->Lease!=workbench.Nonce))
        {LumberConflict();return;}
        const auto now=Clock::now();
        if(now<lumber.Next)return;
        lumber.Next=now+1s;
        RequestPartyHome req;auto& e=req.Event;
        e.Campaign=id->Save.Campaign;e.Character=id->Save.Character;e.SaveTag=id->Save.Applied.Tag;
        e.SaveRevision=id->Save.Applied.Revision;e.Profile=id->Profile.c_str();e.Credential=id->Credential.Secret.c_str();
        e.Root=TradeProperties::FormKey{"hearthfires.esm",City::Logs}.Encode().c_str();
        e.AccessOp=HomeLumber::Operation;e.Visible=lumber.Pending->Encode().c_str();
        world.GetTransport().Send(req);return;
    }
    if(building)return; // don't replace counts under an open crafting menu
    if(!stock->Plots||!world.GetTransport().IsOnline()||!world.GetPartyService().IsInParty()||
        !LocalPlotsMatch(*stock,lumber.Campaign))
    {lumber.Armed=false;return;}
    if(!ProjectLumber(stock->Count)){LumberConflict();return;}
    lumber.Armed=true;lumber.Last=stock->Count;lumber.Balance=stock->Count;lumber.Revision=stock->Revision;
}
bool CityHasKey(const City::House& house)
{
    if(house.EstateQuest)return CityHomeClient::ReadNative(house.Cell)==CityHomeClient::Local::Owned;
    if(house.StewardRoom)return CityHomeClient::ReadNative(house.Parent)==CityHomeClient::Local::Owned;
    const auto* property=City::Find(house.Property());
    auto* p=PlayerCharacter::Get();auto* key=property?TESForm::GetById(property->Key):nullptr;
    return p&&key&&p->GetItemCountInInventory(key)>0;
}
bool CityDebitConfirmed(const CityPending& p,const City::House& house)
{
    if(p.Waive)return p.Paid==0&&CityGold()==p.GoldBefore;
    // Actual scoped debit is preferred. For the verified ordinary TIFs the
    // selected operation + new marker readback + exact native gold delta is
    // also sufficient if the VM did not expose a persistent INFO handle.
    return p.Paid==p.Cost||(house.Parent&&!p.Paid&&p.GoldBefore-CityGold()==p.Cost);
}
bool CityPurchaseEffects(const CityPending& p,const City::House& house)
{
    if(!CityHasKey(house))return false;
    // The native stage event is emitted after its single fragment has run.
    // The +20 on both clients is a local view of ONE journal starter credit,
    // not two contributions. Shared stock mutations are a separate step.
    return !house.EstateQuest||(p.PlotDone&&p.LogsBefore>=0&&CityLogs()==p.LogsBefore+City::InitialPlotLogs);
}
struct ObservedRoomChoice
{
    uint64_t Campaign{},Character{},Epoch{};
    uint32_t Expected{};
    bool Child{};
    Clock::time_point Until{};
};
std::map<uint32_t,ObservedRoomChoice> observedRooms;
std::map<uint32_t,uint32_t> replayedRooms;
uint64_t roomEpoch{},roomCampaign{},roomCharacter{};
void UpdateRoomChoices(World& world,const CampaignAccess::Identity& id)
{
    const auto epoch=ScriptedTravelEpoch();
    if(epoch!=roomEpoch||roomCampaign!=id.Save.Campaign||roomCharacter!=id.Save.Character)
    {
        replayedRooms.clear();
        roomEpoch=epoch;roomCampaign=id.Save.Campaign;roomCharacter=id.Save.Character;
    }
    for(const auto& room:HomeRoomChoice::Rooms)
    {
        auto state=CampaignAccess::RoomChoice(id.Save.Campaign,room);
        if(!state)continue;
        auto it=observedRooms.find(room.Cell);
        if(it!=observedRooms.end())
        {
            const auto pending=it->second;
            if(pending.Campaign==id.Save.Campaign&&pending.Character==id.Save.Character&&pending.Epoch==epoch&&
                pending.Expected==state->Revision&&Clock::now()<pending.Until)
            {
                if(CityHomeClient::RoomMarkers(room.Cell)!=(pending.Child?1:2))continue;
                if(!state->Revision||state->Child!=pending.Child)
                {
                    RequestPartyHome request;auto& e=request.Event;
                    e.Campaign=id.Save.Campaign;e.Character=id.Save.Character;e.SaveRevision=id.Save.Applied.Revision;
                    e.SaveTag=id.Save.Applied.Tag;e.Profile=id.Profile.c_str();e.Credential=id.Credential.Secret.c_str();
                    e.AccessOp=HomeRoomChoice::Operation;e.House=room.Cell;
                    e.AccessRevision=state->Revision;e.AccessRight=pending.Child?1:0;
                    world.GetTransport().Send(request);
                    continue;
                }
            }
            observedRooms.erase(it);
        }
        if(!state->Revision||replayedRooms[room.Cell]==state->Revision)continue;
        const auto markers=CityHomeClient::RoomMarkers(room.Cell);
        if(!markers||*markers==(state->Child?1:2))continue;
        if(CityHomeClient::ReadNative(room.Cell)!=CityHomeClient::Local::Owned)continue;
        replayedRooms[room.Cell]=state->Revision;
        if(!CityHomeClient::ReplayRoom(room.Cell,state->Child))
            spdlog::warn("STM room replacement dispatch failed for house {:X} revision {}",room.Cell,state->Revision);
    }
}
bool SendCity(World& world,const CampaignAccess::Identity& id,const City::State& state,
    uint32_t cell,uint32_t cost,City::Action action)
{
    RequestPartyHome req;auto& e=req.Event;
    e.Campaign=id.Save.Campaign;e.Character=id.Save.Character;e.SaveTag=id.Save.Applied.Tag;
    e.SaveRevision=id.Save.Applied.Revision;e.Profile=id.Profile.c_str();e.Credential=id.Credential.Secret.c_str();
    e.Root=City::Key(cell).c_str();e.AccessOp=City::Operation;e.AccessRevision=state.Revision;
    e.AccessGuest=cost;e.AccessRight=static_cast<uint32_t>(action);
    return world.GetTransport().Send(req);
}
void UpdateCityHomes(World& world)
{
    RefreshCityEpoch();
    if(!HomeEstateConstruction::SharedMode()||world.IsLoadingSave()||
        !CampaignAccess::GameReady()||!CityHomeClient::NativeReady())return;
    const auto now=Clock::now();
    if(cityPending.Started)
    {
        const auto* house=City::Find(cityPending.Cell);
        const bool finished=house&&CityHomeClient::ReadNative(cityPending.Cell)==CityHomeClient::Local::Owned&&
            CityPurchaseEffects(cityPending,*house)&&CityDebitConfirmed(cityPending,*house);
        // Native execution can finish even if the transport is lost. Never
        // keep the save guard armed merely because a journal ACK is delayed.
        if(finished)
        {
            if(cityPending.NativeTif&&!cityPending.Warned)
            {
                spdlog::info("STM TIF operation {:X}: marker and gold readback confirmed (waived={})",
                    cityPending.Cell,cityPending.Waive);
                cityPending.Warned=true;
            }
            cityWaive.store(0,std::memory_order_release);
            cityActiveEpoch.store(0,std::memory_order_release);
            if(cityPending.Replay){ClearCityPending();return;}
        }
        else if(now>=cityPending.Deadline)
        {
            Utils::ShowHudMessage("Не удалось подтвердить покупку дома. Проверьте сохранение.");
            cityAttempted.insert(cityPending.Cell);ClearCityPending();return;
        }
    }
    if(!world.GetPartyService().IsInParty()||!world.GetTransport().IsOnline())return;
    const auto identity=CampaignAccess::Current(world);
    if(!identity)return;
    if(cityPending.Cell&&(cityPending.Campaign!=identity->Save.Campaign||
        cityPending.Character!=identity->Save.Character)){ClearCityPending();cityAttempted.clear();}
    if(cityPending.Cell)
    {
        auto& p=cityPending;
        if(now<p.Next)return;
        p.Next=now+1s;
        const auto* house=City::Find(p.Cell);
        auto state=CampaignAccess::CityHome(p.Campaign,p.Cell);
        if(!house||!state)return;
        const auto local=CityHomeClient::ReadNative(p.Cell);
        if(p.Started)
        {
            if(local==CityHomeClient::Local::Owned&&CityPurchaseEffects(p,*house))
            {
                const bool validDebit=CityDebitConfirmed(p,*house);
                if(!validDebit)
                {
                    if(now<p.Deadline)return; // inventory receipt can be queued after the native readback
                    spdlog::error("STM city house {:X}: expected debit {}, observed {}",p.Cell,p.Waive?0:p.Cost,p.Paid);
                    Utils::ShowHudMessage("Не удалось подтвердить оплату дома. Проверьте сохранение.");
                    cityAttempted.insert(p.Cell);ClearCityPending();return;
                }
                if(p.Replay||state->Status==City::Phase::Purchased)
                {ClearCityPending();return;}
                if(state->Status==City::Phase::Reserved&&state->Buyer==p.Character&&state->Cost==p.Cost)
                    SendCity(world,*identity,*state,p.Cell,p.Cost,City::Action::Confirm);
                return;
            }
            if(now>=p.Deadline)
            {
                Utils::ShowHudMessage("Покупка дома не завершилась. Не повторяйте её до проверки сохранения.");
                cityAttempted.insert(p.Cell);ClearCityPending();
            }
            return;
        }
        if(state->Status==City::Phase::Purchased||
            (state->Status==City::Phase::Reserved&&state->Buyer!=p.Character))
        {
            Utils::ShowHudMessage(state->Status==City::Phase::Purchased?"Дом уже приобретён группой.":"Дом покупает другой игрок.");
            ClearCityPending();return;
        }
        if(state->Status==City::Phase::Free)
        {
            if(now>=p.Deadline){ClearCityPending();return;}
            SendCity(world,*identity,*state,p.Cell,p.Cost,City::Action::Reserve);return;
        }
        // Reservation is durable and belongs to this character. Recheck
        // native conditions after network latency before invoking the menu.
        if(state->Cost!=p.Cost||local!=CityHomeClient::Local::Unowned||
            CityPrice(*house)!=p.Cost||CityGold()<p.Cost||now>=p.Deadline)
        {SendCity(world,*identity,*state,p.Cell,state->Cost,City::Action::Cancel);ClearCityPending();return;}
        if(house->EstateQuest&&(!LumberSettled()||(workbench.Started&&workbench.Construction)))return;
        if(house->EstateQuest)lumber.Armed=false;
        auto* menu=MenuTopicManager::Get();
        p.Started=true;p.Deadline=now+30s;p.GoldBefore=CityGold();
        if(house->EstateQuest)p.LogsBefore=CityLogs();
        cityActiveEpoch.store(cityEpoch,std::memory_order_release);
        if((house->EstateQuest&&p.LogsBefore<0)||!menu||!menu->ResumeCityHomePurchase(p.Target,p.Info))
        {SendCity(world,*identity,*state,p.Cell,state->Cost,City::Action::Cancel);ClearCityPending();}
        return;
    }
    if(now<cityPoll)return;
    cityPoll=now+1s;
    for(const auto* op:City::All)
    {
        const auto& house=*op;
        if(cityAttempted.contains(house.Cell))continue;
        const auto state=CampaignAccess::CityHome(identity->Save.Campaign,house.Cell);
        if(!state||state->Status==City::Phase::Free)continue;
        const auto local=CityHomeClient::ReadNative(house.Cell);
        if(state->Status==City::Phase::Reserved)
        {
            // Recover a completed native purchase in an authenticated ESS
            // of the reserved buyer, e.g. after a crash before journal ACK.
            if(state->Buyer==identity->Save.Character&&local==CityHomeClient::Local::Owned&&CityHasKey(house))
                SendCity(world,*identity,*state,house.Cell,state->Cost,City::Action::Confirm);
            continue;
        }
        if(local==CityHomeClient::Local::Partial&&state->Status==City::Phase::Purchased&&
            state->Buyer!=identity->Save.Character&&house.OldMarker)
        {
            if(CityHomeClient::FinishGuestDecor(house.Cell))return;
            continue;
        }
        if(local!=CityHomeClient::Local::Unowned)continue;
        if(house.EstateQuest&&(!LumberSettled()||(workbench.Started&&workbench.Construction)))continue;
        if(house.EstateQuest)lumber.Armed=false;
        const bool waive=state->Buyer!=identity->Save.Character;
        // A payer restoring an ESS before acquisition must pay once in
        // that ESS. Do not retry an already-applied or partially paid save.
        if(!waive&&(identity->Save.Applied.Revision>=state->Revision||
            CityPrice(house)!=state->Cost||CityGold()<state->Cost))continue;
        cityPending={identity->Save.Campaign,identity->Save.Character,cityEpoch,
            house.Cell,0,0,state->Cost,state->Revision,0,true,true,waive,false,now+30s,now+1s};
        cityAttempted.insert(house.Cell);
        cityPending.GoldBefore=CityGold();
        if(house.EstateQuest)
        {
            cityPending.LogsBefore=CityLogs();
            if(cityPending.LogsBefore<0){ClearCityPending();return;}
        }
        cityActiveEpoch.store(cityEpoch,std::memory_order_release);
        if(waive)cityWaive.store(house.Cell,std::memory_order_release);
        if(house.Parent)
        {
            // Prefer Skyrim's own paid fragment. The existing scoped native
            // debit guard waives only this replay's exact gold removal.
            // For an older ESS of the payer, the native TIF pays normally.
            const auto outcome=CityHomeClient::TryTif(house.Cell);
            if(outcome==CityHomeClient::TifDispatch::Dispatched)
            {cityPending.NativeTif=true;return;}
            if(outcome==CityHomeClient::TifDispatch::Rejected)
            {
                // A failed/ambiguous dispatch may have scheduled work.
                // Never execute the fallback or charge again after it.
                spdlog::warn("STM TIF operation {:X}: dispatch rejected; no fallback",house.Cell);
                Utils::ShowHudMessage("Не удалось применить улучшение дома. Проверьте сохранение.");
                ClearCityPending();return;
            }
            spdlog::info("STM TIF operation {:X}: unbound before invocation; known-effect fallback",house.Cell);
        }
        if(house.Parent&&!waive)
        {
            // Recover a missing, previously paid non-replaceable decoration
            // in the payer's older ESS; its ordinary gold debit happens once
            // before the exact native marker actions.
            auto* p=PlayerCharacter::Get();
            auto* gold=Cast<TESBoundObject>(TESForm::GetById(City::Gold));
            if(!p||!gold||CityGold()<state->Cost)
            {ClearCityPending();return;}
            p->RemoveItem(gold,static_cast<int32_t>(state->Cost),ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
            if(cityPending.GoldBefore-CityGold()!=state->Cost)
            {ClearCityPending();return;}
            cityPending.Paid=state->Cost;
        }
        if(!CityHomeClient::DispatchNative(house.Cell))
        {
            ClearCityPending();
            spdlog::warn("STM could not dispatch native city home {:X}",house.Cell);
        }
        return; // only one native purchase fragment at a time
    }
}
// Refresh the evidence, not a furniture timer.
Clock::time_point nextStewardPresence{};
void ObserveStewardPresence(World& world)
{
    if(!HomeEstateConstruction::SharedMode()||world.IsLoadingSave()||
        !CampaignAccess::GameReady()||!world.GetTransport().IsOnline()||
        !world.GetPartyService().IsInParty())
    {nextStewardPresence={};return;}
    const auto now=Clock::now();
    if(now<nextStewardPresence)return;
    nextStewardPresence=now+1s;
    const auto id=CampaignAccess::Current(world);
    auto* player=PlayerCharacter::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    const auto key=cell&&cell->IsAttached()?NativeFormKey(cell->formID):std::nullopt;
    if(!id||!key)return;
    const auto plot=CityHomeClient::StewardRevision()?CityHomeClient::StewardLocation():std::nullopt;
    if(player->GetParentCellEx()!=cell||!cell->IsAttached())return;
    RequestPartyHome req;auto& e=req.Event;
    e.Campaign=id->Save.Campaign;e.Character=id->Save.Character;e.SaveTag=id->Save.Applied.Tag;
    e.SaveRevision=id->Save.Applied.Revision;e.Profile=id->Profile.c_str();e.Credential=id->Credential.Secret.c_str();
    e.Root=key->Encode().c_str();e.AccessOp=HomeStewardArrival::Operation;
    e.AccessGuest=plot.value_or(0);e.AccessRight=plot?0:1;e.SnapshotDigest=ScriptedTravelEpoch();
    e.SnapshotParts=1; // both peers must report the patched script as available
    world.GetTransport().Send(req);
}
struct ConstructionTrack
{
    uint64_t Campaign{},Character{},SaveTag{},Binding{};
    uint32_t Revision{};
    std::string Plot,Previous,Pending,Sample;
    Clock::time_point Next{};
    bool Armed{},ConflictWarned{};
};
ConstructionTrack constructionTrack;
void ObserveEstateConstruction(World& world)
{
    auto& track=constructionTrack;
    auto* player=PlayerCharacter::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    if (!player||!cell||!cell->IsAttached()||!cell->worldspace||
        !HomeEstateConstruction::SharedMode()||!CampaignAccess::GameReady()||!world.GetTransport().IsOnline())
    {track={};return;}
    const auto now=Clock::now();
    if (now<track.Next) return;
    track.Next=now+1s;
    const auto id=CampaignAccess::Current(world);
    const auto worldKey=NativeFormKey(cell->worldspace->formID);
    const auto& catalog=HomeEstateCatalog::Host();
    if (!id||!worldKey||!catalog) {track={};return;}
    const HomeEstateCatalog::Estate* estate=nullptr;
    for (const auto& [_,entry]:catalog->Estates)
        if (!entry.Construction.empty()&&entry.ContainsCandidate(worldKey->Encode(),player->position.x,player->position.y))
        {
            if (estate) {track={};return;}
            estate=&entry;
        }
    if (!estate) {track={};return;}
    const auto binding=HomeEstateConstruction::Binding(*estate);
    if (track.Campaign!=id->Save.Campaign||track.Character!=id->Save.Character||
        track.SaveTag!=id->Save.Applied.Tag||track.Plot!=estate->Quest||track.Binding!=binding)
    {
        track={};track.Campaign=id->Save.Campaign;track.Character=id->Save.Character;
        track.SaveTag=id->Save.Applied.Tag;track.Plot=estate->Quest;track.Binding=binding;track.Next=now+1s;
    }
    std::string bits;bits.reserve(estate->Construction.size());
    for (const auto& [source,base]:estate->Construction)
    {
        const auto key=TradeProperties::DecodeForm(source),baseKey=TradeProperties::DecodeForm(base);
        if (!key||!baseKey) {track.Armed=false;return;}
        auto* object=Cast<TESObjectREFR>(TESForm::GetById(CatalogForm(*key)));
        if (!object||object->IsTemporary()||object->IsDeleted()||Cast<Actor>(object)||
            !object->baseForm||object->baseForm->formID!=CatalogForm(*baseKey))
        {track.Armed=false;return;}
        bits+=object->IsDisabled()?'0':'1';
    }
    const auto prior=CampaignAccess::SharedEstateConstruction(track.Campaign,track.Plot);
    if (!prior||(prior->Revision&&(prior->BindingId!=binding||prior->Bits.size()!=bits.size()))) {track.Armed=false;return;}
    const auto conflict=[&]()
    {
        track.Armed=false;track.Pending.clear();track.Sample.clear();
        if (!track.ConflictWarned)
        {
            track.ConflictWarned=true;
            Utils::ShowHudMessage("Строительство отличается от состояния кампании. Требуется согласование.");
        }
    };
    if (!track.Armed)
    {
        // A divergent older/local save must not silently replace server state.
        if (prior->Revision&&prior->Bits!=bits) {conflict();return;}
        track.ConflictWarned=false;
        track.Armed=true;track.Revision=prior->Revision;track.Previous=prior->Bits;
        track.Pending.clear();track.Sample.clear();
    }
    if (prior->Revision!=track.Revision)
    {
        if (prior->Bits==bits)
        {
            track.Revision=prior->Revision;track.Previous=prior->Bits;
            track.Pending.clear();track.Sample.clear();track.ConflictWarned=false;return;
        }
        if (track.Pending.empty()||prior->Revision!=track.Revision+1||prior->Bits!=track.Pending)
        {conflict();return;}
        track.Revision=prior->Revision;track.Previous=prior->Bits;track.Pending.clear();
    }
    if (bits==track.Previous) {track.Sample.clear();return;}
    if (track.Sample!=bits) {track.Sample=bits;return;}
    if (!track.Pending.empty()&&track.Pending!=bits) return;
    RequestPartyHome request;auto& e=request.Event;
    e.Campaign=track.Campaign;e.Character=track.Character;e.SaveTag=id->Save.Applied.Tag;
    e.SaveRevision=id->Save.Applied.Revision;e.Profile=id->Profile.c_str();e.Credential=id->Credential.Secret.c_str();
    e.Root=track.Plot.c_str();e.AccessOp=10;e.AccessRevision=track.Revision;e.SnapshotDigest=binding;
    const auto payload=std::to_string(HomeEstateConstruction::PriorDigest(*prior))+" "+bits;
    e.Visible=payload.c_str();
    if (world.GetTransport().Send(request)) {track.Pending=bits;track.Next=now+3s;}
}
}

void Workbench::ObserveTrophy(uint32_t plot,uint32_t token,uint32_t part,uint32_t base,
    uint32_t marker,uint32_t idle,uint64_t epoch) noexcept
{
    try
    {
        if(epoch!=ScriptedTravelEpoch()||epoch!=exterior.Epoch||!exterior.Character)return;
        if(!token)
        {
            if(exterior.Dispatched.empty())return;
            const auto stock=CampaignAccess::Lumber(exterior.Campaign);
            if(!stock)return;
            for(const auto& c:stock->ExteriorBuilds)
                if(c.Trophy&&c.Id()==exterior.Dispatched&&c.Plot==plot&&c.PartId==part&&
                    c.Marker==base&&c.BuildMarker==marker&&c.IdleMarker==idle)
                {exterior.StructureDone=c.Id();return;}
            return;
        }
        if(!workbench.Started||!workbench.Construction||!workbench.Nonce||
            workbench.Ref!=TradeProperties::FormKey{"hearthfires.esm",base}.Encode())return;
        HomeLumber::Exterior c{exterior.Character,workbench.Nonce,plot,token,0,base};
        c.Trophy=true;c.PartId=part;c.BuildMarker=marker;c.IdleMarker=idle;
        if(!Workbench::DescribeTrophy(c))
        {
            exterior.Conflict=true;exterior.Ready=false;
            Utils::ShowHudMessage("Не удалось подтвердить строительную операцию трофея.");
            return;
        }
        for(const auto& old:exterior.Pending)
            if(old.Id()==c.Id())
            {
                if(old!=c){exterior.Conflict=true;exterior.Ready=false;}
                return;
            }
        exterior.Pending.push_back(c);exterior.Ready=false;workbench.Changed=Clock::now();
        exteriorBusy.store(true,std::memory_order_release);
    }
    catch (...) {exterior.Conflict=true;exterior.Ready=false;}
}
void Workbench::ObserveRemodel(uint32_t plot,uint32_t token,uint32_t part,uint32_t marker,uint64_t epoch) noexcept
{
    try
    {
        if(epoch!=ScriptedTravelEpoch()||epoch!=exterior.Epoch||!exterior.Character)return;
        if(!token)
        {
            if(exterior.Dispatched.empty())return;
            const auto stock=CampaignAccess::Lumber(exterior.Campaign);
            if(!stock)return;
            const auto* c=stock->RemodelFor(plot);
            if(c&&c->Id()==exterior.Dispatched&&c->PartId==part&&c->Marker==marker)
                exterior.StructureDone=c->Id();
            return;
        }
        if(!workbench.Started||!workbench.Construction||!workbench.Nonce)return;
        HomeLumber::Exterior c{exterior.Character,workbench.Nonce,plot,token,0,marker,false,part,0,0,0,0,true};
        if(!Workbench::DescribeRemodel(c))return;
        for(const auto& old:exterior.Pending)if(old.Id()==c.Id())return;
        exterior.Pending.push_back(c);exterior.Ready=false;workbench.Changed=Clock::now();
        exteriorBusy.store(true,std::memory_order_release);
    }
    catch (...) {exterior.Conflict=true;exterior.Ready=false;}
}
void Workbench::ObserveInterior(uint32_t plot,uint32_t token,uint32_t part,uint32_t room,
    uint32_t variant,uint32_t index,uint32_t marker,uint64_t epoch,bool completed) noexcept
{
    try
    {
        if(epoch!=ScriptedTravelEpoch()||epoch!=exterior.Epoch||!exterior.Character)return;
        auto matches=[&](const HomeLumber::Exterior& c)
        {
            return c.Interior()&&c.Plot==plot&&c.PartId==part&&c.Room==room&&
                (!token||c.Token==token)&&(completed||(c.Variant==variant&&c.Index==index&&c.Marker==marker));
        };
        if(!token)
        {
            if(exterior.Dispatched.empty())return;
            const auto stock=CampaignAccess::Lumber(exterior.Campaign);
            if(!stock)return;
            for(const auto& c:stock->ExteriorBuilds)
                if(c.Id()==exterior.Dispatched&&matches(c))
                {
                    if(!completed)exterior.InteriorSeen=c.Id();
                    else if(exterior.InteriorSeen==c.Id())exterior.StructureDone=c.Id();
                    return;
                }
            return;
        }
        if(!workbench.Started||!workbench.Construction||!workbench.Nonce)return;
        if(completed)
        {
            // The variant and marker must come from the actual lower
            // invocation, never from a later ambient workbench selection.
            for(const auto& c:exterior.Pending)
                if(matches(c)){exterior.InteriorDone.insert(c.Id());return;}
            return;
        }
        HomeLumber::Exterior c{exterior.Character,workbench.Nonce,plot,token,index,marker,false,part,0,0,room,variant};
        if(!HomeLumber::Valid(c))return;
        for(const auto& old:exterior.Pending)if(old.Id()==c.Id())return;
        exterior.Pending.push_back(c);exterior.Ready=false;workbench.Changed=Clock::now();
        exteriorBusy.store(true,std::memory_order_release);
    }
    catch (...) {exterior.Conflict=true;exterior.Ready=false;}
}
void Workbench::ObserveStructure(uint32_t plot,uint32_t token,uint32_t part,uint32_t finish,uint32_t start,uint64_t epoch,bool layout) noexcept
{
    try
    {
        if(epoch!=ScriptedTravelEpoch()||epoch!=exterior.Epoch||!exterior.Character)return;
        if(!token)
        {
            if(exterior.Dispatched.empty())return;
            const auto stock=CampaignAccess::Lumber(exterior.Campaign);
            if(!stock)return;
            for(const auto& c:stock->ExteriorBuilds)
                if(c.Structure&&c.Id()==exterior.Dispatched&&c.Plot==plot&&c.PartId==part&&
                    c.Finish==finish&&c.Start==start&&bool(c.LayoutSequence)==layout)
                {exterior.StructureDone=c.Id();return;}
            return;
        }
        if(!workbench.Started||!workbench.Construction||!workbench.Nonce)return;
        HomeLumber::Exterior c{exterior.Character,workbench.Nonce,plot,token,0,0,true,part,finish,start};
        if(layout)
        {
            const auto stock=CampaignAccess::Lumber(exterior.Campaign);
            if(!stock)return;
            c.LayoutSequence=stock->NextLayout(plot);
            if(!c.LayoutSequence)return;
            for(const auto& pending:exterior.Pending)
                if(pending.Plot==plot&&pending.LayoutSequence>=c.LayoutSequence)
                {
                    if(pending.LayoutSequence==UINT32_MAX)return;
                    c.LayoutSequence=pending.LayoutSequence+1;
                }
        }
        if(!Workbench::DescribeStructure(c))return;
        if(c.ToggleSequence)
        {
            const auto stock=CampaignAccess::Lumber(exterior.Campaign);
            if(!stock)return;
            c.ToggleSequence=stock->NextToggle(c.Plot,c.Marker);
            if(!c.ToggleSequence)return;
            for(const auto& pending:exterior.Pending)
                if(pending.Plot==c.Plot&&pending.Marker==c.Marker&&pending.ToggleSequence>=c.ToggleSequence)
                {
                    if(pending.ToggleSequence==UINT32_MAX)return;
                    c.ToggleSequence=pending.ToggleSequence+1;
                }
        }
        for(const auto& old:exterior.Pending)if(old.Id()==c.Id())return;
        exterior.Pending.push_back(c);exterior.Ready=false;workbench.Changed=Clock::now();
        exteriorBusy.store(true,std::memory_order_release);
    }
    catch (...) {exterior.Conflict=true;exterior.Ready=false;}
}
void Workbench::ObserveExterior(uint32_t plot,uint32_t token,uint32_t index,uint32_t marker,uint64_t epoch) noexcept
{
    try
    {
        if(epoch!=ScriptedTravelEpoch()||epoch!=exterior.Epoch||!exterior.Character||
            !workbench.Started||!workbench.Construction||!workbench.Nonce)return;
        HomeLumber::Exterior c{exterior.Character,workbench.Nonce,plot,token,index,marker};
        if(!HomeLumber::Valid(c))return;
        for(const auto& old:exterior.Pending)if(old.Id()==c.Id())return;
        exterior.Pending.push_back(c);exterior.Ready=false;workbench.Changed=Clock::now();
        exteriorBusy.store(true,std::memory_order_release);
    }
    catch (...) {exterior.Conflict=true;exterior.Ready=false;}
}
bool Workbench::LumberBusy() noexcept
{return lumberBusy.load(std::memory_order_acquire)||exteriorBusy.load(std::memory_order_acquire);}
uint64_t Workbench::MaterialObservationLease() noexcept
{
    const auto lease=materialLease.load(std::memory_order_acquire);
    return lease&&materialThread.load(std::memory_order_relaxed)==GetCurrentThreadId()?lease:0;
}
void Workbench::ObserveMaterialActivity(uint64_t lease) noexcept
{
    if(lease&&lease==MaterialObservationLease()&&workbench.Nonce==lease)
    {
        if(exterior.Batch)workbench.MaterialInvalid=true;
        workbench.MaterialSeen=true;workbench.Changed=Clock::now();
    }
}
void Workbench::ObserveMaterialDebit(uint64_t lease,const std::vector<HomeSnapshot::Item>& items,
                                     uint32_t logs,bool valid) noexcept
{
    if(!lease||lease!=MaterialObservationLease()||workbench.Nonce!=lease)return;
    try
    {
        ObserveMaterialActivity(lease);
        if(!valid||exterior.Batch||logs>UINT32_MAX-workbench.LogsSpent||
            !HomeLumber::ValidMaterials(items))
        {workbench.MaterialInvalid=true;return;}
        workbench.LogsSpent+=logs;
        for(const auto& item:items)
        {
            const auto key=std::pair{item.Base.Encode(),item.Variant};
            auto [it,inserted]=workbench.Materials.try_emplace(key,item);
            if(!inserted)
            {
                if(item.Count>INT32_MAX-it->second.Count){workbench.MaterialInvalid=true;return;}
                it->second.Count+=item.Count;
            }
        }
        if(workbench.Materials.size()>4096)workbench.MaterialInvalid=true;
    }
    catch(...){workbench.MaterialInvalid=true;}
}
bool CityHomeClient::Busy() noexcept
{
    return cityActiveEpoch.load(std::memory_order_acquire)==ScriptedTravelEpoch()&&
        cityActiveEpoch.load(std::memory_order_acquire)!=0;
}
bool CityHomeClient::SkipCharge(uint32_t cell) noexcept
{
    const bool skip=cell&&Busy()&&cityWaive.load(std::memory_order_acquire)==cell;
    if(skip)
        if(const auto* op=City::Find(cell);op&&op->Parent)
            spdlog::info("STM TIF operation {:X}: exact native gold debit waived",cell);
    return skip;
}
void CityHomeClient::ObservedDebit(uint32_t cell,uint32_t amount,uint64_t epoch) noexcept
{
    RefreshCityEpoch();
    if(epoch==cityEpoch&&cityPending.Started&&cityPending.Cell==cell&&amount<=UINT32_MAX-cityPending.Paid)
        cityPending.Paid+=amount;
}
void CityHomeClient::ReconcileRooms(World& world)
{
    if(!HomeEstateConstruction::SharedMode()||world.IsLoadingSave()||!world.GetPartyService().IsInParty())return;
    const auto identity=CampaignAccess::Current(world);
    if(identity)UpdateRoomChoices(world,*identity);
}
void CityHomeClient::ObservedRoom(uint32_t cell,bool child,uint64_t epoch)
{
    if(epoch!=ScriptedTravelEpoch()||!HomeEstateConstruction::SharedMode()||!World::Exists())return;
    auto& world=World::Get();
    if(world.IsLoadingSave()||!world.GetTransport().IsOnline()||!world.GetPartyService().IsInParty())return;
    const auto id=CampaignAccess::Current(world);
    const auto* room=HomeRoomChoice::Find(cell);
    if(!id||!room)return;
    const auto state=CampaignAccess::RoomChoice(id->Save.Campaign,*room);
    if(state)observedRooms[cell]={id->Save.Campaign,id->Save.Character,epoch,state->Revision,child,Clock::now()+30s};
}
uint32_t CityHomeClient::RuntimeInfo(uint32_t operation) noexcept
{
    const auto* op=City::Find(operation);
    if(!op||!op->Parent)return 0;
    return op->Hearthfire?CatalogForm({"hearthfires.esm",op->Info}):op->Info;
}
uint32_t CityHomeClient::OperationForInfo(uint32_t info) noexcept
{
    if(const auto* op=City::FromInfo(info))return op->Cell;
    for(const auto& op:City::Furniture)
        if(op.Hearthfire&&CatalogForm({"hearthfires.esm",op.Info})==info&&info)
            return op.Cell;
    return 0;
}
uint32_t CityHomeClient::PlotQuestId(uint32_t operation) noexcept
{
    const auto* plot=City::Find(operation);
    return plot&&plot->EstateQuest?CatalogForm({"hearthfires.esm",plot->EstateQuest}):0;
}
bool CityHomeClient::ManagedPlotQuest(uint32_t quest) noexcept
{
    if(!quest||!HomeEstateConstruction::SharedMode()||CampaignAccess::Mode()==CampaignReplication::Link::Mode::Disabled)return false;
    for(const auto& plot:City::Plots)if(PlotQuestId(plot.Cell)==quest)return true;
    return false;
}
namespace
{
std::optional<uint32_t> StewardDialogueRoom(uint32_t quest,uint32_t info)
{
    if(!quest||quest!=CatalogForm({"hearthfires.esm",City::StewardMaster})||!info)return {};
    const auto local=info&0xFFFFFFu;
    return CatalogForm({"hearthfires.esm",local})==info?City::StewardRoomForInfo(local):std::nullopt;
}
}
uint32_t CityHomeClient::OperationForDialogue(uint32_t quest,uint32_t info,uint32_t target) noexcept
{
    if(const auto room=StewardDialogueRoom(quest,info))return StewardOperation(target,*room);
    if(quest==City::Quest)return OperationForInfo(info);
    for(const auto& plot:City::Plots)
        if(quest&&quest==PlotQuestId(plot.Cell))
        {
            const auto local=info&0xFFFFFFu;
            if(info&&City::PlotPurchaseInfo(local)&&CatalogForm({"hearthfires.esm",local})==info)return plot.Cell;
        }
    return 0;
}
void CityHomeClient::PlotStageDone(uint32_t quest,uint16_t stage,uint64_t epoch) noexcept
{
    if(stage==City::PlotPurchaseStage&&epoch==cityEpoch&&epoch==ScriptedTravelEpoch()&&
        cityPending.Started&&PlotQuestId(cityPending.Cell)==quest&&quest)
        cityPending.PlotDone=true;
}
bool CityHomeClient::DeferPurchase(uint32_t quest,uint32_t info,uint32_t target) noexcept
{
    try
    {
        if(!HomeEstateConstruction::SharedMode())return false;
        if(CampaignAccess::Mode()==CampaignReplication::Link::Mode::Disabled)return false;
        const auto* house=City::Find(OperationForDialogue(quest,info,target));
        if(!house)
        {
            if(!StewardDialogueRoom(quest,info))return false;
            Utils::ShowHudMessage("Не удалось определить помещение и управителя.");
            return true;
        }
        auto& world=World::Get();RefreshCityEpoch();
        auto identity=CampaignAccess::Current(world);
        if(!identity||!world.GetPartyService().IsInParty()||!NativeReady()||world.IsLoadingSave())
        {Utils::ShowHudMessage("Покупка общего дома пока недоступна.");return true;}
        if(house->StewardRoom&&(!StewardRevision()||exteriorBusy.load(std::memory_order_acquire)))
        {Utils::ShowHudMessage("Общее обустройство пока недоступно.");return true;}
        if(house->EstateQuest&&(!LumberSettled()||(workbench.Started&&workbench.Construction)))
        {Utils::ShowHudMessage("Дождитесь обновления общего запаса брёвен.");return true;}
        if(cityPending.Cell||cityAttempted.contains(house->Cell))
        {Utils::ShowHudMessage("Дождитесь завершения покупки дома.");return true;}
        const auto state=CampaignAccess::CityHome(identity->Save.Campaign,house->Cell);
        if(house->Parent)
        {
            const auto property=CampaignAccess::CityHome(identity->Save.Campaign,house->Parent);
            if(!property||property->Status!=City::Phase::Purchased||!CityHasKey(*house))
            {Utils::ShowHudMessage("Сначала завершите общую покупку дома.");return true;}
        }
        const auto cost=CityPrice(*house);
        if(!state||!cost||ReadNative(house->Cell)!=Local::Unowned||CityGold()<cost)
        {Utils::ShowHudMessage("Покупка дома недоступна.");return true;}
        if(state->Status==City::Phase::Purchased||
            (state->Status==City::Phase::Reserved&&state->Buyer!=identity->Save.Character))
        {Utils::ShowHudMessage("Дом уже приобретён или покупается группой.");return true;}
        if(state->Status==City::Phase::Reserved&&state->Cost!=cost)
        {Utils::ShowHudMessage("Цена дома изменилась. Требуется сверка покупки.");return true;}
        const auto now=Clock::now();
        cityPending={identity->Save.Campaign,identity->Save.Character,cityEpoch,
            house->Cell,info,target,cost,state->Revision,0,false,false,false,false,now+20s,now};
        if(state->Status==City::Phase::Free)SendCity(world,*identity,*state,house->Cell,cost,City::Action::Reserve);
        return true;
    }
    catch (...) {return true;}
}

bool Workbench::IsStandard(const TESObjectREFR* object) noexcept
{
    if (!object||!object->baseForm||static_cast<uint32_t>(object->baseForm->formType)!=40) return false;
    // CommonLibSSE-NG TESFurniture.h: WorkBenchData at E0, benchType at 0.
    // https://ng.commonlib.dev/TESFurniture_8h_source.html
    uint8_t type{};
    std::memcpy(&type,reinterpret_cast<const unsigned char*>(object->baseForm)+0xE0,sizeof(type));
    return HomeSeatLeases::IsWorkbenchType(type);
}
bool Workbench::OrdinaryRoute(const TESObjectREFR* object) noexcept
{
    if (!IsStandard(object)||object->IsTemporary()||object->IsDeleted()||object->IsDisabled()) return false;
    auto* cell=const_cast<TESObjectREFR*>(object)->GetParentCellEx();
    return cell&&!HomeInstance::ProjectionForm(cell->formID)&&!HomeInstance::PrivateCell(cell->formID)&&
        (HomeEstateConstruction::SharedMode()||!HomeInstance::ManagedCell(cell->formID));
}
bool Workbench::Owns(const TESObjectREFR* object) noexcept
{return object&&workbench.Started&&workbench.Form==object->formID;}
bool Workbench::Defer(TESObjectREFR* object,uint8_t unk,bool processing) noexcept
{
    try
    {
        if (!World::Exists()||!object) return false;
        auto* player=PlayerCharacter::Get();
        return player&&RequestWorkbench(World::Get(),*object,*player,unk,processing);
    }
    catch (...) {return true;}
}

void OverlayService::ClearHomes() noexcept
{
    ReleaseWorkbench(m_world);
    constructionTrack={};
    HomePlacementClient::Clear();
    activeHomeRoute.store(0);
}

void OverlayService::OnHome(const NotifyPartyHome& msg) noexcept
{
    const auto& e=msg.Event;
    if (e.AccessOp!=HomeSeatLeases::WorkbenchOperation) return;
    try {WorkbenchReply(m_world,e);} catch (...) {ReleaseWorkbench(m_world);}
}

void OverlayService::UpdateHomes() noexcept
{
    try {UpdateExterior(m_world);} catch (...) {exterior.Conflict=true;exterior.Ready=false;}
    try {UpdateLumber(m_world);} catch (...) {LumberConflict();}
    try {UpdateWorkbench(m_world);} catch (...) {ReleaseWorkbench(m_world);}
    try {UpdateCityHomes(m_world);} catch (...) {spdlog::warn("STM city house update failed");}
    try {ObserveEstateConstruction(m_world);} catch (...) {constructionTrack={};}
    try {ObserveStewardPresence(m_world);} catch (...) {nextStewardPresence={};}
}

void HomeInstance::ResetAfterLoad() noexcept
{
    if (World::Exists()) ReleaseWorkbench(World::Get(),true); else workbench={};
    constructionTrack={};
    activeHomeRoute.store(0);
}

bool HomeInstance::ProjectionForm(uint32_t form) noexcept
{
    auto* mods=ModManager::Get();
    auto* plugin=mods?mods->GetByName("SkyrimCoopHomeInstances.esp"):nullptr;
    return form && plugin && plugin->IsLoaded() && !plugin->IsLite() &&
        plugin->GetFormId(form&0xFFFFFFu)==form;
}
bool HomeInstance::ManagedCell(uint32_t local) noexcept
{
    try
    {
        if (ProjectionForm(local)) return true;
        if (CampaignAccess::Mode()==CampaignReplication::Link::Mode::Disabled) return false;
        if (HomeEstateConstruction::SharedMode())
        {
            // The common original CELL must not be excluded by the old
            // projection catalog. Unpurchased city homes or a historical
            // per-owner ledger stay protected, even without that catalog.
            if (const auto* house=City::Find(local);house&&!house->Parent)
                return !CampaignAccess::NativeSharedCityHome(local);
            // Old catalog data is not a private instance for a purchased
            // common Hearthfire interior. Preserve genuine legacy ownership.
            if(CatalogCell(local))
                if(const auto key=NativeFormKey(local);key&&CampaignAccess::NativeSharedEstateRoom(*key))
                    return false;
        }
        return CatalogCell(local)!=nullptr;
    }
    catch (...) {return false;}
}
bool HomeInstance::SharedEstateInterior(uint32_t local) noexcept
{
    try
    {
        if (CampaignAccess::Mode()!=CampaignReplication::Link::Mode::Ready ||
            !HomeEstateConstruction::SharedMode() || ManagedCell(local)) return false;
        const auto room=NativeFormKey(local);
        return room && HomeSharedStorage::NativeEstate(*room);
    }
    catch (...) {return false;}
}
void HomeInstance::Prepare(World& world,TESObjectCELL* cell) noexcept
{
    uint64_t route{};
    if (cell && ProjectionForm(cell->formID) && world.GetTransport().IsOnline())
    {
        const auto player=world.GetTransport().GetLocalPlayerId();
        if (player<=UINT16_MAX)
            route=(uint64_t(HomeRegistry::PendingPrefix|player)<<32)|cell->formID;
    }
    activeHomeRoute.store(route);
}
