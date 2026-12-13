#include <TiltedOnlinePCH.h>
#include <Games/ActorExtension.h>
#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <Services/NativeTrade.h>
#include <Services/NativePersonalStorage.h>
#include <PersonalStorageHud.h>
#include <Services/OverlayService.h>
#include <atomic>
#include <Services/ObjectService.h>
#include <Forms/BGSListForm.h>
#include <World.h>
#include <Services/PapyrusService.h>
#include <Services/TransportService.h>
#include <PlayerCharacter.h>
#include <Games/TES.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESQuest.h>
#include <Forms/TESFaction.h>
#include <ExtraData/ExtraContainerChanges.h>
#include <Interface/UI.h>
#include <Games/Overrides.h>
#include <Utils.h>
#include <Messages/RequestTrade.h>
#include <Messages/ActivateRequest.h>
#include <Messages/NotifyActivate.h>
#include <unordered_map>
#include <Messages/NotifyTrade.h>
#include <Messages/RequestInventorySnapshot.h>
#include <Components.h>
#include <Interface/IMenu.h>
#include <VersionDb.h>
#include <ExtraData/ExtraDataList.h>
#include <SharedContainerDelta.h>
#include <RescuePotionPolicy.h>
#include <Forms/AlchemyItem.h>
#include <Forms/MagicItem.h>
#include <Misc/InventoryEntry.h>
#include <Services/PlayerService.h>
#include <algorithm>
#include <optional>
#include <chrono>
#include <cstring>
#include <Windows.h>

namespace NativeTrade
{
namespace
{
constexpr uint32_t DisplayRef=0x812,DisplayBase=0x810;
constexpr uint32_t EscrowRef=0x837,EscrowBase=0x836;
constexpr uint32_t PersonalRef=0x839,PersonalBase=0x838,PersonalBindings=0x83a;
constexpr uint32_t ServiceCell=0x811;
bool recoverIdle=true; // only rearmed by the actual world/session boundary
Mod* ServiceMod() noexcept
{
    auto* manager=ModManager::Get();
    auto* mod=manager?manager->GetByName("SkyrimCoopTrade.esp"):nullptr;
    return mod && mod->IsLoaded()?mod:nullptr;
}
TESObjectREFR* Resolve(uint32_t refId,uint32_t baseId) noexcept
{
    auto* mod=ServiceMod();
    if (!mod) return nullptr;
    auto* ref=Cast<TESObjectREFR>(TESForm::GetById(mod->GetFormId(refId)));
    if (!ref || ref->IsDeleted() || ref->IsDisabled() || ref->IsStillLoading() ||
        !ref->baseForm || ref->baseForm->formType!=FormType::Container ||
        ref->baseForm->formID!=mod->GetFormId(baseId)) return nullptr;
    const auto* cell=ref->GetParentCellEx();
    const auto* base=ref->GetContainer();
    if (!cell || cell->formID!=mod->GetFormId(ServiceCell) || !base || base->count) return nullptr;
    return ref;
}
enum class EscrowRead { Unavailable, Empty, Nonempty };
EscrowRead ReadEscrow(TESObjectREFR& ref) noexcept
{
    // Valid ONLY for the verified empty service base.
    const auto* changes=ref.GetContainerChanges();
    if(!changes||!changes->entries)return EscrowRead::Unavailable;
    for(const auto* row:*changes->entries)
        if(row&&(!row->form||row->count!=0))return EscrowRead::Nonempty;
    return EscrowRead::Empty;
}
bool ReturnConfirmed(EscrowRead before,EscrowRead after) noexcept
{
    // Preserve the fresh, uninitialized empty-base convention. A known
    // nonempty escrow becoming unreadable is NOT evidence of return.
    return after==EscrowRead::Empty||
        (before==EscrowRead::Unavailable&&after==EscrowRead::Unavailable);
}
void PublishPlayerInventory(World& world,PlayerCharacter& player);
}

TESObjectREFR* Escrow() noexcept { return Resolve(EscrowRef,EscrowBase); }
TESObjectREFR* Display() noexcept { return Resolve(DisplayRef,DisplayBase); }

bool IsServiceContainer(const TESObjectREFR* ref) noexcept
{
    if (!ref || !ref->baseForm || ref->baseForm->formType!=FormType::Container) return false;
    // Most reference hooks never need to look up our plugin.
    const auto low=ref->formID&0xfffu;
    if (low!=DisplayRef && low!=EscrowRef && low!=PersonalRef) return false;
    auto* mod=ServiceMod();
    return mod && (ref->formID==mod->GetFormId(DisplayRef) ||
                   ref->formID==mod->GetFormId(EscrowRef) ||
                   ref->formID==mod->GetFormId(PersonalRef));
}

ReturnResult ReturnEscrow(World& world) noexcept
{
    if (world.IsLoadingSave() || world.GetTransport().AtTitle()) return ReturnResult::NotReady;
    auto* player=PlayerCharacter::Get();
    auto* escrow=Escrow();
    auto* vm=GameVM::Get();
    auto* ui=UI::Get();
    const auto* cell=player?player->GetParentCellEx():nullptr;
    if (!player || player->IsDead() || player->IsStillLoading() || !player->GetNiNode() ||
        !cell || !cell->IsAttached() || !escrow || !vm || !vm->virtualMachine ||
        !ui || ui->IsUnpausedMenuOpen() || ui->GetMenuOpen(BSFixedString("ContainerMenu")))
        return ReturnResult::NotReady;
    const auto before=ReadEscrow(*escrow);
    if(before==EscrowRead::Empty)return ReturnResult::Complete;
    const auto ticket=world.GetRunner().WorldTicket();
    const auto native=world.ctx().at<PapyrusService>().Get("ObjectReference","RemoveAllItems");
    if (!native) return ReturnResult::NotReady;
    // Do NOT delete/recreate items. The destination is the actual player,
    // the source is the dedicated persistent escrow in this ESS. The
    // native transfer retains extra data and ownership; never touch display.
    // The existing STR wrapper uses the same native Papyrus function.
    PapyrusFunction<void,TESObjectREFR,TESObjectREFR*,bool,bool> transfer(native);
    {
        ScopedEquipOverride equip;
        ScopedInventoryOverride inventory;
        transfer(escrow,player,true,true);
    }
    if(!world.GetRunner().AllowsWorldTicket(ticket)||world.IsLoadingSave()||
       PlayerCharacter::Get()!=player||Escrow()!=escrow)return ReturnResult::NotReady;
    const auto after=ReadEscrow(*escrow);
    // Like a deposit or grant, this is a native transfer. Publish the
    // actual player inventory once, not nested requested item deltas.
    if(world.GetTransport().IsOnline())PublishPlayerInventory(world,*player);
    if(!ReturnConfirmed(before,after))
    {
        spdlog::warn("STM trade escrow {:X}: native return not confirmed; remaining native state retained",escrow->formID);
        return ReturnResult::Incomplete;
    }
    if(before==EscrowRead::Nonempty)Utils::ShowHudMessage("Оставшиеся вклады обмена возвращены.");
    return ReturnResult::Complete;
}


namespace
{
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
using namespace TradeWire;
struct ActiveTrade
{
    uint32_t Session{},Peer{},NextRequest{},PendingNonce{},LastGrant{},LastDebit{};
    bool Incoming{},Opening{},Open{},MenuSeen{},RequestPending{},Healing{},Patient{},Closing{},AwaitingResult{};
    Clock::time_point Deadline{},RetryClose{};
    Inventory Stock{};
};
struct DialogueRequest
{
    uint32_t Handle{},Form{},Peer{},Session{};
    uint64_t Ticket{};
    Clock::time_point Deadline{};
};
DialogueRequest dialogueRequest{};
ActiveTrade trade{}; // game thread only; no saved history
template<class T>T* Address(uint64_t id) {return reinterpret_cast<T*>(VersionDb::Get().FindAddressById(id));}
bool SupportedRuntime(){return VersionDb::Get().GetLoadedVersionString()=="1.6.1170.0";}
bool IsDisplay(const TESObjectREFR* ref)
{
    return ref && (ref->formID&0xfffu)==DisplayRef && IsServiceContainer(ref);
}
bool DisplaySelected()
{
    if (!SupportedRuntime()) return false;
    auto* handle=Address<uint32_t>(405962);
    return handle && *handle && IsDisplay(TESObjectREFR::GetByHandle(*handle));
}
bool MenuOpen()
{
    auto* ui=UI::Get();
    return ui && ui->GetMenuOpen(BSFixedString("ContainerMenu")) && DisplaySelected();
}
void Hide()
{
    if (!MenuOpen()) return;
    auto** queue=Address<void*>(400445);
    auto* add=Address<void(void*,const BSFixedString&,uint32_t,void*)>(13631);
    if (queue && *queue && add) add(*queue,BSFixedString("ContainerMenu"),3,nullptr);
}
bool Send(Event event)
{
    if (!World::Exists()) return false;
    RequestTrade request{};request.Trade=std::move(event);
    const bool sent=World::Get().GetTransport().Send(request);
    RuntimeDiagnostics::RecordLazy("trade_send",[&]{return fmt::format(
        "session={} player={} peer={} op={} nonce={} base={} mod={} count={} sent={}",
        request.Trade.Session,World::Get().GetTransport().GetLocalPlayerId(),request.Trade.Peer,
        static_cast<unsigned>(request.Trade.Op),request.Trade.Nonce,request.Trade.Item.BaseId.BaseId,
        request.Trade.Item.BaseId.ModId,request.Trade.Item.Count,sent);});
    return sent;
}
void QueueClose(Clock::time_point now)
{
    // Only retry a close that never entered the transport queue.
    // Never replay grants, receipts or native inventory mutations.
    trade.RetryClose=Send({Close,trade.Session})?Clock::time_point{}:now+1s;
}
void Finish(bool notify)
{
    if (notify && trade.Session && World::Exists() && World::Get().GetTransport().IsOnline() &&
        !trade.Closing)
    {
        // Keep the active session long enough to receive a confirmed debit.
        // Do not block normal play or saves; the menu closes immediately.
        const auto now=Clock::now();
        trade.Closing=true;
        trade.Deadline=now+12s;
        QueueClose(now);
        Hide();
        return;
    }
    if(notify && trade.Closing)return;
    Hide();
    trade={};
    recoverIdle=true;
}
void MarkPending(uint32_t nonce)
{
    trade.RequestPending=true;trade.PendingNonce=nonce;trade.Deadline=Clock::now()+10s;
}
void PublishPlayerInventory(World& world,PlayerCharacter& player)
{
    if(!world.GetTransport().IsOnline()||world.IsLoadingSave())return;
    const auto* changes=player.GetContainerChanges();
    if(!changes||!changes->entries)return;
    auto view=world.view<FormIdComponent,LocalComponent>();
    for (auto entity:view)
        if (view.get<FormIdComponent>(entity).Id==player.formID)
        {
            const auto& local=view.get<LocalComponent>(entity);
            RequestInventorySnapshot request{};
            request.ServerId=local.Id;request.OwnershipEpoch=local.OwnershipEpoch;
            request.CurrentInventory=player.GetActorInventory();
            const auto* observed=player.GetContainerChanges();
            if(!observed||!observed->entries)return;
            request.HasNativeInventory=true;
            world.GetTransport().Send(request);
            player.UpdateItemList(nullptr);
            return;
        }
}
bool ReadyPlayer()
{
    auto* player=PlayerCharacter::Get();auto* ui=UI::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    return player && !player->IsDead() && !player->actorState.IsBleedingOut() &&
        !player->IsStillLoading() && player->GetNiNode() && cell && cell->IsAttached() &&
        ui && !ui->IsUnpausedMenuOpen() && !ui->GetMenuOpen(BSFixedString("Dialogue Menu")) &&
        !ui->GetMenuOpen(BSFixedString("ContainerMenu"));
}
uint32_t NearPeer(World& world,const TESObjectREFR* target=nullptr,bool allowFallen=false)
{
    auto* player=PlayerCharacter::Get();
    if (!player) return 0;
    auto view=world.view<PlayerComponent,FormIdComponent>();
    for (auto e:view)
    {
        const auto id=view.get<PlayerComponent>(e).Id;
        if (!id || id==world.GetTransport().GetLocalPlayerId() || (!target && id!=trade.Peer)) continue;
        auto* actor=Cast<Actor>(TESForm::GetById(view.get<FormIdComponent>(e).Id));
        if (!actor || actor==player || (target && actor!=target) || actor->IsDeleted() || actor->IsDisabled() || actor->IsDead() ||
            (!allowFallen && actor->actorState.IsBleedingOut()) || actor->IsStillLoading() || !actor->GetNiNode()) continue;
        auto* a=player->GetParentCellEx();auto* b=actor->GetParentCellEx();
        if (!a || !b || !a->IsAttached() || !b->IsAttached() ||
            (a!=b && (!a->worldspace || a->worldspace!=b->worldspace))) continue;
        if (glm::distance(static_cast<const glm::vec3&>(player->position),
            static_cast<const glm::vec3&>(actor->position))<=350.f) return id;
    }
    return 0;
}
bool HealingItem(TESForm* form)
{
    if(!SupportedRuntime() || !form || form->formType!=FormType::Alchemy) return false;
    auto* potion=Cast<AlchemyItem>(form);
    auto* magic=Cast<MagicItem>(form);
    if(!potion || !magic)return false;
    // AE AlchemyItem::data.flags at 0x13C; poison bit 17.
    uint32_t flags{};
    std::memcpy(&flags,reinterpret_cast<const char*>(potion)+0x13C,sizeof(flags));
    if(flags&(1u<<17))return false;
    for(const auto* effect:magic->listOfEffects)
    {
        const auto* setting=effect?effect->pEffectSetting:nullptr;
        if(setting && RescuePotionPolicy::RestoresHealth(
            setting->primaryActorValue==ActorValueInfo::kHealth,
            setting->eArchetype==EffectArchetypes::kValueModifier,setting->flags,effect->data.fMagnitude))
            return true;
    }
    return false;
}
bool PartyPeer(World& world,uint32_t peer)
{
    const auto& party=world.GetPartyService();
    const auto& members=party.GetPartyMembers();
    return party.IsInParty() && members.size()==2 &&
        std::find(members.begin(),members.end(),peer)!=members.end();
}
TESForm* ResolveTradeForm(ModSystem& mods,const GameId& id) noexcept
{
    if(!id||id.ModId==0xffffffffu)return nullptr;
    const auto form=mods.GetGameId(id);
    GameId roundTrip{};
    if(!form||form>=0xff000000u||!mods.GetServerModId(form,roundTrip)||roundTrip!=id)return nullptr;
    return TESForm::GetById(form);
}
bool ResolveItem(const Inventory::Entry& item)
{
    if (!Supported(item)) return false;
    auto& mods=World::Get().GetModSystem();
    if (!Cast<TESBoundObject>(ResolveTradeForm(mods,item.BaseId))) return false;
    if (item.ExtraEnchantId.ModId==0xffffffffu)
    {
        for (const auto& effect:item.EnchantData.Effects)
            if (!ResolveTradeForm(mods,effect.EffectId)) return false;
    }
    else if (item.ExtraEnchantId && !ResolveTradeForm(mods,item.ExtraEnchantId)) return false;
    return !item.ExtraPoisonId || ResolveTradeForm(mods,item.ExtraPoisonId);
}
bool ReadExtra(ExtraDataList* extra,Inventory::Entry& item,bool countOnly=false)
{
    if (!extra) return true;
    bool valid=true;unsigned n=0;
    extra->lock.LockForRead();
    for (auto* p=extra->data;p;p=p->next)
    {
        if (++n>128) {valid=false;break;}
        const auto type=p->GetType();
        if(countOnly && type!=ExtraDataType::Count) {valid=false;break;}
        switch(type)
        {
            case ExtraDataType::Count:case ExtraDataType::Health:case ExtraDataType::Charge:
            case ExtraDataType::Enchantment:case ExtraDataType::Poison:case ExtraDataType::Soul:
            case ExtraDataType::TextDisplayData:break;
            default:valid=false;break;
        }
        if(!valid)break;
    }
    extra->lock.UnlockRead();
    if(!valid)return false;
    TESObjectREFR::GetItemFromExtraData(item,extra);
    return !item.IsQuestItem && !item.IsWorn() && item.HasUsableNameData();
}
bool Capture(TESObjectREFR& from,TESBoundObject* base,ExtraDataList* extra,int32_t count,Inventory::Entry& item)
{
    if(!base||count<=0)return false;
    auto& mods=World::Get().GetModSystem();
    if(!mods.GetServerModId(base->formID,item.BaseId)||ResolveTradeForm(mods,item.BaseId)!=base)return false;
    item.Count=1;
    if (auto* changes=from.GetContainerChanges();changes && changes->entries)
        for (auto* row:*changes->entries)
            if (row && row->form==base)
            {
                if (row->IsQuestObject()) return false;
                if (!extra && row->dataList)
                    for (auto* list:*row->dataList)
                    {
                        if(!list)continue;
                        // ExtraCount is only the native stack quantity,
                        // not an independently modified instance. A null
                        // selection is safe when all lists are plain.
                        Inventory::Entry plain{};plain.BaseId=item.BaseId;plain.Count=1;
                        if(!ReadExtra(list,plain,true)||plain.Count<=0||plain.ContainsExtraData())return false;
                    }
            }
    if (!ReadExtra(extra,item)) return false;
    item.Count=count;
    return ResolveItem(item);
}
std::optional<int64_t> KnownTradeCount(const Inventory& inv,const Inventory::Entry& key) noexcept
{
    int64_t total=0;
    for(const auto& entry:inv.Entries)
    {
        // This is a read of one native base, not an arbitrary inventory.
        // An unknown row or impossible remainder can hide part of this
        // very stack. Never convert it to zero or an apparent debit.
        if(entry.BaseId!=key.BaseId||entry.Count<=0)return {};
        if(entry.IsQuestItem)continue;
        if(!ComparableSharedItem(entry,true))return {}; // worn rows may coexist
        if(entry.CanBeMerged(key))total+=entry.Count;
    }
    return total;
}
std::optional<int64_t> Count(TESObjectREFR& ref,const Inventory::Entry& key)
{
    auto& mods=World::Get().GetModSystem();
    auto* base=ResolveTradeForm(mods,key.BaseId);
    if(!base)return {};
    const auto form=base->formID;
    // Keep exact metadata and native readback; avoid rebuilding the
    // player's entire inventory for one escrow/healing stack.
    auto inv=ref.GetInventory([form](TESForm& f){return f.formID==form;});
    return KnownTradeCount(inv,key);
}
struct Exact {ExtraDataList* List{};int32_t Count{};};
std::optional<Exact> FindExact(TESObjectREFR& ref,TESBoundObject* base,const Inventory::Entry& key)
{
    bool lists=false;
    if (auto* changes=ref.GetContainerChanges();changes && changes->entries)
        for (auto* row:*changes->entries)
        {
            if (!row || row->form!=base) continue;
            if (row->IsQuestObject()) return {};
            if (!row->dataList) continue;
            for (auto* extra:*row->dataList)
            {
                if(!extra)continue;
                lists=true;Inventory::Entry actual{};actual.BaseId=key.BaseId;actual.Count=1;
                if(ReadExtra(extra,actual)&&actual.Count>0&&actual.CanBeMerged(key))
                    return Exact{extra,std::min(actual.Count,key.Count)};
            }
        }
    if (!lists && !key.ContainsExtraData()) return Exact{nullptr,key.Count};
    return {};
}
int32_t MoveEscrow(const Inventory::Entry& wanted,TESObjectREFR* destination)
{
    auto* escrow=Escrow();
    auto* base=Cast<TESBoundObject>(TESForm::GetById(World::Get().GetModSystem().GetGameId(wanted.BaseId)));
    if (!escrow || !base || !ResolveItem(wanted)) return 0;
    auto item=wanted;int32_t moved=0;
    ScopedInventoryOverride guard;
    while(item.Count>0)
    {
        const auto native=FindExact(*escrow,base,item);
        if(!native || native->Count<=0) break;
        const auto before=Count(*escrow,item);
        const auto received=destination?Count(*destination,item):std::optional<int64_t>{0};
        if(!before||!received||*before<native->Count)break;
        escrow->RemoveItem(base,native->Count,destination?ITEM_REMOVE_REASON::kStoreInContainer:
            ITEM_REMOVE_REASON::kRemove,native->List,destination);
        const auto after=Count(*escrow,item);
        const auto delivered=destination?Count(*destination,item):std::optional<int64_t>{0};
        if(!after||!delivered)break;
        const auto debit=*before-*after;
        const auto credit=destination?*delivered-*received:debit;
        if(debit<=0 || debit>native->Count || debit!=credit)break;
        moved+=static_cast<int32_t>(debit);item.Count-=static_cast<int32_t>(debit);
        if(debit!=native->Count)break;
    }
    return moved;
}
int32_t Credit(PlayerCharacter& player,const Inventory::Entry& item)
{
    if (!ResolveItem(item))return 0;
    auto* base=Cast<TESBoundObject>(TESForm::GetById(World::Get().GetModSystem().GetGameId(item.BaseId)));
    const auto before=Count(player,item);
    if(!before)return 0;
    auto* extra=TESObjectREFR::GetExtraDataFromItem(item);
    Inventory::Entry actual{};actual.BaseId=item.BaseId;actual.Count=1;
    if(!ReadExtra(extra,actual) || !actual.CanBeMerged(item))
    {
        // Do not admit an unrepresentable copy or delete the original.
        if(extra) Memory::Delete(extra);
        return 0;
    }
    {ScopedInventoryOverride guard;player.AddObjectToContainer(base,extra,item.Count,nullptr);}
    const auto after=Count(player,item);
    if(!after)return 0;
    const auto credited=*after-*before;
    return credited>0 && credited<=item.Count?static_cast<int32_t>(credited):0;
}
int32_t ConsumeHealing(PlayerCharacter& player,const Inventory::Entry& item)
{
    if(!ResolveItem(item) || item.ContainsExtraData() || !player.actorState.IsBleedingOut() ||
        player.IsDead() || !player.GetNiNode())return 0;
    auto* form=TESForm::GetById(World::Get().GetModSystem().GetGameId(item.BaseId));
    if(!HealingItem(form))return 0;
    auto* potion=Cast<AlchemyItem>(form);
    auto* base=Cast<TESBoundObject>(form);
    auto** table=*reinterpret_cast<void***>(&player);
    if(!base || !table || table!=Address<void*>(208040) || !table[0x10F])return 0;
    // Native Actor::DrinkPotion (the inspected AE vtable slot). Keep the
    // real item effects, durations, perks and additional effects. Do not
    // manufacture HP or force the player out of bleedout before healing.
    using Drink=bool(Actor*,AlchemyItem*,ExtraDataList*);
    auto* drink=reinterpret_cast<Drink*>(table[0x10F]);
    ScopedInventoryOverride inventory;
    ScopedSpellCastOverride magic;
    int32_t consumed=0;
    for(int32_t n=0;n<item.Count && player.actorState.IsBleedingOut() && !player.IsDead();++n)
    {
        // Only stage a clean fungible copy. Do not allow the native call
        // to select a different local quest or modified instance.
        Inventory::Entry clean{};
        if(!Capture(player,base,nullptr,1,clean) || !clean.CanBeMerged(item))break;
        const auto before=Count(player,item);
        if(!before||*before>=INT32_MAX)break;
        player.AddObjectToContainer(base,nullptr,1,nullptr);
        if(Count(player,item)!=*before+1)break;
        const float healthBefore=player.GetActorValue(ActorValueInfo::kHealth);
        const bool accepted=drink(&player,potion,nullptr);
        const float healthAfter=player.GetActorValue(ActorValueInfo::kHealth);
        // Observe actual healing, not the mere presence of positive HP
        // from an earlier effect. The native effect event still handles
        // later duration ticks and independent healing spells.
        if(RescuePotionPolicy::ObservedRestore(healthBefore,healthAfter))
            World::Get().ctx().at<PlayerService>().ObserveNativeRescueHeal();
        const auto afterDrink=Count(player,item);
        RuntimeDiagnostics::RecordLazy("rescue_native_drink",[&]{return fmt::format(
            "session={} player={} grant={} base={} mod={} accepted={} hp_before={} hp_after={} count_before={} count_after_drink={}",
            trade.Session,World::Get().GetTransport().GetLocalPlayerId(),trade.LastGrant,item.BaseId.BaseId,
            item.BaseId.ModId,accepted,healthBefore,healthAfter,*before,afterDrink.value_or(-1));});
        if(!afterDrink)break;
        if(*afterDrink==*before+1)
        {
            // Some native paths apply the effect but leave the staged
            // copy in inventory. Remove ONLY one still-fungible copy;
            // a native effect may have changed the inventory in between.
            Inventory::Entry remaining{};
            if(!Capture(player,base,nullptr,1,remaining)||!remaining.CanBeMerged(item))break;
            player.RemoveItem(base,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
            if(Count(player,item)!=before)break;
            if(!accepted)break;
        }
        else if(afterDrink!=before)break;
        ++consumed;
        // Do not spend another dose once health is positive. Getting
        // up is still governed by the existing actual-heal observation.
        if(std::isfinite(healthAfter)&&healthAfter>0.f)break;
    }
    return consumed;
}
bool RefreshDisplay(const Inventory& stock)
{
    auto* ref=Display();
    auto* vm=GameVM::Get();
    if (!ref || !vm || !vm->virtualMachine || stock.Entries.size()>MaxStacks ||
        !World::Get().ctx().at<PapyrusService>().Get("ObjectReference","RemoveAllItems") ||
        !std::all_of(stock.Entries.begin(),stock.Entries.end(),ResolveItem)) return false;
    // Only the verified scratch projection can be rebuilt.
    ref->SetInventory(stock);
    auto actual=ref->GetInventory();auto expected=stock;
    MatchSharedStacks(actual,expected);
    if (!SharedStacksMatched(actual,expected)) return false;
    ref->UpdateItemList(nullptr);
    if(MenuOpen())
    {
        struct InventoryUpdate {uint64_t Base[2];uint32_t Ref,Pad;const TESBoundObject* Item;};
        static_assert(sizeof(InventoryUpdate)==0x20);
        auto** queue=Address<void*>(400445);
        auto* create=Address<InventoryUpdate*(void*,const BSFixedString&)>(82169);
        auto* add=Address<void(void*,const BSFixedString&,uint32_t,void*)>(13631);
        if (!queue || !*queue || !create || !add) return false;
        auto* data=create(*queue,BSFixedString("InventoryUpdateData"));
        if(!data)return false;
        data->Ref=ref->GetHandle().handle.iBits;data->Item=nullptr;
        add(*queue,BSFixedString("ContainerMenu"),UIMessage::kInventoryUpdate,data);
    }
    return true;
}
// PlayerCharacter overrides the two inventory virtuals, so the existing
// reference detour is not sufficient. Reuse inspected AE donor slots.
using RemoveFn=BSPointerHandle<TESObjectREFR>*(TESObjectREFR*,BSPointerHandle<TESObjectREFR>*,
    TESBoundObject*,int32_t,ITEM_REMOVE_REASON,ExtraDataList*,TESObjectREFR*,const NiPoint3*,const NiPoint3*);
using AddFn=void(TESObjectREFR*,TESBoundObject*,ExtraDataList*,int32_t,TESObjectREFR*);
RemoveFn* oldRemove{};AddFn* oldAdd{};void** playerTable{};
BSPointerHandle<TESObjectREFR>* PlayerRemove(TESObjectREFR* from,BSPointerHandle<TESObjectREFR>* result,
    TESBoundObject* item,int32_t count,ITEM_REMOVE_REASON reason,ExtraDataList* extra,TESObjectREFR* to,
    const NiPoint3* drop,const NiPoint3* rotate)
{
    if(InterceptRemove(from,to,item,count,extra))
    {if(result)result->handle.iBits=0;return result;}
    return oldRemove(from,result,item,count,reason,extra,to,drop,rotate);
}
void PlayerAdd(TESObjectREFR* to,TESBoundObject* item,ExtraDataList* extra,int32_t count,TESObjectREFR* from)
{if(!BlockAdd(to,from))oldAdd(to,item,extra,count,from);}
bool GuardPlayer()
{
    auto* player=PlayerCharacter::Get();if(!player)return false;
    auto** table=*reinterpret_cast<void***>(player);
    if(!table)return false;
    if(playerTable)return playerTable==table && table[0x56]==reinterpret_cast<void*>(&PlayerRemove) &&
        table[0x5A]==reinterpret_cast<void*>(&PlayerAdd);
    if(!table[0x56]||!table[0x5A])return false;
    DWORD prior{};
    if(!VirtualProtect(table+0x56,5*sizeof(void*),PAGE_READWRITE,&prior))return false;
    oldRemove=reinterpret_cast<RemoveFn*>(table[0x56]);oldAdd=reinterpret_cast<AddFn*>(table[0x5A]);
    InterlockedExchangePointer(table+0x56,reinterpret_cast<void*>(&PlayerRemove));
    InterlockedExchangePointer(table+0x5A,reinterpret_cast<void*>(&PlayerAdd));
    playerTable=table;DWORD unused{};VirtualProtect(table+0x56,5*sizeof(void*),prior,&unused);
    return true;
}
using Processor=FxDelegateHandler::CallbackProcessor;
using Callback=FxDelegateHandler::CallbackFn;
using AcceptFn=void(IMenu*,Processor*);
AcceptFn* oldAccept{};Callback* oldTakeAll{};void** menuTable{};
bool bulkRegistered{};
void TakeAllCallback(const FxDelegateArgs* args)
{
    if(!MenuOpen()){if(oldTakeAll)oldTakeAll(args);return;}
    if(!World::Exists() || !World::Get().IsGameThread() || !trade.Open || trade.RequestPending || trade.Closing || trade.Healing)return;
    const auto nonce=++trade.NextRequest;
    if(Send({TakeAll,trade.Session,0,nonce}))MarkPending(nonce);
}
class TradeCallbacks final:public Processor
{
public:
    explicit TradeCallbacks(Processor& p):original(p){}
    void Process(const void* method,Callback* fn) override
    {
        uintptr_t desc{};if(method)std::memcpy(&desc,method,sizeof(desc));
        const auto* name=(desc&~uintptr_t(3))?reinterpret_cast<const char*>((desc&~uintptr_t(3))+0xC):nullptr;
        if(name && std::strcmp(name,"TakeAllItems")==0 && fn && fn!=&TakeAllCallback)
        {oldTakeAll=fn;original.Process(method,&TakeAllCallback);if(trade.Open)bulkRegistered=true;return;}
        original.Process(method,fn);
    }
private:Processor& original;
};
void AcceptCallbacks(IMenu* menu,Processor* p)
{if(!p){oldAccept(menu,p);return;}TradeCallbacks wrapper(*p);oldAccept(menu,&wrapper);}
bool GuardBulk()
{
    auto** table=Address<void*>(215061);if(!table)return false;
    if(menuTable)return menuTable==table && table[1]==reinterpret_cast<void*>(&AcceptCallbacks);
    if(!table[1])return false;
    MEMORY_BASIC_INFORMATION info{};
    if(!VirtualQuery(table[1],&info,sizeof(info)) || info.State!=MEM_COMMIT ||
        (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
    const auto prot=info.Protect&0xff;
    if(prot!=PAGE_EXECUTE && prot!=PAGE_EXECUTE_READ && prot!=PAGE_EXECUTE_READWRITE && prot!=PAGE_EXECUTE_WRITECOPY)return false;
    DWORD prior{};if(!VirtualProtect(table+1,sizeof(void*),PAGE_READWRITE,&prior))return false;
    oldAccept=reinterpret_cast<AcceptFn*>(table[1]);
    InterlockedExchangePointer(table+1,reinterpret_cast<void*>(&AcceptCallbacks));
    menuTable=table;DWORD unused{};VirtualProtect(table+1,sizeof(void*),prior,&unused);
    return true;
}
// Same StandardItemData filter/enable callbacks as native ContainerMenu
// Apply only to the player's side of the active STM display.
struct RescueItemRow {void* Vtable;InventoryEntry* Desc;uint32_t Owner;uint32_t Padding;};
using RescueFlagFn=uint32_t(RescueItemRow*);
using RescueEnabledFn=bool(RescueItemRow*);
RescueFlagFn* oldRescueFlag{};
RescueEnabledFn* oldRescueEnabled{};
void** rescueTable{};
bool HideRescueRow(RescueItemRow* row)
{
    if(trade.Patient || !trade.Open || trade.Closing || !row)return false;
    auto* player=PlayerCharacter::Get();
    if(!player || row->Owner!=player->GetHandle().handle.iBits)return false;
    // StandardItemData is shared with normal inventory menus. Do not
    // filter unrelated rows while the session awaits a Close receipt.
    // Permit initial row construction only for the native display target.
    auto* ui=UI::Get();
    if(!ui || !RescuePotionPolicy::FilterTarget(DisplaySelected(),trade.MenuSeen,
        ui->GetMenuOpen(BSFixedString("ContainerMenu"))))return false;
    if(!row->Desc || !row->Desc->pObject)return true;
    if(trade.Healing)return !HealingItem(row->Desc->pObject);
    // Inspect only the current UI row. Capture still checks the exact
    // selected instance and native quest state before any debit.
    auto* base=row->Desc->pObject;
    if(base->IsTemporary())return true;
    if(!World::Exists() || !World::Get().IsGameThread() || World::Get().IsLoadingSave())return false;
    auto& mods=World::Get().GetModSystem();
    GameId id{};
    if(!mods.GetServerModId(base->formID,id) || ResolveTradeForm(mods,id)!=base)return true;
    if(auto* lists=row->Desc->pExtraLists)
        for(auto* extra:*lists)
        {
            if(!extra)continue;
            Inventory::Entry item{};item.BaseId=id;item.Count=1;
            if(!ReadExtra(extra,item)||!ResolveItem(item))return true;
        }
    return false;
}
uint32_t RescueFlag(RescueItemRow* row){return HideRescueRow(row)?0:oldRescueFlag(row);}
bool RescueEnabled(RescueItemRow* row){return !HideRescueRow(row)&&oldRescueEnabled(row);}
bool GuardRescueRows()
{
    auto** table=Address<void*>(214924);
    if(!table)return false;
    if(rescueTable)return rescueTable==table && table[4]==reinterpret_cast<void*>(&RescueFlag) &&
        table[6]==reinterpret_cast<void*>(&RescueEnabled);
    for(auto slot:{4,6})
    {
        MEMORY_BASIC_INFORMATION info{};
        if(!table[slot] || !VirtualQuery(table[slot],&info,sizeof(info)) || info.State!=MEM_COMMIT ||
            (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
        const auto prot=info.Protect&0xff;
        if(prot!=PAGE_EXECUTE && prot!=PAGE_EXECUTE_READ && prot!=PAGE_EXECUTE_READWRITE && prot!=PAGE_EXECUTE_WRITECOPY)return false;
    }
    DWORD prior{};if(!VirtualProtect(table+4,3*sizeof(void*),PAGE_READWRITE,&prior))return false;
    oldRescueFlag=reinterpret_cast<RescueFlagFn*>(table[4]);
    oldRescueEnabled=reinterpret_cast<RescueEnabledFn*>(table[6]);
    InterlockedExchangePointer(table+4,reinterpret_cast<void*>(&RescueFlag));
    InterlockedExchangePointer(table+6,reinterpret_cast<void*>(&RescueEnabled));
    rescueTable=table;DWORD unused{};VirtualProtect(table+4,3*sizeof(void*),prior,&unused);
    return true;
}
bool NativeOpenFailed(const char* reason)
{
    spdlog::warn("STM trade ContainerMenu open refused: {} (session {})",reason,trade.Session);
    return false;
}
bool OpenNative()
{
    if(!SupportedRuntime())return NativeOpenFailed("unsupported runtime");
    auto* display=Display();
    if(!Escrow() || !display || !display->GetHandle().handle.iBits)
        return NativeOpenFailed("service reference or handle unavailable");
    if(!ReadyPlayer())return NativeOpenFailed("player or UI not ready");
    auto** queue=Address<void*>(400445);
    auto* open=Address<void(const TESObjectREFR*,int32_t)>(51140);
    if(!open || !queue || !*queue || !Address<uint32_t>(405962) ||
        !Address<void>(13631) || !Address<void>(52849))
        return NativeOpenFailed("native menu or inventory refresh unavailable");
    // A missing cosmetic filter must not prevent ordinary exchange.
    const bool rows=GuardRescueRows();
    if(!GuardPlayer() || !GuardBulk() || (trade.Healing && !rows))
        return NativeOpenFailed("inventory/menu hooks unavailable");
    // A peer may have deposited while this player's UI was busy. Use
    // the latest server stock, never replace it with an assumed empty list.
    if(!RefreshDisplay(trade.Stock))return NativeOpenFailed("stock projection failed");
    bulkRegistered=false;
    trade.Opening=false;trade.Open=true;trade.MenuSeen=false;trade.Deadline=Clock::now()+5s;
    open(display,0);
    RuntimeDiagnostics::RecordLazy("trade_menu_requested",[&]{return fmt::format(
        "session={} player={} target={} healing={}",trade.Session,
        World::Get().GetTransport().GetLocalPlayerId(),display->formID,trade.Healing);});
    return true;
}
void RequestNativeOpen()
{
    trade.Opening=true;
    trade.Deadline=Clock::now()+5s;
}
}

uint32_t PeerFaction() noexcept
{
    auto* mod=ServiceMod();
    return mod?mod->GetFormId(0x83b):0;
}
void PrepareDialogue(TESObjectREFR* target) noexcept
{
    if(!World::Exists()||World::Get().IsWorldResetPending()||!World::Get().GetTransport().IsOnline())return;
    auto* actor=Cast<Actor>(target);
    if(!actor||!actor->GetExtension()||!actor->GetExtension()->IsRemotePlayer())return;
    auto* mod=ServiceMod();
    if(!mod)return;
    const auto form=actor->formID;
    auto* marker=Cast<TESFaction>(TESForm::GetById(mod->GetFormId(0x83b)));
    auto* quest=Cast<TESQuest>(TESForm::GetById(mod->GetFormId(0x83c)));
    // Reassert the local condition before Skyrim builds the option list.
    if(marker&&World::Get().IsGameThread())actor->SetFactionRank(marker,0);
    if(quest&&quest->IsStopped()&&!quest->alreadyRun&&World::Get().IsGameThread()&&
       !(quest->flags&(TESQuest::Completed|TESQuest::Failed))&&
       quest->getState()!=TESQuest::State::WaitingPromotion)
    {
        ScopedQuestOverride guard;
        bool started=false;
        quest->EnsureQuestStarted(started,false);
    }
    RuntimeDiagnostics::RecordLazy("trade_dialogue_prepare",[&]{return fmt::format(
        "form={} marker={} quest={} enabled={} thread={}",form,marker!=nullptr,quest!=nullptr,
        quest&&quest->IsEnabled(),World::Get().IsGameThread());});
}
bool IsTradeOption(uint32_t quest,uint32_t info) noexcept
{
    if((info&0xfff)!=0x83f)return false;
    auto* mod=ServiceMod();
    return mod && quest==mod->GetFormId(0x83c) && info==mod->GetFormId(0x83f);
}
void QueueDialogueTrade(uint32_t handle,uint32_t form) noexcept
{
    auto& world=World::Get();
    auto* target=handle?TESObjectREFR::GetByHandle(handle):nullptr;
    const auto peer=target && target->formID==form?NearPeer(world,target):0;
    if(!peer || trade.RequestPending || trade.Closing ||
       (trade.Session && (!trade.Incoming || trade.Peer!=peer)))
    {Utils::ShowHudMessage("Обмен сейчас недоступен.");return;}
    dialogueRequest={handle,form,peer,trade.Session,world.GetRunner().WorldTicket(),Clock::now()+8s};
    RuntimeDiagnostics::RecordLazy("trade_dialogue_choice",[&]{return fmt::format(
        "peer={} session={} form={}",peer,trade.Session,form);});
}
void RequestIdleRecovery() noexcept { dialogueRequest={};trade={};recoverIdle=true; }
void RecoverIdleEscrow(World& world) noexcept
{
    if (!recoverIdle || trade.Open || trade.Session || trade.RequestPending || world.IsLoadingSave()) return;
    if (MenuOpen()) {Hide();return;}
    if (!ServiceMod()) return;
    const auto result=ReturnEscrow(world);
    if (result==ReturnResult::NotReady) return;
    recoverIdle=false;
    if (result==ReturnResult::Incomplete)
        Utils::ShowHudMessage("Не все вклады возвращены; остаток сохранён.");
}

bool BlockAdd(const TESObjectREFR* to,const TESObjectREFR* from) noexcept
{
    return !ScopedInventoryOverride::IsOverriden() && (IsDisplay(to)||IsDisplay(from));
}
bool InterceptRemove(TESObjectREFR* from,TESObjectREFR* to,TESBoundObject* base,int32_t count,ExtraDataList* extra) noexcept
{
    if(ScopedInventoryOverride::IsOverriden() || (!IsDisplay(from) && !IsDisplay(to)))return false;
    if(!World::Exists() || !World::Get().IsGameThread() || !trade.Open ||
        !MenuOpen() || !World::Get().GetTransport().IsOnline() || trade.RequestPending ||
        trade.Closing || trade.Patient)return true;
    auto& world=World::Get();auto* player=PlayerCharacter::Get();
    auto* display=Display();
    if(!player || !display || player->IsDead() || player->actorState.IsBleedingOut() || !base || count<=0)return true;
    if(!((from==display && to==player)||(from==player && to==display)))return true;
    Inventory::Entry item{};
    if(!Capture(*from,base,extra,count,item))
    {Utils::ShowHudMessage("Этот экземпляр нельзя безопасно передать.");return true;}
    if(trade.Healing && (from!=player || !HealingItem(base) || item.ContainsExtraData()))
    {Utils::ShowHudMessage("Для лечения доступны только подходящие лечебные предметы.");return true;}
    const auto nonce=++trade.NextRequest;
    if(from==display)
    {
        if(Send({Take,trade.Session,0,nonce,item}))MarkPending(nonce);
        return true;
    }
    auto* escrow=Escrow();if(!escrow){Finish(true);return true;}
    const auto before=Count(*player,item),old=Count(*escrow,item);
    if(!before||!old||*before<count)return true;
    {ScopedInventoryOverride guard;player->RemoveItem(base,count,ITEM_REMOVE_REASON::kStoreInContainer,extra,escrow);}
    const auto after=Count(*player,item),stored=Count(*escrow,item);
    if(!after||!stored){Finish(true);return true;}
    const auto debit=*before-*after;
    const auto credit=*stored-*old;
    RuntimeDiagnostics::RecordLazy("trade_escrow_move",[&]{return fmt::format(
        "session={} player={} nonce={} base={} mod={} requested={} debit={} credit={}",
        trade.Session,world.GetTransport().GetLocalPlayerId(),nonce,item.BaseId.BaseId,item.BaseId.ModId,count,debit,credit);});
    if(debit!=0 || credit!=0)PublishPlayerInventory(world,*player);
    if(debit<=0 || debit!=credit || debit>count)
    {Finish(true);return true;}
    item.Count=static_cast<int32_t>(debit);
    if(Send({Deposit,trade.Session,0,nonce,item}))MarkPending(nonce);
    else Finish(true);
    return true;
}
bool TryActivate(TESObjectREFR* target) noexcept
{
    if(!World::Exists() || !target || !World::Get().IsGameThread())return false;
    auto& world=World::Get();
    if(!world.GetTransport().IsOnline() || world.IsLoadingSave() || !SupportedRuntime())return false;
    const auto peer=NearPeer(world,target,true);
    auto* candidate=Cast<Actor>(target);
    if(!peer && (!candidate || !candidate->GetExtension() || !candidate->GetExtension()->IsRemotePlayer()))return false;
    RuntimeDiagnostics::RecordLazy("trade_activation",[&]{return fmt::format(
        "form={} peer={} ready={} closing={}",target->formID,peer,ReadyPlayer(),trade.Closing);});
    if(!peer){Utils::ShowHudMessage("Напарник пока недоступен для обмена.");return true;}
    const auto* actor=Cast<Actor>(target);
    const bool healing=actor && actor->actorState.IsBleedingOut();
    if(healing && !trade.Session && !PartyPeer(world,peer))return false;
    if(!ReadyPlayer() || trade.Closing)
    {Utils::ShowHudMessage("Обмен пока недоступен.");return true;}
    const auto session=trade.Session;
    if(trade.RequestPending || (session && (!trade.Incoming || trade.Open || trade.Peer!=peer)))return true;
    if(session && healing)
    {
        Finish(true);
        Utils::ShowHudMessage("Обмен прерван. Активируйте напарника снова для лечения.");
        return true;
    }
    const auto ticket=world.GetRunner().WorldTicket();
    const auto form=target->formID;
    const auto returned=ReturnEscrow(world);
    // The transfer can run scripts and publish a fresh inventory. Never
    // accept or close a different invitation after returning from it.
    if(!world.GetRunner().AllowsWorldTicket(ticket) || world.IsLoadingSave() ||
       !world.GetTransport().IsOnline() || trade.Session!=session || trade.RequestPending ||
       trade.Closing || (session && (!trade.Incoming || trade.Peer!=peer)))return true;
    if(returned!=ReturnResult::Complete || !Escrow() || !Display())
    {
        if(session)Finish(true);
        Utils::ShowHudMessage("Хранилище обмена недоступно.");
        return true;
    }
    if(!ReadyPlayer() || TESForm::GetById(form)!=target || NearPeer(world,target,healing)!=peer ||
       !actor || actor->actorState.IsBleedingOut()!=healing || (healing && !PartyPeer(world,peer)))
    {
        if(session)Finish(true);
        Utils::ShowHudMessage("Взаимодействие с напарником прервано.");
        return true;
    }
    if(session)
    {
        trade.Incoming=false;
        if(!Send({Accept,session}))
        {Finish(true);Utils::ShowHudMessage("Не удалось отправить согласие на обмен.");}
        return true;
    }
    if(Send({static_cast<uint8_t>(healing?RescueInvite:Invite),0,peer}))
    {trade.Peer=peer;trade.Healing=healing;trade.RequestPending=true;trade.Deadline=Clock::now()+20s;}
    else Utils::ShowHudMessage("Не удалось отправить запрос.");
    return true;
}
static bool CanStartInvitation(const TradeWire::Event& e) noexcept
{
    if(!e.Session || !e.Peer || trade.Open || trade.Session || trade.Closing)return false;
    if(e.Op==Invited)return trade.RequestPending && !trade.Healing && trade.Peer==e.Peer;
    return e.Op==Offer && (!trade.RequestPending || (!trade.Healing && trade.Peer==e.Peer));
}

void OnMessage(const NotifyTrade& message) noexcept
{
    if(!World::Exists())return;
    auto& world=World::Get();
    if(!world.GetTransport().IsOnline() || world.IsLoadingSave())return;
    const auto& e=message.Trade;
    RuntimeDiagnostics::RecordLazy("trade_receive",[&]{return fmt::format(
        "session={} player={} peer={} op={} nonce={} base={} mod={} count={}",
        e.Session,world.GetTransport().GetLocalPlayerId(),e.Peer,static_cast<unsigned>(e.Op),e.Nonce,
        e.Item.BaseId.BaseId,e.Item.BaseId.ModId,e.Item.Count);});
    if(e.Op==Close)
    {
        if(e.Session && e.Session==trade.Session)Finish(false);
        else if(!e.Session && trade.RequestPending && !trade.Session)
        {
            Finish(false);
            Utils::ShowHudMessage("Сервер отклонил запрос.");
        }
        return;
    }
    if(e.Op==RescueOpen)
    {
        auto* player=PlayerCharacter::Get();
        const bool patient=e.Nonce==1;
        if(!e.Session || !e.Peer || e.Nonce>1 || !player || trade.Session ||
            !PartyPeer(world,e.Peer) || player->IsDead() ||
            (patient?!player->actorState.IsBleedingOut():
                (!trade.RequestPending || !trade.Healing || trade.Peer!=e.Peer || player->actorState.IsBleedingOut())))
        {if(e.Session)Send({Close,e.Session});return;}
        trade={};trade.Session=e.Session;trade.Peer=e.Peer;trade.Healing=true;trade.Patient=patient;
        trade.Deadline=Clock::now()+5s;
        if(patient){trade.Open=true;trade.MenuSeen=true;}
        else RequestNativeOpen();
        return;
    }
    if(e.Op==Invited || e.Op==Offer)
    {
        if(e.Session && e.Session==trade.Session)return;
        if(!CanStartInvitation(e))
        {if(e.Session)Send({Close,e.Session});return;}
        trade={};trade.Session=e.Session;trade.Peer=e.Peer;trade.Incoming=e.Op==Offer;
        trade.Deadline=Clock::now()+20s;
        Utils::ShowHudMessage(trade.Incoming?"Предложен обмен. В разговоре с напарником выберите «Обменяться».":"Предложение обмена отправлено.");
        return;
    }
    if(!trade.Session || e.Session!=trade.Session)return;
    if(e.Op==Open)
    {
        if(trade.Open || trade.Opening || trade.Closing)return;
        if(e.Peer!=trade.Peer || trade.Incoming)
        {Finish(true);return;}
        RequestNativeOpen();
        return;
    }
    if(e.Op==Stock)
    {
        if(!trade.Open && !trade.Opening)return;
        trade.Stock=message.Contents;
        if(trade.Opening)return; // retain the latest stock until the menu is ready
        if(trade.Patient)
        {
            trade.AwaitingResult=false;
            auto* p=PlayerCharacter::Get();
            if(p && !p->actorState.IsBleedingOut() && !trade.Closing)Finish(true);
            return;
        }
        if(!trade.Closing)
        {
            const bool projected=RefreshDisplay(trade.Stock);
            RuntimeDiagnostics::RecordLazy("trade_stock_projection",[&]{return fmt::format(
                "session={} player={} nonce={} rows={} projected={}",trade.Session,
                world.GetTransport().GetLocalPlayerId(),e.Nonce,trade.Stock.Entries.size(),projected);});
            if(!projected){Finish(true);return;}
        }
        if(e.Nonce && e.Nonce==trade.PendingNonce)
        {trade.RequestPending=false;trade.PendingNonce=0;}
        return;
    }
    if(!trade.Open)return;
    auto* player=PlayerCharacter::Get();
    if(e.Op==Grant)
    {
        if(!e.Nonce || e.Nonce<=trade.LastGrant)return;
        trade.LastGrant=e.Nonce;
        auto item=e.Item;int32_t n=0;
        if(!trade.Closing && trade.Patient && trade.Healing && e.Peer==trade.Peer &&
            player && PartyPeer(world,trade.Peer))
        {
            n=ConsumeHealing(*player,item);
            // The native path may leave a staged copy on an uncertain
            // result; the actual inventory is still the reference.
            PublishPlayerInventory(world,*player);
            trade.AwaitingResult=true;
            trade.Deadline=Clock::now()+12s;
        }
        else if(!trade.Closing && !trade.Healing && trade.RequestPending && trade.PendingNonce && player && !player->IsDead() &&
            !player->actorState.IsBleedingOut() && MenuOpen() && ResolveItem(item))
        {
            n=e.Peer==world.GetTransport().GetLocalPlayerId()?MoveEscrow(item,player):Credit(*player,item);
            if(n>0)PublishPlayerInventory(world,*player);
        }
        item.Count=n;
        RuntimeDiagnostics::RecordLazy("trade_grant_result",[&]{return fmt::format(
            "session={} player={} grant={} base={} mod={} expected={} actual={} healing={}",
            e.Session,world.GetTransport().GetLocalPlayerId(),e.Nonce,item.BaseId.BaseId,item.BaseId.ModId,
            e.Item.Count,n,trade.Healing);});
        if(!Send({Received,trade.Session,0,e.Nonce,item}))Finish(true);
        else trade.Deadline=Clock::now()+10s;
        return;
    }
    if(e.Op==Debit)
    {
        if(!e.Nonce || e.Nonce<=trade.LastDebit)return;
        trade.LastDebit=e.Nonce;
        const auto removed=MoveEscrow(e.Item,nullptr);
        RuntimeDiagnostics::RecordLazy("trade_escrow_debit",[&]{return fmt::format(
            "session={} player={} grant={} base={} mod={} expected={} actual={}",e.Session,
            world.GetTransport().GetLocalPlayerId(),e.Nonce,e.Item.BaseId.BaseId,e.Item.BaseId.ModId,e.Item.Count,removed);});
        if(removed!=e.Item.Count)
        {Utils::ShowHudMessage("Передача не полностью подтверждена; остаток сохранён.");Finish(true);}
    }
}
static void UpdateDialogue(World& world) noexcept
{
    const auto request=dialogueRequest;
    if(!request.Handle)return;
    if(!world.GetRunner().AllowsWorldTicket(request.Ticket) || !world.GetTransport().IsOnline() ||
       world.IsLoadingSave() || trade.Session!=request.Session || trade.Closing || trade.RequestPending)
    {dialogueRequest={};return;}
    if(Clock::now()>=request.Deadline)
    {dialogueRequest={};Utils::ShowHudMessage("Не удалось начать обмен после разговора.");return;}
    auto* ui=UI::Get();
    if(!ui || ui->GetMenuOpen(BSFixedString("Dialogue Menu")) || !ReadyPlayer())return;
    dialogueRequest={};
    auto* target=TESObjectREFR::GetByHandle(request.Handle);
    if(!target || target->formID!=request.Form || NearPeer(world,target)!=request.Peer ||
       (request.Session && (!trade.Incoming || trade.Peer!=request.Peer)))
    {Utils::ShowHudMessage("Напарник уже недоступен для обмена.");return;}
    TryActivate(target);
}
void Update(World& world) noexcept
{
    UpdateDialogue(world);
    if(world.IsLoadingSave())return;
    const auto now=Clock::now();
    if(trade.Session || trade.RequestPending)
    {
        auto* player=PlayerCharacter::Get();
        if(!world.GetTransport().IsOnline())Finish(false);
        else if(trade.Closing)
        {
            if(now>=trade.Deadline)Finish(false);
            else if(trade.RetryClose!=Clock::time_point{} && now>=trade.RetryClose)QueueClose(now);
        }
        else if(!player || player->IsDead() ||
            (!trade.Patient && player->actorState.IsBleedingOut()) ||
            (trade.Healing && !PartyPeer(world,trade.Peer)) ||
            (trade.Peer && !NearPeer(world,nullptr,trade.Healing)))
            Finish(true);
        else if((!trade.Open || trade.RequestPending || !trade.MenuSeen || trade.AwaitingResult) && now>=trade.Deadline)
        {
            if(trade.Opening || (trade.Open && !trade.MenuSeen))
            {
                NativeOpenFailed(trade.Opening?"UI readiness timeout":"native menu did not open");
                Utils::ShowHudMessage("Не удалось открыть штатное меню обмена.");
            }
            Finish(true);
        }
        else if(trade.Opening)
        {
            // Wait only on actual UI readiness using the existing deadline.
            // Issue the native open once, on the ordinary game update.
            if(ReadyPlayer() && !OpenNative())
            {
                Utils::ShowHudMessage(trade.Healing?"Не удалось открыть меню лечения.":"Не удалось открыть штатное меню обмена.");
                Finish(true);
            }
        }
        else if(trade.Patient)
        {
            if(!player->actorState.IsBleedingOut() && !trade.AwaitingResult)Finish(true);
        }
        else if(trade.Open)
        {
            if(MenuOpen())
            {
                if(!trade.MenuSeen)RuntimeDiagnostics::RecordLazy("trade_menu_observed",[&]{return fmt::format(
                    "session={} player={} target_plugin_local={} bulk_ready={} healing={}",trade.Session,
                    world.GetTransport().GetLocalPlayerId(),DisplayRef,bulkRegistered,trade.Healing);});
                trade.MenuSeen=true;
                if(!bulkRegistered){Finish(true);Utils::ShowHudMessage("Штатные действия меню обмена недоступны.");}
            }
            else if(trade.MenuSeen)Finish(true);
        }
    }
    RecoverIdleEscrow(world);
}
}

// Reuse the already packaged native service-cell resolver and inspected
// ContainerMenu ABI, without sharing any trade session or projection state.
namespace NativePersonalStorage
{
namespace
{
uint32_t menuPoint{}; // transient UI origin only, never persisted
bool personalMenuSeen{};
uint32_t rentalBed{}; // exact native bed for this transient automatic rental view
std::atomic<uint64_t> hudFrame{}; // high word: menu generation, low word: mode
uint32_t hudPoint{},hudGeneration{}; // game thread only
std::atomic<uint32_t> indicatorMode{};
std::atomic<bool> hovered{};
struct PendingAccess
{
    uint32_t Point{},Cell{};
    std::chrono::steady_clock::time_point Deadline{};
};
PendingAccess pendingAccess{};
uint32_t closingOccupied{}; // one close request for an already open conflicting menu
// One native menu transition, not an inventory transaction. A target
// change inside the live GFx ItemList has not been established for AE.
struct MenuSwitch
{
    uint32_t Point{},Cell{},OldTarget{},NewTarget{};
    bool WasAssigned{};
    PersonalStorageHud::SwitchPhase Phase{};
    std::chrono::steady_clock::time_point Deadline{};
};
MenuSwitch switching{};
std::unordered_map<GameId,uint32_t> pointOwners; // live owner only
bool announced{};
BGSListForm* Bindings() noexcept
{
    auto* mod=NativeTrade::ServiceMod();
    auto* form=mod?TESForm::GetById(mod->GetFormId(NativeTrade::PersonalBindings)):nullptr;
    return form&&static_cast<uint32_t>(form->formType)==0x5B?
        static_cast<BGSListForm*>(form):nullptr;
}
bool Ready() noexcept
{
    auto* vm=GameVM::Get();
    return NativeTrade::SupportedRuntime()&&World::Exists()&&World::Get().IsGameThread()&&
        !World::Get().IsLoadingSave()&&!World::Get().GetTransport().AtTitle()&&
        vm&&!vm->inactive&&vm->virtualMachine;
}
GameId PointId(uint32_t form) noexcept
{
    if (!form||form>=0xff000000u||!World::Exists()) return {};
    auto& mods=World::Get().GetModSystem();
    GameId id{};
    if (!mods.GetServerModId(form,id)||!id||id.ModId==0xffffffffu||
        mods.GetGameId(id)!=form) return {};
    return id;
}
uint32_t Owner(uint32_t form) noexcept
{
    const auto id=PointId(form);
    const auto it=pointOwners.find(id);
    return it==pointOwners.end()?0:it->second;
}
bool Occupied(uint32_t form) noexcept
{
    if (!World::Get().GetTransport().IsOnline()) return false;
    const auto owner=Owner(form);
    return owner&&owner!=World::Get().GetTransport().GetLocalPlayerId();
}
bool SendPoint(uint8_t op,uint32_t form=0) noexcept
{
    ActivateRequest request{};
    request.WorkbenchOp=op;request.Id=PointId(form);
    if (op!=ActivateRequest::PersonalReset&&!request.Id) return false;
    return World::Get().GetTransport().Send(request);
}
void AnnounceSaved() noexcept
{
    if (announced||!World::Get().GetTransport().IsOnline()) return;
    auto* list=Bindings();
    auto& papyrus=World::Get().ctx().at<PapyrusService>();
    const auto size=papyrus.Get("FormList","GetSize");
    const auto get=papyrus.Get("FormList","GetAt");
    if (!list||!size||!get) return;
    const auto count=PapyrusFunction<int32_t,BGSListForm>(size)(list);
    if (count<0||!SendPoint(ActivateRequest::PersonalReset)) return;
    announced=true;
    for (int32_t i=0;i<count;++i)
    {
        auto* form=PapyrusFunction<TESForm*,BGSListForm,int32_t>(get)(list,i);
        auto* ref=Cast<TESObjectREFR>(form);
        if (ref&&!ref->IsTemporary()&&!ref->IsDeleted()&&ref->baseForm&&
            ref->baseForm->formType==FormType::Container&&!NativeTrade::IsServiceContainer(ref))
            SendPoint(ActivateRequest::PersonalClaim,ref->formID);
    }
}
void CancelSwitch() noexcept
{
    // Only an uncommitted new claim can be cancelled here. A saved
    // designation never gets deleted on timeout, load or conflict.
    if (!switching.WasAssigned&&(switching.Phase==PersonalStorageHud::SwitchPhase::Claiming||
        switching.Phase==PersonalStorageHud::SwitchPhase::Closing)&&World::Exists()&&
        World::Get().GetTransport().IsOnline())
        SendPoint(ActivateRequest::PersonalRelease,switching.Point);
    switching={};
}
}
void ResetSession() noexcept
{
    switching={};pendingAccess={};pointOwners.clear();announced=false;menuPoint=0;personalMenuSeen=false;rentalBed=0;closingOccupied=0;hudFrame.store(0);indicatorMode.store(0);
}
void OnOwner(const NotifyActivate& message) noexcept
{
    if (!World::Exists()||!World::Get().GetTransport().IsOnline()||
        message.WorkbenchOp!=NotifyActivate::PersonalOwner||!message.Id) return;
    if (message.ActivatorId) pointOwners.insert_or_assign(message.Id,message.ActivatorId);
    else pointOwners.erase(message.Id);
}
TESObjectREFR* Storage() noexcept
{
    return NativeTrade::Resolve(NativeTrade::PersonalRef,NativeTrade::PersonalBase);
}
std::optional<bool> Assigned(TESObjectREFR* point) noexcept
{
    if (!Ready()||!point||point->IsTemporary()||point->IsDeleted()||
        !point->baseForm||point->baseForm->formType!=FormType::Container||
        NativeTrade::IsServiceContainer(point)) return {};
    auto* list=Bindings();
    const auto has=World::Get().ctx().at<PapyrusService>().Get("FormList","HasForm");
    if (!list||!has) return {};
    return PapyrusFunction<bool,BGSListForm,TESForm*>(has)(list,point);
}
bool SetAssigned(TESObjectREFR* point,bool assigned) noexcept
{
    const auto before=Assigned(point);
    if (!before) return false;
    if (*before==assigned) return true;
    if (assigned&&(!Storage()||!World::Get().ctx().at<ObjectService>().CanAssignPersonalStorage(point))) return false;
    auto* list=Bindings();
    const auto change=World::Get().ctx().at<PapyrusService>().Get("FormList",assigned?"AddForm":"RemoveAddedForm");
    if (!list||!change) return false;
    // Only the native FormList changes. No inventory operation is issued
    // on either the visible common chest or the persistent personal stock.
    const PapyrusFunction<void,BGSListForm,TESForm*> changeBinding(change);
    changeBinding(list,point);
    const bool confirmed=Assigned(point)==std::optional<bool>{assigned};
    RuntimeDiagnostics::RecordLazy("personal_assignment",[&]{return fmt::format(
        "form={} requested={} confirmed={}",point->formID,assigned,confirmed);});
    return confirmed;
}
namespace
{
bool OpenPersonal(TESObjectREFR* point,uint32_t bed) noexcept
{
    auto* storage=Storage();
    auto* open=NativeTrade::Address<void(const TESObjectREFR*,int32_t)>(51140);
    if (!storage||!NativeTrade::ReadyPlayer()||!open||
        !NativeTrade::Address<uint32_t>(405962)||!storage->GetHandle().handle.iBits)
    {
        Utils::ShowHudMessage("Личное хранилище недоступно; содержимое сохранено.");
        return true;
    }
    menuPoint=point->formID;
    personalMenuSeen=false;
    rentalBed=bed;
    open(storage,0);
    RuntimeDiagnostics::RecordLazy("personal_menu_requested",[&]{return fmt::format(
        "point={} bed={} target={}",menuPoint,bed,storage->formID);});
    return true;
}
}
bool TryActivate(TESObjectREFR* point) noexcept
{
    if (!Ready()) return false;
    CancelSwitch();
    pendingAccess={};
    if (!point||!point->baseForm||point->baseForm->formType!=FormType::Container) return false;
    AnnounceSaved();
    auto& objects=World::Get().ctx().at<ObjectService>();
    // The automatic rental is an individual access, not an exclusive claim.
    if (auto* bed=objects.FindRentalBed(point)) return OpenPersonal(point,bed->formID);
    if (Occupied(point->formID))
    {
        Utils::ShowHudMessage("Это личное хранилище другого игрока.");
        return true;
    }
    if (Assigned(point)!=std::optional<bool>{true}||!objects.CanAssignPersonalStorage(point)) return false;
    // An ESS designation is not proof of the current live owner.
    // Wait for the existing server claim response before opening; no
    // mutation of the conflicting saved binding or stock.
    if (World::Get().GetTransport().IsOnline()&&!Owner(point->formID))
    {
        auto* cell=point->GetParentCellEx();
        if (cell&&NativeTrade::ReadyPlayer()&&SendPoint(ActivateRequest::PersonalClaim,point->formID))
            pendingAccess={point->formID,cell->formID,std::chrono::steady_clock::now()+std::chrono::seconds(3)};
        else Utils::ShowHudMessage("Личное назначение не подтверждено.");
        return true;
    }
    return OpenPersonal(point,0);
}
TESObjectREFR* MenuPoint() noexcept
{
    if (!Ready()) return nullptr;
    auto* ui=UI::Get();
    auto* handle=NativeTrade::Address<uint32_t>(405962);
    auto* storage=Storage();
    if (!ui||!handle||!*handle||!storage||!ui->GetMenuOpen(BSFixedString("ContainerMenu"))||
        TESObjectREFR::GetByHandle(*handle)!=storage)
    {
        // A menu-open request is asynchronous. Do not lose the origin
        // before ContainerMenu actually appears.
        if (personalMenuSeen) {menuPoint=0;personalMenuSeen=false;rentalBed=0;}
        return nullptr;
    }
    if(!personalMenuSeen)RuntimeDiagnostics::RecordLazy("personal_menu_observed",[&]{return fmt::format(
        "point={} bed={} target={}",menuPoint,rentalBed,storage->formID);});
    personalMenuSeen=true;
    auto* point=menuPoint?Cast<TESObjectREFR>(TESForm::GetById(menuPoint)):nullptr;
    return !rentalBed&&Assigned(point)==std::optional<bool>{true}?point:nullptr;
}

namespace
{
using namespace PersonalStorageHud;
struct MenuCursor {uint32_t Pad;float X,Y,SafeX,SafeY,Width,Height;};
std::optional<Point> Cursor() noexcept
{
    auto** singleton=NativeTrade::Address<MenuCursor*>(403551);
    const auto* cursor=singleton?*singleton:nullptr;
    if (!cursor||!(cursor->Width>0)||!(cursor->Height>0)) return {};
    Point p{cursor->X/cursor->Width,cursor->Y/cursor->Height};
    return Valid(p)?std::optional<Point>{p}:std::nullopt;
}
TESObjectREFR* CurrentPoint() noexcept
{
    if (!Ready()||World::Get().GetOverlayService().GetActive()) return nullptr;
    auto* ui=UI::Get();
    auto* handle=NativeTrade::Address<uint32_t>(405962);
    if (!ui||!handle||!*handle||!ui->GetMenuOpen(BSFixedString("ContainerMenu"))||
        ui->GetMenuOpen(BSFixedString("Quantity Menu"))||ui->GetMenuOpen(BSFixedString("MessageBoxMenu"))||
        ui->GetMenuOpen(BSFixedString("Journal Menu"))) return nullptr;
    auto* target=TESObjectREFR::GetByHandle(*handle);
    if (target&&target==Storage()) return MenuPoint();
    return target&&!NativeTrade::IsServiceContainer(target)?target:nullptr;
}
void AdvanceAccess() noexcept
{
    if (!pendingAccess.Point) return;
    const auto request=pendingAccess;
    auto* point=Cast<TESObjectREFR>(TESForm::GetById(request.Point));
    auto* player=PlayerCharacter::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    const bool online=World::Get().GetTransport().IsOnline();
    const auto owner=online?Owner(request.Point):0;
    const auto action=PersonalStorageHud::DecideAccess(
        point&&cell&&cell->formID==request.Cell&&NativeTrade::ReadyPlayer()&&
            !World::Get().GetOverlayService().GetActive()&&Assigned(point)==std::optional<bool>{true}&&
            World::Get().ctx().at<ObjectService>().CanAssignPersonalStorage(point),
        online,owner,World::Get().GetTransport().GetLocalPlayerId(),
        std::chrono::steady_clock::now()>=request.Deadline);
    if (action==AccessAction::Wait) return;
    pendingAccess={};
    if (action==AccessAction::Open) OpenPersonal(point,0);
    else if (action==AccessAction::Busy) Utils::ShowHudMessage("Это личное хранилище другого игрока.");
    else if (action==AccessAction::Cancel) Utils::ShowHudMessage("Личное назначение не подтверждено.");
}
// If a late live claim arrives while the original chest was already
// open, close that exact menu once. Neither inventory is ever touched.
// An automatic rental is exempt even when the point is shared by renters.
// The common-storage indicator and the toggle describe the same native
// point during one UpdateHud call. Share its eligibility and refusal
// reason within that call only. Real input/mutations revalidate normally.
struct MenuEligibility
{
    TESObjectREFR* CheckedPoint{};
    const char* Reason{};
    bool Eligible{};

    bool Check(TESObjectREFR* point,const char** reason=nullptr) noexcept
    {
        if (!point) return false;
        if (CheckedPoint!=point)
        {
            CheckedPoint=point;
            Eligible=World::Get().ctx().at<ObjectService>().CanAssignPersonalStorage(point,&Reason);
        }
        if (reason) *reason=Reason;
        return Eligible;
    }
};

void ObserveMenuIndicator(MenuEligibility& eligibility) noexcept
{
    indicatorMode.store(Hidden);
    auto* ui=UI::Get();
    auto* handle=NativeTrade::Address<uint32_t>(405962);
    auto* target=ui&&handle&&*handle&&ui->GetMenuOpen(BSFixedString("ContainerMenu"))?
        TESObjectREFR::GetByHandle(*handle):nullptr;
    if (!target) {closingOccupied=0;return;}
    auto* storage=Storage();
    const bool personal=storage&&target==storage&&menuPoint;
    auto* point=personal?Cast<TESObjectREFR>(TESForm::GetById(menuPoint)):target;
    if (!point||NativeTrade::IsServiceContainer(point)) return;
    if (personal) personalMenuSeen=true;
    const bool rented=personal&&rentalBed;
    const bool rentalValid=rented&&World::Get().ctx().at<ObjectService>().HasRentalBedAccess(
        Cast<TESObjectREFR>(TESForm::GetById(rentalBed)));
    const auto access=PersonalStorageHud::MenuAccess(rented,rentalValid,Occupied(point->formID));
    if (access==MenuAccessAction::Rental) {closingOccupied=0;indicatorMode.store(Personal);return;}
    if (access!=MenuAccessAction::Normal)
    {
        // Native ClearRoom restores the bed owner. Close just this open
        // view after any quantity dialog, without touching either stock.
        if (closingOccupied!=point->formID&&!ui->GetMenuOpen(BSFixedString("Quantity Menu"))&&
            !ui->GetMenuOpen(BSFixedString("MessageBoxMenu")))
        {
            auto** queue=NativeTrade::Address<void*>(400445);
            auto* add=NativeTrade::Address<void(void*,const BSFixedString&,uint32_t,void*)>(13631);
            if (queue&&*queue&&add)
            {
                closingOccupied=point->formID;
                add(*queue,BSFixedString("ContainerMenu"),UIMessage::kHide,nullptr);
                Utils::ShowHudMessage(access==MenuAccessAction::Expired?
                    "Право аренды больше не действует; личное имущество сохранено.":
                    "Это личное хранилище другого игрока.");
            }
        }
        return;
    }
    closingOccupied=0;
    if (personal) indicatorMode.store(Personal);
    else if (eligibility.Check(point))
        indicatorMode.store(Common);
}
void Toggle(uint64_t expected) noexcept
{
    if (!expected||hudFrame.load()!=expected||!Ready()) return;
    auto* point=CurrentPoint();
    if (!point||point->formID!=hudPoint||
        !World::Get().ctx().at<ObjectService>().CanAssignPersonalStorage(point)) return;
    const auto assigned=Assigned(point);
    const auto mode=static_cast<uint32_t>(expected);
    if (!assigned||mode!=(*assigned?Personal:Common)||Occupied(point->formID)) return;
    if (switching.Phase!=SwitchPhase::Idle) return;
    auto* stock=Storage();
    auto* cell=point->GetParentCellEx();
    auto* from=*assigned?stock:point;
    auto* to=*assigned?point:stock;
    auto** queue=NativeTrade::Address<void*>(400445);
    auto* add=NativeTrade::Address<void(void*,const BSFixedString&,uint32_t,void*)>(13631);
    auto* open=NativeTrade::Address<void(const TESObjectREFR*,int32_t)>(51140);
    auto* handle=NativeTrade::Address<uint32_t>(405962);
    if (!stock||!cell||!from||!to||!to->GetHandle().handle.iBits||
        !queue||!*queue||!add||!open||!handle||TESObjectREFR::GetByHandle(*handle)!=from) return;
    // Do not change the FormList until the previous native menu has
    // actually gone away; its displayed rows still belong to "from".
    const bool claim=!*assigned&&World::Get().GetTransport().IsOnline();
    switching={point->formID,cell->formID,from->formID,to->formID,*assigned,
        claim?SwitchPhase::Claiming:SwitchPhase::Closing,std::chrono::steady_clock::now()+std::chrono::seconds(3)};
    hudFrame.store(0);
    if (claim)
    {
        if (!SendPoint(ActivateRequest::PersonalClaim,point->formID)) CancelSwitch();
        return;
    }
    add(*queue,BSFixedString("ContainerMenu"),UIMessage::kHide,nullptr);
}
// Rebuild the native menu once after observed close, using the existing
// open function. Never write the global target handle, fake inventory
// rows or alter inventory in order to change the view.
void AdvanceSwitch() noexcept
{
    if (switching.Phase==SwitchPhase::Idle) return;
    const auto pending=switching;
    auto* ui=UI::Get();
    auto* player=PlayerCharacter::Get();
    auto* point=Cast<TESObjectREFR>(TESForm::GetById(pending.Point));
    auto* cell=player?player->GetParentCellEx():nullptr;
    auto* handle=NativeTrade::Address<uint32_t>(405962);
    auto* visible=ui&&handle&&*handle&&ui->GetMenuOpen(BSFixedString("ContainerMenu"))?
        TESObjectREFR::GetByHandle(*handle):nullptr;
    const bool menuOpen=ui&&ui->GetMenuOpen(BSFixedString("ContainerMenu"));
    const bool valid=ui&&player&&cell&&cell->formID==pending.Cell&&point&&
        !World::Get().GetOverlayService().GetActive()&&
        World::Get().ctx().at<ObjectService>().CanAssignPersonalStorage(point);
    if (pending.Phase==SwitchPhase::Claiming)
    {
        if (!valid||!menuOpen||!visible||visible->formID!=pending.OldTarget||
            Occupied(pending.Point)||std::chrono::steady_clock::now()>=pending.Deadline||
            !World::Get().GetTransport().IsOnline())
        {
            CancelSwitch();Utils::ShowHudMessage("Личное назначение не подтверждено.");return;
        }
        if (Owner(pending.Point)!=World::Get().GetTransport().GetLocalPlayerId()) return;
        auto** queue=NativeTrade::Address<void*>(400445);
        auto* add=NativeTrade::Address<void(void*,const BSFixedString&,uint32_t,void*)>(13631);
        if (!queue||!*queue||!add) {CancelSwitch();return;}
        switching.Phase=SwitchPhase::Closing;
        switching.Deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        add(*queue,BSFixedString("ContainerMenu"),UIMessage::kHide,nullptr);
        return;
    }
    const bool online=World::Get().GetTransport().IsOnline();
    const auto owner=online?Owner(pending.Point):0;
    const bool access=SwitchAccess(pending.WasAssigned,online,owner,
        World::Get().GetTransport().GetLocalPlayerId());
    const auto decision=DecideSwitch(pending.Phase,valid&&access,menuOpen,visible?visible->formID:0,
        pending.OldTarget,pending.NewTarget,!menuOpen&&NativeTrade::ReadyPlayer(),
        std::chrono::steady_clock::now()>=pending.Deadline);
    if (decision==SwitchAction::Wait) return;
    if (decision==SwitchAction::Cancel)
    {
        CancelSwitch();
        if (valid) Utils::ShowHudMessage(pending.Phase==SwitchPhase::Opening?
            "Режим изменён; не удалось автоматически обновить меню.":
            "Не удалось переключить режим сундука.");
        return;
    }
    if (decision==SwitchAction::Complete)
    {
        switching={};return;
    }
    // Closed, still the same point/cell and no other menu blocks the
    // normal open. Revalidate actual designation and resolved target.
    auto* target=pending.WasAssigned?point:Storage();
    auto* open=NativeTrade::Address<void(const TESObjectREFR*,int32_t)>(51140);
    if (!target||target->formID!=pending.NewTarget||!target->GetHandle().handle.iBits||!open||
        Assigned(point)!=std::optional<bool>{pending.WasAssigned}||
        !SetAssigned(point,!pending.WasAssigned))
    {
        CancelSwitch();
        Utils::ShowHudMessage("Не удалось изменить назначение сундука.");
        return;
    }
    if (pending.WasAssigned&&World::Get().GetTransport().IsOnline())
        SendPoint(ActivateRequest::PersonalRelease,pending.Point);
    menuPoint=pending.WasAssigned?0:pending.Point;
    personalMenuSeen=false;
    rentalBed=0;
    switching.Phase=SwitchPhase::Opening;
    switching.Deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    open(target,0);
}
using MessageFn=UI_MESSAGE_RESULTS(IMenu*,UIMessage&);
MessageFn* previousMessage{};
void** guardedTable{};
Press press;
uint64_t ClickFrame(uint64_t frame) noexcept
{
    // A visible snapshot can precede a native menu/target change by one
    // update. Do not steal a click from the new menu or a modal dialog.
    if (!frame||!Ready()) return 0;
    auto* point=CurrentPoint();
    return point&&point->formID==hudPoint&&hudFrame.load()==frame?frame:0;
}
UI_MESSAGE_RESULTS ChestMessage(IMenu* menu,UIMessage& message)
{
    if (message.eType==UIMessage::kHide||message.eType==UIMessage::kForceHide||
        message.eType==UIMessage::kShow||message.eType==UIMessage::kReshow)
    {
        hudFrame.store(0);indicatorMode.store(0);press={};
    }
    const auto frame=hudFrame.load();
    if ((frame||press.Captured)&&message.eType==UIMessage::kScaleformEvent&&message.data)
    {
        // Retained AE GFxMouseEvent offsets from the donor input hook.
        const void* event{};
        std::memcpy(&event,static_cast<const char*>(message.data)+0x10,sizeof(event));
        if (event)
        {
            uint32_t type{};std::memcpy(&type,event,sizeof(type));
            if (type==2||type==3)
            {
                uint32_t button{};std::memcpy(&button,static_cast<const char*>(event)+0x10,sizeof(button));
                if (!button)
                {
                    const auto clickFrame=ClickFrame(frame);
                    const auto p=Cursor().value_or(Point{-1,-1});
                    if (type==2&&press.Down(clickFrame,p)) return UI_MESSAGE_RESULTS::kHandled;
                    if (type==3)
                    {
                        bool toggle=false;
                        if (press.Up(clickFrame,p,toggle))
                        {
                            if (toggle&&World::Exists())
                                World::Get().GetRunner().Queue([frame]{Toggle(frame);});
                            return UI_MESSAGE_RESULTS::kHandled;
                        }
                    }
                }
            }
        }
    }
    return previousMessage(menu,message);
}
bool GuardHud() noexcept
{
    auto** table=NativeTrade::Address<void*>(215061);
    if (!table) return false;
    if (guardedTable) return guardedTable==table&&table[4]==reinterpret_cast<void*>(&ChestMessage);
    MEMORY_BASIC_INFORMATION info{};
    if (!table[4]||!VirtualQuery(table[4],&info,sizeof(info))||info.State!=MEM_COMMIT||
        (info.Protect&(PAGE_GUARD|PAGE_NOACCESS))) return false;
    const auto prot=info.Protect&0xff;
    if (prot!=PAGE_EXECUTE&&prot!=PAGE_EXECUTE_READ&&prot!=PAGE_EXECUTE_READWRITE&&prot!=PAGE_EXECUTE_WRITECOPY)
        return false;
    DWORD prior{};
    if (!VirtualProtect(table+4,sizeof(void*),PAGE_READWRITE,&prior)) return false;
    previousMessage=reinterpret_cast<MessageFn*>(table[4]);
    InterlockedExchangePointer(table+4,reinterpret_cast<void*>(&ChestMessage));
    guardedTable=table;
    DWORD unused{};VirtualProtect(table+4,sizeof(void*),prior,&unused);
    return true;
}
}
namespace
{
void ReportPersonalHud(TESObjectREFR* point,const char* reason) noexcept
{
    auto& recorder=RuntimeDiagnostics::Recorder();
    if(!recorder.Accepting())return;
    static uint64_t capture{};
    static uint32_t lastForm{};
    static const char* lastReason{};
    if(capture!=recorder.Id()){capture=recorder.Id();lastForm=0;lastReason=nullptr;}
    auto* ui=UI::Get();
    if(!ui||!ui->GetMenuOpen(BSFixedString("ContainerMenu")))
    {lastForm=0;lastReason=nullptr;return;}
    // If CurrentPoint refused, retain the actual visible native target,
    // where available, to distinguish a protected/rental/menu target.
    if(!point)
    {
        auto* handle=NativeTrade::Address<uint32_t>(405962);
        if(handle&&*handle)point=TESObjectREFR::GetByHandle(*handle);
    }
    const auto form=point?point->formID:0;
    if(lastForm==form&&lastReason&&std::strcmp(lastReason,reason)==0)return;
    lastForm=form;lastReason=reason;
    auto* cell=point?point->GetParentCellEx():nullptr;
    RuntimeDiagnostics::RecordLazy("personal_hud_state",[&]{return fmt::format(
        "form={} cell={} reason={}",form,cell?cell->formID:0,reason);});
}
}

void UpdateHud() noexcept
{
    if (!Ready())
    {
        switching={};pendingAccess={};menuPoint=0;personalMenuSeen=false;rentalBed=0;hudPoint=0;closingOccupied=0;hudFrame.store(0);indicatorMode.store(0);return;
    }
    if (!World::Get().GetTransport().IsOnline())
    {pointOwners.clear();announced=false;}
    else AnnounceSaved();
    AdvanceAccess();
    AdvanceSwitch();
    MenuEligibility eligibility;
    ObserveMenuIndicator(eligibility);
    if (switching.Phase!=SwitchPhase::Idle)
    {hudFrame.store(0);return;}
    // Observe personal menu closure even when no ContainerMenu is open.
    if (personalMenuSeen) (void)MenuPoint();
    auto* point=CurrentPoint();
    const char* reason="menu_target_unavailable_or_excluded";
    bool available=false;
    if(point)
    {
        if(Occupied(point->formID))reason="claimed_by_peer";
        else if(eligibility.Check(point,&reason))
        {
            if(!Storage())reason="personal_storage_unavailable";
            else if(!GuardHud())reason="container_input_hook_unavailable";
            else available=true;
        }
    }
    if(!available)
    {ReportPersonalHud(point,reason);hudPoint=0;hudFrame.store(0);return;}
    const auto assigned=Assigned(point);
    if(!assigned)
    {ReportPersonalHud(point,"personal_binding_unavailable");hudPoint=0;hudFrame.store(0);return;}
    // Cursor coordinates are needed only to accept an actual mouse click.
    // Do not hide the control just because the cursor has not yet been
    // positioned/initialized. ChestMessage still validates each click.
    if(RuntimeDiagnostics::Recorder().Accepting())
        ReportPersonalHud(point,Cursor()?"visible":"visible_cursor_unavailable");
    const auto mode=*assigned?Personal:Common;
    const auto last=hudFrame.load();
    hovered.store(Hit(Cursor().value_or(Point{-1,-1})));
    if (hudPoint==point->formID&&last&&static_cast<uint32_t>(last)==mode) return;
    hudPoint=point->formID;
    if (!++hudGeneration) ++hudGeneration;
    hudFrame.store((uint64_t(hudGeneration)<<32)|mode);
}
bool Hovered() noexcept {return hovered.load();}
void QueueToggle() noexcept
{
    const auto frame=hudFrame.load();
    if (frame && World::Exists())
        World::Get().GetRunner().Queue([frame]{if (ClickFrame(frame)) Toggle(frame);});
}
uint32_t HudMode() noexcept {return static_cast<uint32_t>(hudFrame.load());}
uint32_t IndicatorMode() noexcept {return indicatorMode.load();}

}
