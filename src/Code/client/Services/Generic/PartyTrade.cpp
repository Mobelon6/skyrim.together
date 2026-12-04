#include <TiltedOnlinePCH.h>
#include <World.h>
#include <Services/OverlayService.h>
#include <Services/OverlayClient.h>
#include <Services/PapyrusService.h>
#include <Services/CampaignAccess.h>
#include <Services/NativeTrade.h>
#include <Games/Overrides.h>
#include <VersionDb.h>
#include <Games/GrabbedReference.h>
#include <atomic>
#include <cstdlib>
#include <cmath>
#include <TradeLedger.h>
#include <LiveDropHistory.h>
#include <LiveDropEss.h>
#include <LiveDropMotion.h>
#include <RescuePotionPolicy.h>
#include <Misc/InventoryEntry.h>
#include <HomeEstateConstruction.h>
#include <HomeLumber.h>
#include <HomeChestHud.h>
#include <HomeInn.h>
#include <Services/InnRentalClient.h>
#include <Services/CityHomeClient.h>
#include <Services/Workbench.h>
#include <Services/PartyService.h>
#include <Services/PlayerService.h>
#include <Messages/RequestCoopInteraction.h>
#include <OverlayApp.hpp>
#include <include/cef_parser.h>
#include <Messages/RequestPartyTrade.h>
#include <Messages/NotifyPartyTrade.h>
#include <PlayerCharacter.h>
#include <Forms/TESGlobal.h>
#include <Games/TES.h>
#include <ExtraData/ExtraContainerChanges.h>
#include <Services/HomeInventory.h>
#include <Services/HomeProjection.h>
#include <Services/HomeInstance.h>
#include <Services/HomeActorProtection.h>
#include <Services/HomePlacementClient.h>
#include <Services/LiveDropClient.h>
#include <mutex>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>
#include <Structs/GridCellCoords.h>
#include <Forms/TESFaction.h>
#include <Forms/TESNPC.h>
#include <ExtraData/ExtraCount.h>
#include <ExtraData/ExtraHealth.h>
#include <ExtraData/ExtraCharge.h>
#include <ExtraData/ExtraSoul.h>
#include <ExtraData/ExtraEnchantment.h>
#include <ExtraData/ExtraPoison.h>
#include <ExtraData/ExtraTextDisplayData.h>
#include <Components/TESContainer.h>
#include <Forms/EnchantmentItem.h>
#include <Forms/AlchemyItem.h>
#include <Forms/ActorValueInfo.h>
#include <InventoryEvidence.h>
#include <Games/Memory.h>
#include <Games/BGSCreatedObjectManager.h>
#include <Magic/EffectItem.h>
#include <Games/ActorExtension.h>
#include <Utils.h>
#include <Interface/UI.h>
#include <Interface/IMenu.h>
#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <set>

namespace
{
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
struct Wallet
{
    TESGlobal* fields[4]{};
    const void* setter{};
    bool Load(World& world)
    {
        auto* plugin=ModManager::Get()->GetByName("SkyrimCoopTrade.esp");
        if (!plugin || !plugin->IsLoaded()) return false;
        for (unsigned i=0;i<4;++i)
        {
            auto* f=TESForm::GetById(plugin->GetFormId(0x800+i));
            if (!f || static_cast<unsigned>(f->formType)!=9) return false;
            fields[i]=static_cast<TESGlobal*>(f);
            const auto value=fields[i]->f;
            const auto limit=i==2?1048575.f:i==3?16777214.f:4194303.f;
            if (!std::isfinite(value) || value<0 || value>limit || std::floor(value)!=value) return false;
        }
        if (!Stream() && Cursor()) return false;
        setter=world.ctx().at<PapyrusService>().Get("GlobalVariable","SetValue");
        return setter!=nullptr;
    }
    uint64_t Stream() const {return uint64_t(fields[0]->f) | (uint64_t(fields[1]->f)<<22) | (uint64_t(fields[2]->f)<<44);}
    uint32_t Cursor() const {return static_cast<uint32_t>(fields[3]->f);}
    bool Write(uint64_t stream, uint32_t cursor)
    {
        PapyrusFunction<void,TESGlobal,float> set(setter);
        if (!Stream()) for (unsigned i=0;i<3;++i) set(fields[i],float((stream>>(22*i))&0x3FFFFF));
        set(fields[3],float(cursor));
        return Stream()==stream && Cursor()==cursor;
    }
};
uint32_t session{},peer{};
bool tradeOpen{}, ownsUI{}, dirty{}, receiptFailure{}, walletReady{};
bool receiptFailureCampaign{};
uint64_t readyStream{};
uint32_t readyCursor{};
uint32_t lastConflict=UINT32_MAX;
std::string partner;
Clock::time_point pollAt{};
using LocalItem=std::pair<uint32_t,std::string>;
using LocalStock=std::map<LocalItem,int>;
LocalStock buffer,incomingStock;
struct StockReceipt { uint32_t Player{}, Cursor{}; };
StockReceipt stockReceipt;
uint32_t stockRemaining{};
bool stockComplete{}, nativeRequested{}, nativeOpened{};
bool shadowCleanupPending=true;
Clock::time_point cleanupRetry{};
Clock::time_point nativeDeadline{};
struct NativeIntent { LocalItem Item; uint32_t Count; bool Take; };
std::deque<NativeIntent> nativeIntents;
bool nativeAwaiting{}, takeAllRegistered{};
Clock::time_point nativeReceiptDeadline{};
void ResetNativeIntents()
{
    nativeIntents.clear();
    nativeAwaiting=false;
    nativeReceiptDeadline={};
}
// Only a local scratch reference is passed to ContainerMenu; it is never a
// real escrow or a peer's actor. IDs are looked up anew, pointers are not retained.
std::atomic_uint32_t proxyId{}, nativeToken{}, sharedTarget{}, rescueFall{};
struct RescueRequest {uint32_t Peer{},Fall{};Clock::time_point Until{};};
RescueRequest rescueRequest;
// One native activation may wait briefly for an existing wallet refresh.
// This is an intent, not an item transaction or a server reservation.
struct PeerActivation {uint32_t Form{},Peer{},Fall{};Clock::time_point Until{};};
PeerActivation peerActivation;
struct RescueReceipt {uint64_t Stream{};uint32_t Cursor{},Fall{},Item{},Count{};int64_t Before{};uint32_t Session{};};
RescueReceipt rescueReceipt;
uint32_t sharedOpening{},innTarget{};
std::atomic_uint32_t estateOpening{};
bool innPending{};
Clock::time_point sharedOpenUntil{};
struct SharedSeedUpload
{
    GameId Item{};
    uint32_t Next{},Cursor{};
    uint64_t Stream{},Digest{};
    std::string Bytes;
};
SharedSeedUpload sharedSeed;
uint32_t sharedRevision{},sharedStockVersion{},sharedEligible{},sharedMode{};
uint32_t sharedPromptRevision{},sharedPromptVersion{},sharedExpectedRevision{};
bool sharedPrompt{},sharedSwitchPending{},sharedSwitchReply{},hudAvailable{};
Clock::time_point sharedSwitchDeadline{};
std::atomic_bool sharedControlsBlocked{};
std::atomic_uint32_t hudPhase{},hudToken{};
void ResetSharedHud()
{
    sharedRevision=sharedStockVersion=sharedEligible=sharedMode=0;
    sharedPromptRevision=sharedPromptVersion=sharedExpectedRevision=0;
    sharedPrompt=sharedSwitchPending=sharedSwitchReply=hudAvailable=false;
    sharedSwitchDeadline={};sharedControlsBlocked=false;hudPhase=0;hudToken=0;innTarget=0;
}
void CancelSharedOpen(){sharedOpening=0;estateOpening.store(0);innPending=false;sharedOpenUntil={};sharedSeed={};}
thread_local bool shadowMutation{};
struct ShadowWrite
{
    ScopedInventoryOverride suppressNetwork;
    ShadowWrite(){shadowMutation=true;}
    ~ShadowWrite(){shadowMutation=false;}
};
bool NativeEnabled()
{
    // Storage admission switch only; player-to-player exchange always
    // opens the original ContainerMenu, never the CEF inventory.
    if (CampaignAccess::Automatic()) return true;
    const auto* env=std::getenv("STM_NATIVE_TRADE");
    return env && std::string_view(env)=="1";
}
template<class T> T* Address(uint64_t id)
{
    return reinterpret_cast<T*>(VersionDb::Get().FindAddressById(id));
}
bool RescueEligible(TESForm* form)
{
    auto* potion=form?Cast<AlchemyItem>(form):nullptr;
    if(!potion)return false;
    // CommonLibSSE-NG AlchemyItem::data.flags at 0x13C; poison bit 17.
    uint32_t flags{};std::memcpy(&flags,reinterpret_cast<const char*>(potion)+0x13C,sizeof(flags));
    if(flags&(1u<<17))return false;
    auto* magic=Cast<MagicItem>(form);
    if(!magic)return false;
    for(const auto* effect:magic->listOfEffects)
    {
        const auto* setting=effect?effect->pEffectSetting:nullptr;
        if(setting&&RescuePotionPolicy::RestoresHealth(setting->primaryActorValue==ActorValueInfo::kHealth,
            setting->eArchetype==EffectArchetypes::ArchetypeID::kValueModifier,setting->flags,effect->data.fMagnitude))return true;
    }
    return false;
}
// StandardItemData (AE): descriptor @08, owner handle @10, virtual slots 4/6.
// Preserve the original UI's filtering and enable state everywhere else.
struct RescueItemRow {void* Vtable;InventoryEntry* Desc;uint32_t Owner;uint32_t Padding;};
using RescueFlagFn=uint32_t(RescueItemRow*);
using RescueEnabledFn=bool(RescueItemRow*);
RescueFlagFn* oldRescueFlag{};
RescueEnabledFn* oldRescueEnabled{};
void** rescueItemTable{};
bool HideRescueRow(RescueItemRow* row)
{
    if(!rescueFall.load()||!nativeToken.load()||!row)return false;
    auto* player=PlayerCharacter::Get();
    return player&&row->Owner==player->GetHandle().handle.iBits&&
        (!row->Desc||!row->Desc->pObject||!RescueEligible(TESForm::GetById(row->Desc->pObject->formID)));
}
uint32_t RescueFilterFlag(RescueItemRow* row){return HideRescueRow(row)?0:oldRescueFlag(row);}
bool RescueItemEnabled(RescueItemRow* row){return !HideRescueRow(row)&&oldRescueEnabled(row);}
bool GuardRescueRows()
{
    auto** table=Address<void*>(214924);
    if(!table)return false;
    if(rescueItemTable)return table==rescueItemTable&&table[4]==reinterpret_cast<void*>(&RescueFilterFlag)&&
        table[6]==reinterpret_cast<void*>(&RescueItemEnabled);
    for(auto slot:{4,6})
    {
        MEMORY_BASIC_INFORMATION info{};
        if(!table[slot]||!VirtualQuery(table[slot],&info,sizeof(info))||info.State!=MEM_COMMIT||
            (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
        const auto prot=info.Protect&0xff;
        if(prot!=PAGE_EXECUTE&&prot!=PAGE_EXECUTE_READ&&prot!=PAGE_EXECUTE_READWRITE&&prot!=PAGE_EXECUTE_WRITECOPY)return false;
    }
    DWORD prior{};
    if(!VirtualProtect(table+4,3*sizeof(void*),PAGE_READWRITE,&prior))return false;
    oldRescueFlag=reinterpret_cast<RescueFlagFn*>(table[4]);
    oldRescueEnabled=reinterpret_cast<RescueEnabledFn*>(table[6]);
    InterlockedExchangePointer(table+4,reinterpret_cast<void*>(&RescueFilterFlag));
    InterlockedExchangePointer(table+6,reinterpret_cast<void*>(&RescueItemEnabled));
    rescueItemTable=table;
    DWORD unused{};VirtualProtect(table+4,3*sizeof(void*),prior,&unused);
    return true;
}
TESObjectREFR* Proxy()
{
    auto* manager=ModManager::Get();
    auto* mod=manager?manager->GetByName("SkyrimCoopTrade.esp"):nullptr;
    if (!mod || !mod->IsLoaded()) return nullptr;
    const auto id=mod->GetFormId(0x812);
    proxyId.store(id);
    auto* object=Cast<TESObjectREFR>(TESForm::GetById(id));
    if (!object || object->IsDeleted() || !object->baseForm ||
        object->baseForm->formID!=mod->GetFormId(0x810)) return nullptr;
    return object;
}
TESObjectREFR* NativeTarget()
{
    const auto id=sharedTarget.load();
    if(!id)return Proxy();
    auto* ref=Cast<TESObjectREFR>(TESForm::GetById(id));
    auto* player=PlayerCharacter::Get();
    return ref&&player&&NativeTrade::IsSharedContainer(ref)&&!ref->IsDisabled()&&!ref->IsDeleted()&&
        ref->GetParentCellEx()==player->GetParentCellEx()?ref:nullptr;
}
bool NativeMenuOpen()
{
    if (VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0") return false;
    auto* ui=UI::Get();
    if (!ui || !ui->GetMenuOpen("ContainerMenu")) return false;
    auto* target=Address<uint32_t>(405962); // RE::ContainerMenu::GetTargetRefHandle, AE
    auto* object=NativeTarget();
    return target && object &&
        *target==object->GetHandle().handle.iBits && *target;
}
bool QueueContainerStockRefresh(TESObjectREFR& owner)
{
    // RE::InventoryUpdateData on AE, allocated and owned by UIMessageQueue.
    // A null item requests a list rebuild. A per-form update can refer to
    // an item that has no row yet (or no longer has one).
    struct InventoryUpdate
    {
        uint64_t base[2];
        uint32_t inventoryRef, padding;
        const TESBoundObject* item;
    };
    static_assert(sizeof(InventoryUpdate)==0x20 && offsetof(InventoryUpdate,item)==0x18);
    auto** queue=Address<void*>(400445);
    auto* create=Address<InventoryUpdate*(void*,const BSFixedString&)>(82169);
    auto* add=Address<void(void*,const BSFixedString&,uint32_t,void*)>(13631);
    const auto handle=owner.GetHandle().handle.iBits;
    if (!queue || !*queue || !create || !add || !handle) return false;
    auto* data=create(*queue,BSFixedString("InventoryUpdateData"));
    if (!data) return false;
    data->inventoryRef=handle;
    data->item=nullptr;
    add(*queue,BSFixedString("ContainerMenu"),UIMessage::kInventoryUpdate,data);
    return true;
}
// The AE MenuCursor singleton and fields match CommonLibSSE-NG's
// MenuCursor (403551; cursor 04/08, screen size 14/18).
struct ChestMenuCursor
{
    uint32_t Pad;
    float X,Y,SafeX,SafeY,Width,Height;
};
std::optional<HomeChestHud::Point> ChestCursor()
{
    if(VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0")return {};
    auto** singleton=Address<ChestMenuCursor*>(403551);
    const auto* cursor=singleton?*singleton:nullptr;
    if(!cursor||!(cursor->Width>0)||!(cursor->Height>0))return {};
    HomeChestHud::Point p{cursor->X/cursor->Width,cursor->Y/cursor->Height};
    return HomeChestHud::Valid(p)?std::optional{p}:std::nullopt;
}
using ContainerMessageFn=UI_MESSAGE_RESULTS(IMenu*,UIMessage&);
ContainerMessageFn* previousContainerMessage{};
void** guardedChestTable{};
HomeChestHud::Press chestPress;
UI_MESSAGE_RESULTS ContainerChestMessage(IMenu* menu,UIMessage& message)
{
    // BSUIScaleformData::scaleformEvent at 0x10. GFxEvent::type 00;
    // GFxMouseEvent::button 10. Only left down/up targeted at this menu.
    if((hudPhase.load()||chestPress.Captured)&&message.eType==UIMessage::kScaleformEvent&&message.data)
    {
        const void* event{};
        std::memcpy(&event,static_cast<const char*>(message.data)+0x10,sizeof(event));
        if(event)
        {
            uint32_t type{};std::memcpy(&type,event,sizeof(type));
            if(type==2||type==3)
            {
                uint32_t button{};std::memcpy(&button,static_cast<const char*>(event)+0x10,sizeof(button));
                if(button==0)
                {
                    const auto token=hudToken.load(),phase=hudPhase.load();
                    const auto point=ChestCursor().value_or(HomeChestHud::Point{-1,-1});
                    if(type==2&&token&&token==nativeToken.load()&&chestPress.Down(token,phase,point))
                        return UI_MESSAGE_RESULTS::kHandled;
                    if(type==3)
                    {
                        uint32_t action{};
                        if(chestPress.Up(token,phase,point,action))
                        {
                            if(action&&token==nativeToken.load()&&World::Exists())
                                World::Get().GetRunner().Queue([token,action]{
                                    World::Get().GetOverlayService().TradeAction(token,int(action),0,1);
                                });
                            return UI_MESSAGE_RESULTS::kHandled;
                        }
                    }
                }
            }
        }
    }
    return previousContainerMessage(menu,message);
}
bool GuardChestHud()
{
    // Same pinned ContainerMenu vtable as GuardTakeAll. ProcessMessage slot 04.
    auto** table=Address<void*>(215061);
    if(!table)return false;
    if(guardedChestTable)return table==guardedChestTable&&table[4]==reinterpret_cast<void*>(&ContainerChestMessage);
    MEMORY_BASIC_INFORMATION info{};
    if(!table[4]||!VirtualQuery(table[4],&info,sizeof(info))||info.State!=MEM_COMMIT||
        (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
    const auto prot=info.Protect&0xff;
    if(prot!=PAGE_EXECUTE&&prot!=PAGE_EXECUTE_READ&&prot!=PAGE_EXECUTE_READWRITE&&prot!=PAGE_EXECUTE_WRITECOPY)return false;
    DWORD prior{};
    if(!VirtualProtect(table+4,sizeof(void*),PAGE_READWRITE,&prior))return false;
    previousContainerMessage=reinterpret_cast<ContainerMessageFn*>(table[4]);
    InterlockedExchangePointer(table+4,reinterpret_cast<void*>(&ContainerChestMessage));
    guardedChestTable=table;
    DWORD unused{};VirtualProtect(table+4,sizeof(void*),prior,&unused);
    return true;
}
void ShowChestHud(OverlayService& overlay,uint32_t phase,uint32_t token)
{
    static uint32_t previousPhase{},previousToken{},previousHover{};
    const auto point=phase?ChestCursor():std::nullopt;
    if(!point)phase=HomeChestHud::Hidden;
    if(!phase)token=0;
    const auto hover=point?HomeChestHud::Hit(phase,*point):0;
    hudToken=token;hudPhase=phase;
    if(previousPhase==phase&&previousToken==token&&previousHover==hover)return;
    if(auto* app=overlay.GetOverlayApp())
    {
        auto args=CefListValue::Create();
        args->SetInt(0,phase);args->SetInt(1,token);args->SetInt(2,hover);
        app->ExecuteAsync("homeChestHud",args);
        previousPhase=phase;previousToken=token;previousHover=hover;
    }
}
void NativeHide()
{
    if (!NativeMenuOpen()) return;
    auto** singleton=Address<void*>(400445);
    using AddMessage=void(void*,const BSFixedString&,uint32_t,void*);
    auto* add=Address<AddMessage>(13631);
    if (singleton && *singleton && add) add(*singleton,BSFixedString("ContainerMenu"),3,nullptr);
}
// The normal Scaleform callback uses FxDelegateArgs, including for SkyUI.
// Interpose registration rather than guessing which low-level inventory
// calls the engine's bulk operation will use.
using Processor=FxDelegateHandler::CallbackProcessor;
using Callback=FxDelegateHandler::CallbackFn;
using AcceptFn=void(IMenu*,Processor*);
AcceptFn* previousContainerAccept{};
Callback* previousTakeAll{};
void** guardedContainerTable{};

void TakeAll(const FxDelegateArgs* args)
{
    const auto token=nativeToken.load();
    if (!token && !NativeMenuOpen())
    {
        if (previousTakeAll) previousTakeAll(args);
        return;
    }
    if (!token || rescueFall.load() || !World::Exists() || !args || args->GetArgCount()!=0 || sharedControlsBlocked.load()) return;
    World::Get().GetRunner().Queue([token]()
    {
        auto& world=World::Get();
        if (nativeToken.load()!=token || !world.GetTransport().IsOnline() ||
            !CampaignAccess::GameReady() || !NativeMenuOpen()) return;
        if (sharedControlsBlocked.load() || !stockComplete || dirty || nativeAwaiting || !nativeIntents.empty())
        {
            Utils::ShowHudMessage("Обмен обновляется. Повторите после завершения операции.");
            return;
        }
        // Capture only the displayed stock, not later deposits.
        for (const auto& [item,count]:buffer)
            if (count>0) nativeIntents.push_back({item,static_cast<uint32_t>(count),true});
    });
}
class TradeCallbackProcessor final : public Processor
{
public:
    explicit TradeCallbackProcessor(Processor& original):original(original){}
    void Process(const void* method,Callback* fn) override
    {
        // CommonLibSSE-NG GString: tagged DataDesc pointer at offset 0;
        // clear heap flags (2 bits), DataDesc::data at 0xC.
        uintptr_t desc{};
        if (method) std::memcpy(&desc,method,sizeof(desc));
        const auto* name=(desc&~uintptr_t(3)) ?
            reinterpret_cast<const char*>((desc&~uintptr_t(3))+0xC) : nullptr;
        if (name && std::strcmp(name,"TakeAllItems")==0 && fn && fn!=&TakeAll)
        {
            previousTakeAll=fn;
            original.Process(method,&TakeAll);
            if (nativeToken.load()) takeAllRegistered=true;
            return;
        }
        original.Process(method,fn);
    }
private:
    Processor& original;
};
void ContainerAccept(IMenu* menu,Processor* processor)
{
    if (!processor) {previousContainerAccept(menu,processor);return;}
    TradeCallbackProcessor wrapper(*processor);
    previousContainerAccept(menu,&wrapper);
}
bool GuardTakeAll()
{
    // VTABLE_ContainerMenu[0], AE 215061; FxDelegateHandler::Accept slot 1.
    auto** table=Address<void*>(215061);
    if (!table) return false;
    if (guardedContainerTable)
        return table==guardedContainerTable && table[1]==reinterpret_cast<void*>(&ContainerAccept);
    if (!table[1]) return false;
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(table[1],&info,sizeof(info)) || info.State!=MEM_COMMIT ||
        (info.Protect&(PAGE_GUARD|PAGE_NOACCESS))) return false;
    const auto prot=info.Protect&0xff;
    if (prot!=PAGE_EXECUTE && prot!=PAGE_EXECUTE_READ && prot!=PAGE_EXECUTE_READWRITE &&
        prot!=PAGE_EXECUTE_WRITECOPY) return false;
    DWORD prior{};
    if (!VirtualProtect(table+1,sizeof(void*),PAGE_READWRITE,&prior)) return false;
    previousContainerAccept=reinterpret_cast<AcceptFn*>(table[1]);
    InterlockedExchangePointer(table+1,reinterpret_cast<void*>(&ContainerAccept));
    guardedContainerTable=table;
    DWORD unused{};
    VirtualProtect(table+1,sizeof(void*),prior,&unused);
    return true;
}
using RemoveFn=BSPointerHandle<TESObjectREFR>*(TESObjectREFR*,BSPointerHandle<TESObjectREFR>*,
    TESBoundObject*,int32_t,ITEM_REMOVE_REASON,ExtraDataList*,TESObjectREFR*,const NiPoint3*,const NiPoint3*);
using AddFn=void(TESObjectREFR*,TESBoundObject*,ExtraDataList*,int32_t,TESObjectREFR*);
RemoveFn* previousPlayerRemove{};
AddFn* previousPlayerAdd{};
void** guardedPlayerTable{};
// TrueHUD's ConstructibleObjectMenu call site and Lau2_SKSEFunctions'
// 1.6.1170 story craft hook identify AE function 51369. Use the actual
// Windows unwind bounds, never a guessed byte range or recipe catalogue.
struct CraftFunctionRange {uintptr_t Begin{},End{};};
std::optional<CraftFunctionRange> CraftRange()
{
    if(VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0")return {};
    const auto address=reinterpret_cast<uintptr_t>(Address<void>(51369));
    DWORD64 image{};
    const auto* entry=address?RtlLookupFunctionEntry(address,&image,nullptr):nullptr;
    if(!entry||image!=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))||
        image+entry->BeginAddress!=address||entry->EndAddress<=entry->BeginAddress)return {};
    return CraftFunctionRange{address,image+entry->EndAddress};
}
bool InNativeConstructionCraft()
{
    const auto range=CraftRange();
    if(!range)return false;
    void* frames[32]{};
    const auto size=CaptureStackBackTrace(0,32,frames,nullptr);
    // Papyrus native removals nested under a crafting call are not COBJ
    // ingredient consumption (e.g. moving the hidden construction token).
    const auto papyrus=reinterpret_cast<uintptr_t>(Address<void>(104651));
    for(unsigned i=0;i<size;++i)
    {
        const auto ip=reinterpret_cast<uintptr_t>(frames[i]);
        if(ip>=range->Begin&&ip<range->End)return true;
        DWORD64 image{};
        const auto* entry=RtlLookupFunctionEntry(ip,&image,nullptr);
        if(papyrus&&entry&&image+entry->BeginAddress==papyrus)return false;
    }
    return false;
}
using CraftCounts=std::map<std::string,int64_t>;
std::optional<CraftCounts> CaptureCraftCounts(TESObjectREFR&,TESBoundObject&);
void RecordCraftDebit(uint64_t,TESObjectREFR&,TESBoundObject&,int64_t,
                      const std::optional<CraftCounts>&,int32_t) noexcept;
thread_local bool insideCraftDebit{};
BSPointerHandle<TESObjectREFR>* GuardPlayerRemove(TESObjectREFR* from,BSPointerHandle<TESObjectREFR>* result,
    TESBoundObject* item,int32_t count,ITEM_REMOVE_REASON reason,ExtraDataList* extra,TESObjectREFR* to,
    const NiPoint3* drop,const NiPoint3* rotate)
{
    if ((!to && reason==ITEM_REMOVE_REASON::kDropping &&
         HomePlacementClient::InterceptDrop(from,item,extra,count,drop,rotate)) ||
        NativeTrade::BlockRemove(from,to,item,count,extra))
    {
        if (result) result->handle.iBits=0;
        return result;
    }
    const auto lease=Workbench::MaterialObservationLease();
    if(!lease||insideCraftDebit||from!=PlayerCharacter::Get()||!item||count<=0||to||
        reason!=ITEM_REMOVE_REASON::kRemove||ScopedInventoryOverride::IsOverriden()||
        !InNativeConstructionCraft())
        return previousPlayerRemove(from,result,item,count,reason,extra,to,drop,rotate);
    const auto before=from->GetItemCountInInventory(item);
    std::optional<CraftCounts> variants;
    try{variants=CaptureCraftCounts(*from,*item);}catch(...){}
    struct Scope{Scope(){insideCraftDebit=true;}~Scope(){insideCraftDebit=false;}} scope;
    auto* out=previousPlayerRemove(from,result,item,count,reason,extra,to,drop,rotate);
    RecordCraftDebit(lease,*from,*item,before,variants,count);
    return out;
}
void GuardPlayerAdd(TESObjectREFR* to,TESBoundObject* item,ExtraDataList* extra,int32_t count,TESObjectREFR* from)
{
    if (NativeTrade::BlockAdd(to,from)) return;
    const auto lease=Workbench::MaterialObservationLease();
    const bool craft=lease&&to==PlayerCharacter::Get()&&!from&&item&&count>0&&
        !ScopedInventoryOverride::IsOverriden()&&InNativeConstructionCraft();
    previousPlayerAdd(to,item,extra,count,from);
    if(craft)Workbench::ObserveMaterialActivity(lease);
}
bool GuardPlayer(PlayerCharacter* player)
{
    // Actor overrides both TESObjectREFR virtuals. The existing reference
    // detours alone do not guarantee that the deposit path is intercepted.
    if (!player) return false;
    auto** table=*reinterpret_cast<void***>(player);
    if (!table) return false;
    if (guardedPlayerTable)
        return table==guardedPlayerTable && table[0x56]==reinterpret_cast<void*>(&GuardPlayerRemove) &&
            table[0x5A]==reinterpret_cast<void*>(&GuardPlayerAdd);
    if (!table[0x56] || !table[0x5A]) return false;
    DWORD prior{};
    if (!VirtualProtect(table+0x56,5*sizeof(void*),PAGE_READWRITE,&prior)) return false;
    previousPlayerRemove=reinterpret_cast<RemoveFn*>(table[0x56]);
    previousPlayerAdd=reinterpret_cast<AddFn*>(table[0x5A]);
    InterlockedExchangePointer(table+0x56,reinterpret_cast<void*>(&GuardPlayerRemove));
    InterlockedExchangePointer(table+0x5A,reinterpret_cast<void*>(&GuardPlayerAdd));
    guardedPlayerTable=table;
    DWORD unused{};
    VirtualProtect(table+0x56,5*sizeof(void*),prior,&unused);
    return true;
}
// Use the same static-form resolution as the existing diagnostic code,
// but no diagnostic sampling or network mod ID is required.
std::optional<TradeProperties::FormKey> PropertyKey(uint32_t form)
{
    std::vector<InventoryEvidence::PluginSlot> slots;
    if (auto* manager=ModManager::Get())
        for (const auto* mod:manager->mods)
        {
            if (!mod || !mod->IsLoaded()) continue;
            const auto* end=std::find(mod->filename,mod->filename+sizeof(mod->filename),'\0');
            if (end==mod->filename+sizeof(mod->filename)) continue;
            slots.push_back({mod->GetId(),mod->IsLite(),std::string(mod->filename,end)});
        }
    auto key=InventoryEvidence::Resolve(form,slots);
    if (!key) return {};
    TradeProperties::FormKey result{key->Plugin,key->Local};
    if (!result.Valid()) return {};
    return result;
}
TESForm* ResolvePropertyForm(const TradeProperties::FormKey& key)
{
    auto* manager=ModManager::Get();
    auto* mod=manager?manager->GetByName(key.Plugin.c_str()):nullptr;
    if (!key.Valid() || !mod || !mod->IsLoaded() || (mod->IsLite()&&key.Local>0xFFF)) return nullptr;
    auto id=mod->GetFormId(key.Local);
    auto resolved=PropertyKey(id);
    if (!resolved || resolved->Plugin!=key.Plugin || resolved->Local!=key.Local) return nullptr;
    return TESForm::GetById(id);
}
template<class T> T* PropertyForm(const TradeProperties::FormKey& key)
{
    return Cast<T>(ResolvePropertyForm(key));
}
// CommonLibSSE-NG ExtraOwnership: type 0x21, owner at 0x10, size 0x18.
// A static NPC base or faction, never a reference or a connection ID.
struct TradeOwnership : BSExtraData
{
    TESForm* Owner{};
};
static_assert(sizeof(TradeOwnership)==0x18);
constexpr auto OwnershipType=static_cast<ExtraDataType>(0x21);
bool SupportedOwner(const TESForm* owner)
{
    return owner && owner->formID!=7 && !owner->IsTemporary() && !owner->IsDeleted() &&
        (owner->formType==FormType::Npc || owner->formType==static_cast<FormType>(0x0B));
}
TESForm* PropertyOwner(const TradeProperties::FormKey& key)
{
    auto* owner=ResolvePropertyForm(key);
    return SupportedOwner(owner)?owner:nullptr;
}
// SKSE v2.2.8 GameExtraData.cpp: ExtraOwnership vtable, Steam 1.6.1170.
void** ResolveOwnershipTable()
{
    if (VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0") return nullptr;
    auto module=GetModuleHandleW(nullptr);
    if (!module) return nullptr;
    auto** table=reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(module)+0x01770830);
    const auto check=[module](const void* addr,bool executable,size_t bytes)
    {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(addr,&info,sizeof(info)) || info.AllocationBase!=module ||
            info.State!=MEM_COMMIT || (info.Protect&(PAGE_GUARD|PAGE_NOACCESS))) return false;
        const auto start=reinterpret_cast<uintptr_t>(addr);
        const auto end=reinterpret_cast<uintptr_t>(info.BaseAddress)+info.RegionSize;
        if (start>end || bytes>end-start) return false;
        const auto prot=info.Protect&0xff;
        if (executable) return prot==PAGE_EXECUTE || prot==PAGE_EXECUTE_READ ||
            prot==PAGE_EXECUTE_READWRITE || prot==PAGE_EXECUTE_WRITECOPY;
        return prot==PAGE_READONLY || prot==PAGE_READWRITE || prot==PAGE_WRITECOPY ||
            prot==PAGE_EXECUTE_READ || prot==PAGE_EXECUTE_READWRITE || prot==PAGE_EXECUTE_WRITECOPY;
    };
    return check(table,false,3*sizeof(void*)) && check(table[0],true,1) &&
        check(table[1],true,1) && check(table[2],true,1)?table:nullptr;
}
bool SetTradeOwner(ExtraDataList& list,const TradeProperties::FormKey& key)
{
    auto* owner=PropertyOwner(key);
    auto** table=ResolveOwnershipTable();
    if (!owner || !table || list.Contains(OwnershipType)) return false;
    auto* data=Memory::Allocate<TradeOwnership>();
    if (!data) return false;
    std::memset(static_cast<void*>(data),0,sizeof(*data));
    *reinterpret_cast<void***>(data)=table;
    data->Owner=owner;
    if (!list.Add(OwnershipType,data))
    {
        Memory::Free(data);return false;
    }
    return true;
}
// Base COED may contain ownership, rank/global and health. Do not infer
// a clean implicit stack from a base entry with unrepresented metadata.
bool UnambiguousBase(const TESObjectREFR& object,uint32_t id)
{
    if (const auto* base=object.GetContainer())
    {
        if (base->count && !base->entries) return false;
        for (uint32_t i=0;i<base->count;++i)
        {
            const auto* entry=base->entries[i];
            if (entry && entry->form && entry->form->formID==id && entry->data) return false;
        }
    }
    return true;
}
bool UnownedProxy(const TESObjectREFR& object)
{
    // CommonLibSSE-NG TESObjectREFR::GetOwner, AE 20194.
    if (VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0") return false;
    using GetOwner=TESForm*(const TESObjectREFR*);
    auto* owner=Address<GetOwner>(20194);
    return owner && !owner(&object);
}
// SKSE v2.2.8 GameExtraData.cpp/GameExtraData.h and GameBSExtraData.cpp:
// Steam 1.6.1170, ExtraTextDisplayData vtable RVA and native SetName.
// Do not use the obsolete absolute 0x1416244D0 from upstream STR.
struct NameApi
{
    void** Table{};
    using Setter=void(ExtraTextDisplayData*,const char*);
    Setter* Set{};
};
std::optional<NameApi> ResolveNameApi()
{
    if (VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0") return {};
    const auto module=GetModuleHandleW(nullptr);
    if (!module) return {};
    auto base=reinterpret_cast<uintptr_t>(module);
    auto** table=reinterpret_cast<void**>(base+0x01771390);
    auto* setter=reinterpret_cast<NameApi::Setter*>(base+0x00184230);
    const auto committed=[module](const void* addr,bool executable,size_t bytes)
    {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(addr,&info,sizeof(info)) || info.AllocationBase!=module ||
            info.State!=MEM_COMMIT || (info.Protect&(PAGE_GUARD|PAGE_NOACCESS))) return false;
        const auto start=reinterpret_cast<uintptr_t>(addr);
        const auto end=reinterpret_cast<uintptr_t>(info.BaseAddress)+info.RegionSize;
        if (start>end || bytes>end-start) return false;
        const auto prot=info.Protect&0xff;
        if (executable) return prot==PAGE_EXECUTE || prot==PAGE_EXECUTE_READ ||
            prot==PAGE_EXECUTE_READWRITE || prot==PAGE_EXECUTE_WRITECOPY;
        return prot==PAGE_READONLY || prot==PAGE_READWRITE || prot==PAGE_WRITECOPY ||
            prot==PAGE_EXECUTE_READ || prot==PAGE_EXECUTE_READWRITE || prot==PAGE_EXECUTE_WRITECOPY;
    };
    if (!committed(table,false,2*sizeof(void*)) ||
        !committed(table[0],true,1) || !committed(table[1],true,1) ||
        !committed(reinterpret_cast<void*>(setter),true,1)) return {};
    return NameApi{table,setter};
}
std::optional<std::string> ReadCustomName(const ExtraTextDisplayData& name)
{
    const auto api=ResolveNameApi();
    if (!api || *reinterpret_cast<void* const* const*>(&name)!=api->Table ||
        name.iOwnerInstance!=-2 || name.pDisplayNameText || name.pOwnerQuest ||
        !name.usCustomNameLength || name.usCustomNameLength>TradeProperties::MaxNameBytes ||
        !name.DisplayName.data) return {};
    // CommonLib: customNameLength excludes the generated temper suffix.
    std::string value;
    for (size_t i=0;i<name.usCustomNameLength;++i)
    {
        const char ch=name.DisplayName.data[i];
        if (!ch) return {};
        value+=ch;
    }
    if (!TradeProperties::ValidName(value)) return {};
    return value;
}
bool SetCustomName(ExtraDataList& list,const std::string& name)
{
    auto api=ResolveNameApi();
    if (!api || !TradeProperties::ValidName(name) ||
        list.Contains(ExtraDataType::TextDisplayData)) return false;
    auto* data=Memory::Allocate<ExtraTextDisplayData>();
    if (!data) return false;
    // Equivalent to SKSE BSExtraData::Create: game heap, zeroed storage,
    // engine vtable, default owner and temper factor, then native setter.
    std::memset(static_cast<void*>(data),0,sizeof(*data));
    *reinterpret_cast<void***>(data)=api->Table;
    data->iOwnerInstance=-1;
    data->fTemperFactor=1.f;
    api->Set(data,name.c_str());
    const auto actual=ReadCustomName(*data);
    if (!actual || *actual!=name || !list.Add(ExtraDataType::TextDisplayData,data))
    {
        if (data->DisplayName.data) data->DisplayName.Release();
        Memory::Free(data);
        return false;
    }
    return true;
}
std::optional<TradeProperties::CreatedEnchant> DescribeCreated(const EnchantmentItem& item)
{
    if ((item.formID>>24)!=0xFF) return {};
    TradeProperties::CreatedEnchant out;
    // The two existing STR constructors distinguish offensive and defensive.
    if (item.eCastingType==MagicSystem::CONSTANT_EFFECT && item.eDelivery==MagicSystem::SELF)
        out.Weapon=false;
    else if (item.eCastingType==MagicSystem::FIRE_AND_FORGET && item.eDelivery==MagicSystem::TOUCH)
        out.Weapon=true;
    else return {};
    out.Metadata={static_cast<uint32_t>(item.iCostOverride),static_cast<uint32_t>(item.iFlags),
        static_cast<uint32_t>(item.eCastingType),static_cast<uint32_t>(item.iChargeOverride),
        static_cast<uint32_t>(item.eDelivery),static_cast<uint32_t>(item.eSpellType),
        std::bit_cast<uint32_t>(item.fChargeTime)};
    if (item.pBaseEnchantment)
    {
        auto key=PropertyKey(item.pBaseEnchantment->formID);
        if (!key) return {};
        out.Base=*key;
    }
    if (item.pWornRestrictions)
    {
        auto key=PropertyKey(item.pWornRestrictions->formID);
        if (!key) return {};
        out.Restrictions=*key;
    }
    if (item.fullName.value.data)
    {
        const auto* text=item.fullName.value.data;
        for (size_t i=0;text[i];++i)
        {
            if (i>=TradeProperties::MaxNameBytes) return {};
            out.Name+=text[i];
        }
    }
    for (const auto* effect:item.listOfEffects)
    {
        // STR's constructor cannot preserve instance-level TESCondition.
        // Conditions on the static EffectSetting itself remain in its plugin.
        if (!effect || !effect->pEffectSetting || effect->Condition.pHead ||
            out.Effects.size()>=8 || effect->data.iArea<0 || effect->data.iDuration<0) return {};
        auto key=PropertyKey(effect->pEffectSetting->formID);
        if (!key) return {};
        out.Effects.push_back({*key,std::bit_cast<uint32_t>(effect->data.fMagnitude),
            static_cast<uint32_t>(effect->data.iArea),static_cast<uint32_t>(effect->data.iDuration),
            std::bit_cast<uint32_t>(effect->fRawCost)});
    }
    if (!out.Valid() || out.Encode().size()>3000) return {};
    return out;
}
bool CreatedAvailable(const TradeProperties::CreatedEnchant& value)
{
    if ((!value.Base.Empty()&&!PropertyForm<EnchantmentItem>(value.Base)) ||
        (!value.Restrictions.Empty()&&!PropertyForm<BGSListForm>(value.Restrictions))) return false;
    for (const auto& e:value.Effects)
        if (!PropertyForm<EffectSetting>(e.Setting)) return false;
    return true;
}
EnchantmentItem* RecreateEnchant(const TradeProperties::CreatedEnchant& value)
{
    if (!value.Valid() || !CreatedAvailable(value) || !BGSCreatedObjectManager::Get()) return nullptr;
    Inventory::EnchantmentData data;
    data.IsWeapon=value.Weapon;
    auto& mods=World::Get().GetModSystem();
    for (const auto& e:value.Effects)
    {
        auto* setting=PropertyForm<EffectSetting>(e.Setting);
        Inventory::EffectItem effect;
        if (!setting || !mods.GetServerModId(setting->formID,effect.EffectId) ||
            mods.GetGameId(effect.EffectId)!=setting->formID) return nullptr;
        effect.Magnitude=std::bit_cast<float>(e.Magnitude);
        effect.Area=static_cast<int32_t>(e.Area);effect.Duration=static_cast<int32_t>(e.Duration);
        effect.RawCost=std::bit_cast<float>(e.Cost);
        data.Effects.push_back(effect);
    }
    auto* enchant=EnchantmentItem::Create(data);
    auto restored=enchant?DescribeCreated(*enchant):std::nullopt;
    // Never mutate shared/deduplicated engine enchantment forms to force a match.
    return restored && restored->Encode()==value.Encode()?enchant:nullptr;
}
bool PropertiesAvailable(const TradeProperties::Values& value)
{
    return (!(value.Mask&value.HasEnchant) || (value.Created?CreatedAvailable(*value.Created):
        PropertyForm<EnchantmentItem>(value.Enchant)!=nullptr)) &&
        (!(value.Mask&value.HasPoison) || PropertyForm<AlchemyItem>(value.Poison)) &&
        (!(value.Mask&value.HasName) || ResolveNameApi().has_value()) &&
        (!(value.Mask&value.HasOwnership) || (PropertyOwner(value.Owner) && ResolveOwnershipTable()));
}
struct ObservedExtra { std::string Variant; int Count=1; };
std::optional<ObservedExtra> ReadExtra(ExtraDataList* list, bool ignoreRuntimeHavok = false)
{
    if (!list) return ObservedExtra{};
    TradeProperties::Values value;
    ObservedExtra out;
    bool valid=true,hasCount=false;
    list->lock.LockForRead();
    for (auto* data=list->data;data;data=data->next)
    {
        uint32_t bit=0;
        switch (data->GetType())
        {
        case static_cast<ExtraDataType>(0x01): // ExtraHavok owns engine physics pointers.
            if (!ignoreRuntimeHavok) valid=false;
            break;
        case ExtraDataType::Count:
            if (hasCount) valid=false;
            hasCount=true;out.Count=static_cast<ExtraCount*>(data)->count;
            break;
        case OwnershipType:
        {
            const auto* owner=static_cast<TradeOwnership*>(data)->Owner;
            if (!SupportedOwner(owner)) {valid=false;break;}
            auto key=PropertyKey(owner->formID);
            if (!key) {valid=false;break;}
            bit=value.HasOwnership;value.Owner=*key;
            break;
        }
        case ExtraDataType::Health:
            bit=value.HasHealth;value.Health=std::bit_cast<uint32_t>(static_cast<ExtraHealth*>(data)->fHealth);break;
        case ExtraDataType::Charge:
            bit=value.HasCharge;value.Charge=std::bit_cast<uint32_t>(static_cast<ExtraCharge*>(data)->fCharge);break;
        case ExtraDataType::Soul:
            bit=value.HasSoul;value.Soul=static_cast<uint32_t>(static_cast<ExtraSoul*>(data)->cSoul);break;
        case ExtraDataType::Enchantment:
        {
            auto* enchant=static_cast<ExtraEnchantment*>(data);
            if (!enchant->pEnchantment) {valid=false;break;}
            bit=value.HasEnchant;
            if ((enchant->pEnchantment->formID>>24)==0xFF)
            {
                auto created=DescribeCreated(*enchant->pEnchantment);
                if (!created || value.Created) {valid=false;break;}
                bit|=value.HasCreated;value.Created=std::move(*created);
            }
            else
            {
                auto key=PropertyKey(enchant->pEnchantment->formID);
                if (!key) {valid=false;break;}
                value.Enchant=*key;
            }
            value.EnchantCharge=enchant->usCharge;value.RemoveOnUnequip=enchant->bRemoveOnUnequip;
            break;
        }
        case ExtraDataType::Poison:
        {
            auto* poison=static_cast<ExtraPoison*>(data);
            auto key=poison->pPoison?PropertyKey(poison->pPoison->formID):std::nullopt;
            if (!key) {valid=false;break;}
            bit=value.HasPoison;value.Poison=*key;value.PoisonCount=poison->uiCount;
            break;
        }
        case ExtraDataType::TextDisplayData:
        {
            // Derived text is regenerated; quest/message-owned text is
            // never copied. Explicit names retain their exact original bytes.
            auto* name=static_cast<ExtraTextDisplayData*>(data);
            if (name->iOwnerInstance==-2)
            {
                auto custom=ReadCustomName(*name);
                if (!custom) {valid=false;break;}
                bit=value.HasName;value.Name=std::move(*custom);
            }
            else if (name->iOwnerInstance!=-1 || name->usCustomNameLength ||
                name->pDisplayNameText || name->pOwnerQuest) valid=false;
            break;
        }
        default:valid=false;break;
        }
        if (bit && (value.Mask&bit)) valid=false;
        value.Mask|=bit;
        if (!valid) break;
    }
    list->lock.UnlockRead();
    if (!valid || out.Count<=0 || !value.Valid()) return {};
    out.Variant=value.Encode();
    if (!TradeProperties::Decode(out.Variant)) return {};
    return out;
}
// Exact property groups are counted from live extra-data lists, not from
// Inventory::Entry::CanBeMerged (which can ignore individual properties).
struct VariantCount { int64_t Count{}; ExtraDataList* First{}; int FirstCount{}; };
std::optional<VariantCount> CountVariant(TESObjectREFR& object,const LocalItem& key)
{
    auto properties=TradeProperties::Decode(key.second);
    if (key.second.empty() || !properties || !PropertiesAvailable(*properties)) return {};
    auto* form=TESForm::GetById(key.first);
    if (!form || !UnambiguousBase(object,key.first)) return {};
    const auto total=object.GetItemCountInInventory(form);
    if (total<0 || total>INT32_MAX) return {};
    VariantCount result;
    const auto* changes=object.GetContainerChanges();
    if (!changes) return result;
    if (!changes->entries) return {};
    for (auto* entry:*changes->entries)
    {
        if (!entry || !entry->form || entry->form->formID!=key.first) continue;
        if (entry->IsQuestObject()) return {};
        if (!entry->dataList) continue;
        for (auto* list:*entry->dataList)
        {
            auto extra=ReadExtra(list);
            if (!extra || extra->Variant!=key.second) continue;
            result.Count+=extra->Count;
            if (result.Count>total) return {};
            if (!result.First) {result.First=list;result.FirstCount=extra->Count;}
        }
    }
    return result;
}
bool ChangeVariant(TESObjectREFR& object,const LocalItem& key,int delta)
{
    auto value=TradeProperties::Decode(key.second);
    auto before=CountVariant(object,key);
    auto* form=Cast<TESBoundObject>(TESForm::GetById(key.first));
    if (!value || !value->Mask || !before || !form || !delta ||
        before->Count+delta<0 || before->Count+delta>INT32_MAX) return false;
    const auto totalBefore=object.GetItemCountInInventory(form);
    if (totalBefore<0 || totalBefore+delta<0 || totalBefore+delta>INT32_MAX) return false;
    if (delta>0)
    {
        auto* enchant=(value->Mask&value->HasEnchant)?(value->Created?RecreateEnchant(*value->Created):
            PropertyForm<EnchantmentItem>(value->Enchant)):nullptr;
        auto* poison=(value->Mask&value->HasPoison)?PropertyForm<AlchemyItem>(value->Poison):nullptr;
        if (((value->Mask&value->HasEnchant)&&!enchant) || ((value->Mask&value->HasPoison)&&!poison)) return false;
        auto* list=ExtraDataList::New();
        if (!list) return false;
        if (value->Mask&value->HasHealth) list->SetHealth(std::bit_cast<float>(value->Health));
        if (value->Mask&value->HasCharge) list->SetChargeData(std::bit_cast<float>(value->Charge));
        if (value->Mask&value->HasSoul) list->SetSoulData(static_cast<SOUL_LEVEL>(value->Soul));
        if (enchant) list->SetEnchantmentData(enchant,static_cast<uint16_t>(value->EnchantCharge),value->RemoveOnUnequip!=0);
        if (poison) list->SetPoison(poison,value->PoisonCount);
        if ((value->Mask&value->HasName) && !SetCustomName(*list,value->Name)) return false;
        if ((value->Mask&value->HasOwnership) && !SetTradeOwner(*list,value->Owner)) return false;
        // Validate the generated representation before admitting it.
        auto generated=ReadExtra(list);
        if (!generated || generated->Variant!=key.second)
        {
            // Ownership of a newly allocated engine list is deliberately not
            // passed to the inventory when a setter cannot represent the value.
            spdlog::error("Trade: engine could not recreate item properties");
            return false;
        }
        object.AddObjectToContainer(form,list,delta,nullptr);
    }
    else
    {
        int remaining=-delta;
        while (remaining)
        {
            // Resolve again after each mutation. Never retain a list pointer
            // across an engine call or network round trip.
            auto current=CountVariant(object,key);
            if (!current || !current->First || current->Count<remaining) return false;
            const int chunk=std::min(remaining,current->FirstCount);
            object.RemoveItem(form,chunk,ITEM_REMOVE_REASON::kRemove,current->First,nullptr);
            auto after=CountVariant(object,key);
            if (!after || after->Count!=current->Count-chunk) return false;
            remaining-=chunk;
        }
    }
    auto after=CountVariant(object,key);
    return after && after->Count==before->Count+delta &&
        object.GetItemCountInInventory(form)==totalBefore+delta;
}

std::optional<std::map<uint32_t,int>> ShadowCounts(TESObjectREFR& object)
{
    std::map<uint32_t,int> result;
    // The scratch chest's base is deliberately empty. A native inventory
    // without an allocated changes list is also a valid empty inventory.
    // Never use this shortcut for a chest with base inventory.
    const auto* base=object.GetContainer();
    if (!base||base->count) return {};
    auto* changes=object.GetContainerChanges();
    if (!changes||!changes->entries) return result;
    // GameList::begin() returns its embedded head even for an empty list.
    // The single null head is the native empty-list sentinel, not a row.
    if (!changes->entries->entry.data && !changes->entries->entry.next) return result;
    for (const auto* entry:*changes->entries)
    {
        if (!entry || !entry->form || entry->count<0) return {};
        auto& count=result[entry->form->formID];
        if (entry->count>INT32_MAX-count) return {};
        count+=entry->count;
    }
    std::erase_if(result,[](const auto& row){return !row.second;});
    return result;
}
std::optional<LocalStock> ShadowVariants(TESObjectREFR& object)
{
    auto counts=ShadowCounts(object);
    if (!counts) return {};
    LocalStock result;
    for (const auto& [id,n]:*counts) result[{id,{}}]=n;
    const auto* changes=object.GetContainerChanges();
    if (changes && changes->entries)
        for (auto* entry:*changes->entries)
        {
            if (!entry || !entry->form || !entry->dataList) continue;
            for (auto* list:*entry->dataList)
            {
                auto extra=ReadExtra(list);
                if (!extra) return {};
                if (extra->Variant.empty()) continue;
                auto& plain=result[{entry->form->formID,{}}];
                if (plain<extra->Count) return {};
                plain-=extra->Count;
                result[{entry->form->formID,extra->Variant}]+=extra->Count;
            }
        }
    std::erase_if(result,[](const auto& row){return !row.second;});
    return result;
}
// The canonical original is a local replica of the durable account.
// Unlike the empty exchange scratch chest, base inventory counts must be
// included. Only synchronize after a complete stock reply, never clear it on close.
std::optional<LocalStock> OriginalStock(TESObjectREFR& object)
{
    auto rows=HomeInventory::Capture(object);
    if(!rows)return {};
    LocalStock result;
    for(const auto& row:*rows)
    {
        auto* form=ResolvePropertyForm(row.Base);
        if(!form||!result.emplace(LocalItem{form->formID,row.Variant},static_cast<int>(row.Count)).second)return {};
    }
    return result;
}
bool SetOriginalStock(TESObjectREFR& object,const LocalStock& desired)
{
    const auto current=OriginalStock(object);
    if(!current)return false;
    if(*current==desired)return true;
    std::set<uint32_t> changed;
    for(const auto& [key,n]:*current)
        if(!desired.contains(key)||desired.at(key)!=n)changed.insert(key.first);
    for(const auto& [key,n]:desired)
    {
        auto* form=Cast<TESBoundObject>(TESForm::GetById(key.first));
        const auto props=TradeProperties::Decode(key.second);
        if(!form||n<=0||!props||!PropertiesAvailable(*props))return false;
        if(props->Created&&!RecreateEnchant(*props->Created))return false;
        if(!current->contains(key)||current->at(key)!=n)changed.insert(key.first);
    }
    auto* refresh=Address<void(TESObjectREFR*,const TESBoundObject*)>(52849);
    if(!refresh)return false;
    {
        ShadowWrite guard;
        for(auto id:changed)
        {
            auto* form=Cast<TESBoundObject>(TESForm::GetById(id));
            if(!form)return false;
            const auto count=object.GetItemCountInInventory(form);
            if(count<0||count>INT32_MAX)return false;
            if(count)object.RemoveItem(form,static_cast<int32_t>(count),ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
            if(object.GetItemCountInInventory(form)!=0)return false;
        }
        for(const auto& [key,n]:desired)
        {
            if(!changed.contains(key.first))continue;
            if(!key.second.empty()){if(!ChangeVariant(object,key,n))return false;}
            else object.AddObjectToContainer(Cast<TESBoundObject>(TESForm::GetById(key.first)),nullptr,n,nullptr);
        }
    }
    const auto updated=OriginalStock(object);
    if(!updated||*updated!=desired)return false;
    if(NativeMenuOpen())
        for(auto id:changed)
            if(auto* form=Cast<TESBoundObject>(TESForm::GetById(id)))refresh(&object,form);
    return true;
}
bool SetShadow(World&,const LocalStock& desired,bool* refreshRequested=nullptr)
{
    if(sharedTarget.load())
    {
        auto* object=NativeTarget();
        return object&&SetOriginalStock(*object,desired);
    }
    auto* object=Proxy();
    if (!object || !UnownedProxy(*object)) return false;
    auto current=ShadowVariants(*object);
    if (!current) return false;
    if (*current==desired) return true;
    std::set<uint32_t> changed, variantBases;
    for (const auto& [key,count]:*current)
    {
        const auto next=desired.find(key);
        if (next==desired.end() || next->second!=count) changed.insert(key.first);
        if (!key.second.empty()) variantBases.insert(key.first);
    }
    for (const auto& [key,count]:desired)
    {
        const auto before=current->find(key);
        if (before==current->end() || before->second!=count) changed.insert(key.first);
        if (!key.second.empty()) variantBases.insert(key.first);
    }
    // Keep unaffected rows alive. The native menu may still hold their
    // inventory entries. Rebuild only a changed base that has variants.
    {
        ShadowWrite guard;
        const auto totals=ShadowCounts(*object);
        if (!totals) return false;
        for (const auto id:changed)
        {
            auto* form=Cast<TESBoundObject>(TESForm::GetById(id));
            if (!form) return false;
            const auto prior=totals->find(id);
            const int before=prior==totals->end()?0:prior->second;
            const auto next=desired.find({id,{}});
            const int desiredPlain=next==desired.end()?0:next->second;
            const bool rebuild=variantBases.contains(id);
            const int delta=rebuild?-before:desiredPlain-before;
            if (delta<0) object->RemoveItem(form,-delta,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
            if (delta>0) object->AddObjectToContainer(form,nullptr,delta,nullptr);
            if (rebuild&&object->GetItemCountInInventory(form)!=0) return false;
        }
        for (const auto& [key,count]:desired)
        {
            if (!changed.contains(key.first) || !variantBases.contains(key.first)) continue;
            if (count<=0) return false;
            if (!key.second.empty())
            {
                if (!ChangeVariant(*object,key,count)) return false;
            }
            else
            {
                auto* form=Cast<TESBoundObject>(TESForm::GetById(key.first));
                if (!form) return false;
                object->AddObjectToContainer(form,nullptr,count,nullptr);
            }
        }
    }
    auto updated=ShadowVariants(*object);
    if (!updated || *updated!=desired) return false;
    if (NativeMenuOpen())
    {
        bool queued=QueueContainerStockRefresh(*object);
        if (!queued)
            if (auto* refresh=Address<void(TESObjectREFR*,const TESBoundObject*)>(52849))
            {
                refresh(object,nullptr);
                queued=true;
            }
        if (refreshRequested) *refreshRequested=queued;
    }
    return true;
}
// The scratch copy is not authoritative. Clear it even without server mod IDs.
bool ClearShadow()
{
    auto* object=Proxy();
    if (!object) return false;
    auto current=ShadowCounts(*object);
    if (!current) return false;
    if (current->empty()) return true;
    std::vector<std::pair<TESBoundObject*,int>> items;
    for (const auto& [id,count]:*current)
    {
        auto* form=Cast<TESBoundObject>(TESForm::GetById(id));
        if (!form || count<=0) return false;
        items.emplace_back(form,count);
    }
    {
        ShadowWrite guard;
        for (const auto& [form,count]:items)
            object->RemoveItem(form,count,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
    }
    auto remaining=ShadowCounts(*object);
    return remaining && remaining->empty();
}
void MaintainShadow()
{
    if (!shadowCleanupPending || nativeToken.load() || !CampaignAccess::GameReady()) return;
    const auto now=Clock::now();
    if (now<cleanupRetry) return;
    cleanupRetry=now+1s;
    if (NativeMenuOpen()) {NativeHide();return;}
    shadowCleanupPending=!ClearShadow();
}
bool NativeOpenFailed(const char* reason)
{
    spdlog::error("STM native ContainerMenu open refused: {} (session {}, shared target {:X})",reason,session,sharedTarget.load());
    return false;
}
bool OpenNative(World& world)
{
    if (VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0") return NativeOpenFailed("unsupported game version");
    auto* object=NativeTarget();
    if (!object) return NativeOpenFailed("target reference unavailable (check SkyrimCoopTrade.esp / 0x812)");
    if (!object->baseForm||object->baseForm->formType!=FormType::Container||object->IsDisabled()||object->IsDeleted())
        return NativeOpenFailed("invalid container reference");
    if (!object->GetHandle().handle.iBits) return NativeOpenFailed("target has no native handle");
    auto* ui=UI::Get();
    if (!ui) return NativeOpenFailed("UI not initialized");
    using Open=void(const TESObjectREFR*,int32_t);
    auto* open=Address<Open>(51140); // RE::TESObjectREFR::OpenContainer, AE
    auto** queue=Address<void*>(400445);
    if (!open) return NativeOpenFailed("missing OpenContainer (51140)");
    if (!queue||!*queue||!Address<void>(13631)) return NativeOpenFailed("UI message queue unavailable (400445/13631)");
    if (!Address<uint32_t>(405962)) return NativeOpenFailed("missing ContainerMenu target (405962)");
    if (!Address<void>(52849)) return NativeOpenFailed("missing inventory refresh (52849)");
    if (ui->GetMenuOpen("ContainerMenu")||ui->IsUnpausedMenuOpen()) return NativeOpenFailed("another native menu is open");
    if (!GuardPlayer(PlayerCharacter::Get())) return NativeOpenFailed("player inventory hooks unavailable");
    if (!GuardTakeAll()) return NativeOpenFailed("TakeAll registration hook unavailable");
    if (rescueFall.load()&&!GuardRescueRows()) return NativeOpenFailed("rescue item filter unavailable");
    // A real shared chest has its own stock and does not depend on the
    // scratch proxy. Never clear or change a real chest merely to open it.
    if (!sharedTarget.load()&&!ClearShadow()) return NativeOpenFailed("scratch chest inventory cannot be cleared");
    if (!SetShadow(world,buffer)) return NativeOpenFailed("cannot project server stock into target");
    shadowCleanupPending=true;
    takeAllRegistered=false;
    hudAvailable=sharedTarget.load()&&GuardChestHud();
    if(sharedTarget.load()&&!hudAvailable)spdlog::warn("STM: personal chest HUD input unavailable");
    nativeToken.store(session);
    nativeDeadline=Clock::now()+5s;
    open(object,0); // ContainerMode::kLoot, no actor inventory or pickpocket
    return true;
}

bool Send(PartyTrade e)
{
    auto& world=World::Get();
    if ((receiptFailure && e.Op!=TradeOp::Close) || !world.GetTransport().IsOnline() || !CampaignAccess::GameReady() || !CampaignAccess::TradeEnabled()) return false;
    using Mode=CampaignReplication::Link::Mode;
    if (CampaignAccess::Mode()!=Mode::Disabled)
    {
        const auto identity=CampaignAccess::Current(world);
        if (!identity || (e.Stream && e.Stream!=identity->Save.Campaign)) return false;
        e.Campaign=identity->Save.Campaign;e.Character=identity->Save.Character;
        e.SaveTag=identity->Save.Applied.Tag;e.SaveRevision=identity->Save.Applied.Revision;
        e.Profile=identity->Profile.c_str();e.Credential=identity->Credential.Secret.c_str();
    }
    RequestPartyTrade m; m.Event=std::move(e); return world.GetTransport().Send(m);
}
std::set<uint32_t> Unsuitable(PlayerCharacter& p)
{
    std::set<uint32_t> bad;
    auto* changes=p.GetContainerChanges();
    if (!changes || !changes->entries) return bad;
    for (auto* e:*changes->entries)
    {
        if (!e || !e->form) continue;
        if (e->IsQuestObject()) {bad.insert(e->form->formID);continue;}
        if (!e->dataList) continue;
        for (auto* list:*e->dataList)
        {
            if (!list) continue;
            list->lock.LockForRead();
            bool special=false;
            for (auto* x=list->data;x;x=x->next)
                if (x->GetType()!=ExtraDataType::Count) {special=true;break;}
            list->lock.UnlockRead();
            if (special) {bad.insert(e->form->formID);break;}
        }
    }
    return bad;
}
std::map<uint32_t,int> Pocket(World& world, PlayerCharacter& p)
{
    std::map<uint32_t,int> items;
    const auto bad=Unsuitable(p);
    for (const auto& e:p.GetInventory().Entries)
    {
        const auto id=world.GetModSystem().GetGameId(e.BaseId);
        if (id && (id>>24)!=0xFF && e.Count>0 && !e.ContainsExtraData() && !bad.count(id))
            items[id]+=e.Count;
    }
    return items;
}
// Read only the base being consumed, not the entire backpack (which may
// contain unrelated quest objects). Preserve actual supported variants.
std::optional<CraftCounts> CaptureCraftCounts(TESObjectREFR& object,TESBoundObject& form)
{
    if(!UnambiguousBase(object,form.formID))return {};
    const int64_t total=object.GetItemCountInInventory(&form);
    if(total<0||total>INT32_MAX)return {};
    int64_t listed=0,special=0;
    CraftCounts counts;
    const auto* changes=object.GetContainerChanges();
    if(changes&&!changes->entries)return {};
    if(changes)
        for(auto* row:*changes->entries)
        {
            if(!row||!row->form)return {};
            if(row->form->formID!=form.formID)continue;
            if(row->IsQuestObject())return {};
            if(!row->dataList)continue;
            for(auto* list:*row->dataList)
            {
                if(!list)continue;
                const auto e=ReadExtra(list);
                if(!e||e->Count<=0||(listed+=e->Count)>total)return {};
                if(!e->Variant.empty()){counts[e->Variant]+=e->Count;special+=e->Count;}
            }
        }
    if(total>special)counts[{}]=total-special;
    return counts;
}
void RecordCraftDebit(uint64_t lease,TESObjectREFR& object,TESBoundObject& form,int64_t before,
                      const std::optional<CraftCounts>& variants,int32_t requested) noexcept
{
    try
    {
        const int64_t after=object.GetItemCountInInventory(&form);
        const auto actual=before-after;
        if(!actual&&before>=0&&after>=0)return;
        if(before<0||after<0||actual<=0||actual>requested)
        {Workbench::ObserveMaterialDebit(lease,{},0,false);return;}
        const auto key=PropertyKey(form.formID);
        if(!key){Workbench::ObserveMaterialDebit(lease,{},0,false);return;}
        if(key->Plugin=="hearthfires.esm"&&key->Local==HomeCityPurchase::Logs)
        {Workbench::ObserveMaterialDebit(lease,{},static_cast<uint32_t>(actual),true);return;}
        const auto now=CaptureCraftCounts(object,form);
        if(!variants||!now){Workbench::ObserveMaterialDebit(lease,{},0,false);return;}
        std::vector<HomeSnapshot::Item> used;
        int64_t sum=0;
        for(const auto& [variant,n]:*now)
        {
            const auto prior=variants->find(variant);
            if(prior==variants->end()||n>prior->second)
            {Workbench::ObserveMaterialDebit(lease,{},0,false);return;}
        }
        for(const auto& [variant,n]:*variants)
        {
            const auto current=now->find(variant);
            const auto removed=n-(current==now->end()?0:current->second);
            if(removed>0){used.push_back({*key,static_cast<uint32_t>(removed),variant});sum+=removed;}
        }
        Workbench::ObserveMaterialDebit(lease,used,0,sum==actual);
    }
    catch(...){Workbench::ObserveMaterialDebit(lease,{},0,false);}
}
bool Ready(const Wallet& w)
{
    return !receiptFailure && walletReady && !nativeAwaiting && readyCursor==w.Cursor() && (!w.Stream() || readyStream==w.Stream());
}
// A peer Offer/Open is issued only after the server checks outstanding
// receipts for both accounts. Its actual cursor can replace an idle poll,
// but cannot authorize a stale local ESS or bypass a pending mutation.
bool AdoptPeerSessionReady(const Wallet& w,const PartyTrade& e)
{
    if(receiptFailure||nativeAwaiting||!e.Stream||e.Cursor!=w.Cursor()||
        (w.Stream()&&w.Stream()!=e.Stream)) return false;
    walletReady=true;readyCursor=e.Cursor;readyStream=e.Stream;lastConflict=UINT32_MAX;
    return true;
}
bool SendPeerActivation(const Wallet& w,uint32_t id,uint32_t fall)
{
    if(fall)
    {
        const bool sent=Send({TradeOp::RescueOpen,id,0,w.Cursor(),fall,w.Stream()});
        spdlog::info("STM rescue open sent: player {}, token {}, sent {}",id,fall,sent);
        if(!sent) return false;
        rescueRequest={id,fall,Clock::now()+5s};
        return true;
    }
    return Send({TradeOp::Invite,id,0,w.Cursor(),0,w.Stream()});
}
std::optional<int64_t> ReceiptCount(World& world,PlayerCharacter& player,const LocalItem& key,bool credit=false)
{
    if (!UnambiguousBase(player,key.first)) return {};
    if (!key.second.empty())
    {
        auto observed=CountVariant(player,key);
        if (!observed) return {};
        return observed->Count;
    }
    auto* form=TESForm::GetById(key.first);
    if (!form) return {};
    const auto total=player.GetItemCountInInventory(form);
    if (total<0 || total>INT32_MAX) return {};
    if (!credit)
    {
        // Without a selected list, an implicit clean debit of a mixed stack is ambiguous.
        if (Unsuitable(player).count(key.first) || total!=Pocket(world,player)[key.first]) return {};
        return total;
    }
    // Clean credit/refund may coexist with known special stacks. Count only
    // the clean remainder, never an owned stack as part of a clean receipt.
    int64_t special=0,listed=0;
    const auto* changes=player.GetContainerChanges();
    if (changes && !changes->entries) return {};
    if (changes)
        for (auto* entry:*changes->entries)
        {
            if (!entry || !entry->form || entry->form->formID!=key.first) continue;
            if (entry->IsQuestObject()) return {};
            if (!entry->dataList) continue;
            for (auto* list:*entry->dataList)
            {
                if (!list) continue;
                auto extra=ReadExtra(list);
                if (!extra) return {};
                listed+=extra->Count;
                if (listed>total) return {};
                if (!extra->Variant.empty()) special+=extra->Count;
            }
        }
    return total-special;
}

// The caller holds the save guard and advances the ESS cursor only after
// every debit succeeds. Preflight every item before touching the backpack.
// Unsupported or absent stacks are not substituted with other items.
Workbench::MaterialRecovery RecoverCraftMaterials(const std::vector<HomeSnapshot::Item>& materials)
{
    using R=Workbench::MaterialRecovery;
    if(!World::Exists()||World::Get().IsLoadingSave()||!CampaignAccess::GameReady())return R::Waiting;
    auto& world=World::Get();
    auto* player=PlayerCharacter::Get();
    if(!player||player->IsDead()||!player->GetNiNode()||nativeToken.load()||session)return R::Waiting;
    if(!HomeLumber::ValidMaterials(materials))return R::Failed;
    struct Debit {LocalItem Key;uint32_t Count;int64_t Before;TESBoundObject* Form;};
    std::vector<Debit> debits;
    for(const auto& item:materials)
    {
        auto* form=Cast<TESBoundObject>(ResolvePropertyForm(item.Base));
        if(!form)return R::Waiting;
        LocalItem key{form->formID,item.Variant};
        const auto count=ReceiptCount(world,*player,key,false);
        if(!count||*count<item.Count)return R::Waiting;
        debits.push_back({std::move(key),item.Count,*count,form});
    }
    for(const auto& debit:debits)
    {
        const auto totalBefore=player->GetItemCountInInventory(debit.Form);
        const auto before=ReceiptCount(world,*player,debit.Key,false);
        if(!before||*before!=debit.Before||totalBefore<debit.Count)return R::Failed;
        if(debit.Key.second.empty())
            player->RemoveItem(debit.Form,static_cast<int32_t>(debit.Count),ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
        else if(!ChangeVariant(*player,debit.Key,-static_cast<int32_t>(debit.Count)))return R::Failed;
        const auto after=ReceiptCount(world,*player,debit.Key,false);
        if(!after||*after!=debit.Before-debit.Count||
            player->GetItemCountInInventory(debit.Form)!=totalBefore-debit.Count)return R::Failed;
    }
    return R::Applied;
}

const char* SubmitTransfer(World& world,const Wallet& wallet,const LocalItem& key,uint32_t count,bool take)
{
    if ((innTarget&&!InnRentalClient::RentedRoom(Cast<TESObjectREFR>(TESForm::GetById(innTarget))))||
        sharedControlsBlocked.load() || !tradeOpen || !stockComplete || !count || count>9999 ||
        (!nativeRequested && !key.second.empty())) return "transfer state or count invalid";
    auto* player=PlayerCharacter::Get();
    const auto properties=TradeProperties::Decode(key.second);
    if (!player || !properties || player->actorState.IsBleedingOut()) return "player or item properties unavailable";
    if(rescueFall.load()&&(take||!key.second.empty()||!RescueEligible(TESForm::GetById(key.first))))return "item not eligible for rescue";
    if (properties->Created)
    {
        auto* base=TESForm::GetById(key.first);
        if (!base || (properties->Created->Weapon?base->formType!=FormType::Weapon:base->formType!=FormType::Armor) ||
            !RecreateEnchant(*properties->Created)) return "enchantment could not be recreated";
    }
    auto before=ReceiptCount(world,*player,key,take);
    if (!before || (take ? (*before+count>INT32_MAX || !buffer.count(key) || buffer[key]<int(count))
                         : (*before<count))) return "native inventory or stock count invalid";
    PartyTrade e{take?TradeOp::Take:TradeOp::Deposit,sharedTarget.load()?sharedRevision:peer,session,wallet.Cursor(),count,wallet.Stream()};
    if (!world.GetModSystem().GetServerModId(key.first,e.Item)) return "item has no server form ID";
    e.Variant=key.second.c_str();e.BeforePlusOne=static_cast<uint32_t>(*before+1);
    if (!Send(e)) return "client transport refused request";
    walletReady=false;pollAt={};
    if (nativeRequested)
    {
        nativeAwaiting=true;nativeReceiptDeadline=Clock::now()+15s;
    }
    return nullptr;
}

// Use the original potion, including duration, additional effects and perk logic.
bool ApplyRescueNative(World& world,PlayerCharacter& player,uint32_t id,uint32_t count,int64_t before)
{
    if(VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0"||!count||before<0||before>=INT32_MAX)return false;
    auto* form=TESForm::GetById(id);
    auto* potion=form?Cast<AlchemyItem>(form):nullptr;
    auto* base=form?Cast<TESBoundObject>(form):nullptr;
    if(!potion||!base||!RescueEligible(form))return false;
    const auto clean=ReceiptCount(world,player,{id,{}},true);
    if(!clean||*clean!=before||player.GetItemCountInInventory(form)!=before)return false;
    auto** table=*reinterpret_cast<void***>(&player);
    if(!table||table!=Address<void*>(208040)||!table[0x10F])return false;
    using Drink=bool(Actor*,AlchemyItem*,ExtraDataList*);
    auto* drink=reinterpret_cast<Drink*>(table[0x10F]);
    if(player.IsDead()||!player.actorState.IsBleedingOut())return false;
    const uint32_t fallenState=(player.actorState.flags1>>21)&0xFu;
    const auto health=[&]{return player.GetActorValue(ActorValueInfo::kHealth);};
    const auto healthBefore=health();
    if(!std::isfinite(healthBefore))return false;
    ScopedInventoryOverride inventory;
    ScopedSpellCastOverride magic;
    // Skyrim may refill health when entering Alive. Establish and verify the
    // baseline afterwards, before staging or consuming the actual item.
    const bool alive=PlayerService::SetRescueLifeState(player,0)&&!player.IsDead();
    if(alive)player.SetNoBleedoutRecovery(false);
    const auto afterTransition=health();
    const float minimumHealth=healthBefore>0.f?healthBefore:1.f;
    const bool ready=alive&&PlayerService::SetRescueHealth(player,minimumHealth)&&!player.actorState.IsBleedingOut();
    const auto baseline=health();
    bool consumed=false;
    // Stage exactly one clean item locally. Never publish this temporary
    // inventory delta. Verify it was consumed, or remove the staged copy
    // if the native entry point applies effects without removing it.
    for(uint32_t i=0;ready&&i<count;++i)
    {
        player.AddObjectToContainer(base,nullptr,1,nullptr);
        if(player.GetItemCountInInventory(form)!=before+1)break;
        const bool ok=drink(&player,potion,nullptr);
        if(player.GetItemCountInInventory(form)==before+1)
            player.RemoveItem(base,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
        if(!ok||player.GetItemCountInInventory(form)!=before)break;
        consumed=true;
    }
    const float afterDrink=health();
    const bool increased=ready&&std::isfinite(afterDrink)&&afterDrink>baseline;
    if(increased)
    {
        // Remove the temporary 1 HP used to re-enter the native effect path.
        // Leave a capped full heal at the engine's maximum.
        const auto maximum=PlayerService::RescueMaxHealth(player);
        const float restored=afterDrink-baseline;
        if(healthBefore<=0.f&&(maximum<=0.f||afterDrink<maximum)&&restored>0.f)
            PlayerService::SetRescueHealth(player,restored);
        PlayerService::FinishRescueGetUp(player);
    }
    else
    {
        // A duration effect may still tick after DrinkPotion returns.
        // Restore the fall until real health recovery is observed.
        PlayerService::SetRescueLifeState(player,fallenState);
        PlayerService::SetRescueHealth(player,healthBefore>0.f?healthBefore:0.f);
        player.SetNoBleedoutRecovery(true);
    }
    spdlog::info("STM rescue native potion: item {:X}, ready {}, consumed {}, health before {}, after life state {}, baseline {}, after drink {}, final {}, bleedout {}",
        id,ready,consumed,healthBefore,afterTransition,baseline,afterDrink,health(),player.actorState.IsBleedingOut());
    return consumed||increased;
}
}

std::optional<std::vector<HomeSnapshot::Item>> HomeInventory::CaptureLoose(TESObjectREFR& object)
{
    if (!object.baseForm || !HomeSnapshot::LooseType(static_cast<uint32_t>(object.baseForm->formType)) ||
        object.IsTemporary() || object.baseForm->IsTemporary()) return {};
    if (object.IsDeleted() || object.IsDisabled()) return std::vector<HomeSnapshot::Item>{};
    auto base=PropertyKey(object.baseForm->formID);
    auto* extra=object.GetExtraDataList();
    if (extra && extra->HasQuestObjectAlias()) return {};
    auto observed=ReadExtra(extra);
    if (!base || !observed || observed->Count<=0 || observed->Count>9999) return {};
    auto props=TradeProperties::Decode(observed->Variant);
    if (!props || !PropertiesAvailable(*props)) return {};
    return std::vector<HomeSnapshot::Item>{{*base,static_cast<uint32_t>(observed->Count),observed->Variant}};
}

std::optional<std::vector<HomeSnapshot::Item>> HomeInventory::Capture(TESObjectREFR& object)
{
    // Base counts and runtime deltas can coexist. The trade proxy's
    // ShadowCounts assumes an empty base, so do not use it here.
    auto* base=object.GetContainer();
    if (!base || (base->count && !base->entries)) return {};
    std::map<uint32_t,TESForm*> forms;
    for (uint32_t i=0;i<base->count;++i)
    {
        const auto* row=base->entries[i];
        if (!row || !row->form || row->data) return {};
        forms.emplace(row->form->formID,row->form);
    }
    const auto* changes=object.GetContainerChanges();
    if (changes && !changes->entries) return {};
    if (changes)
        for (auto* row:*changes->entries)
        {
            if (!row || !row->form || row->IsQuestObject()) return {};
            forms.emplace(row->form->formID,row->form);
        }
    std::vector<HomeSnapshot::Item> out;
    for (const auto& [id,form]:forms)
    {
        const auto total=object.GetItemCountInInventory(form);
        if (total<0 || total>INT32_MAX) return {};
        int64_t listed=0,special=0;
        std::map<std::string,int64_t> variants;
        if (changes)
            for (auto* row:*changes->entries)
            {
                if (row->form!=form || !row->dataList) continue;
                for (auto* list:*row->dataList)
                {
                    if (!list) continue;
                    auto extra=ReadExtra(list);
                    if (!extra || (listed+=extra->Count)>total) return {};
                    if (!extra->Variant.empty())
                    {
                        variants[extra->Variant]+=extra->Count;
                        special+=extra->Count;
                    }
                }
            }
        if (!total) continue;
        auto key=PropertyKey(id);
        if (!key || !Cast<TESBoundObject>(form)) return {};
        if (total>special) variants[{}]=total-special;
        for (const auto& [variant,count]:variants)
            out.push_back({*key,static_cast<uint32_t>(count),variant});
    }
    std::sort(out.begin(),out.end(),[](const auto& a,const auto& b)
    {return std::pair{a.Base.Encode(),a.Variant}<std::pair{b.Base.Encode(),b.Variant};});
    return out;
}

namespace
{
constexpr std::string_view ProjectionPlugin="skyrimcoophomeinstances.esp";
bool ProjectionContainerReady(TESObjectREFR& object,const std::vector<HomeSnapshot::Item>& desired)
{
    const auto* base=object.GetContainer();
    if (!base || base->count || !UnownedProxy(object) || !HomeInventory::Capture(object)) return false;
    for (const auto& item:desired)
    {
        auto value=TradeProperties::Decode(item.Variant);
        auto* form=Cast<TESBoundObject>(ResolvePropertyForm(item.Base));
        if (!form || !value || !PropertiesAvailable(*value)) return false;
    }
    return true;
}
bool MatchTransform(TESObjectREFR& ref,const HomeSnapshot::Ref& row)
{
    const std::array<float,6> actual{ref.position.x,ref.position.y,ref.position.z,
        ref.rotation.x,ref.rotation.y,ref.rotation.z};
    for (size_t i=0;i<actual.size();++i)
    {
        const auto target=std::bit_cast<float>(row.Transform[i]);
        if (!std::isfinite(actual[i]) || std::abs(actual[i]-target)>(i<3?0.05f:0.001f)) return false;
    }
    return ref.scale==row.Scale;
}
}
bool HomeProjection::Apply(TESObjectCELL& cell,const HomeSnapshot::State& state,const std::vector<Binding>& bindings)
{
    auto cellKey=PropertyKey(cell.formID);
    if (!cellKey || cellKey->Plugin!=ProjectionPlugin || cell.worldspace || !cell.IsAttached()) return false;
    const auto plan=Plan(state,bindings,ProjectionPlugin);
    if (!plan) return false;
    // Check every target before the first mutation. Only known isolated
    // references may be touched, and no actor or quest-owned container.
    for (const auto& step:*plan)
    {
        auto* ref=PropertyForm<TESObjectREFR>(step.Destination.Target);
        auto* base=ResolvePropertyForm(step.Destination.TargetBase);
        const auto& row=*step.State;
        if (!ref || !base || ref->baseForm!=base || ref->GetParentCellEx()!=&cell ||
            ref->IsDeleted() || Cast<Actor>(ref) || NativeTrade::IsProxy(ref) ||
            row.Scale!=ref->scale || static_cast<uint32_t>(base->formType)!=row.Type ||
            (row.LockState==0 && ref->GetLock()) ||
            (row.Inventory==1 && !ProjectionContainerReady(*ref,row.Items))) return false;
    }
    for (const auto& step:*plan)
    {
        auto* ref=PropertyForm<TESObjectREFR>(step.Destination.Target);
        const auto& row=*step.State;
        if (!ref || ref->GetParentCellEx()!=&cell || ref->IsDeleted()) return false;
        // No direct edits of the source ref, and no writes to shared base forms.
        if (!MatchTransform(*ref,row))
        {
            ref->SetRotation(std::bit_cast<float>(row.Transform[3]),std::bit_cast<float>(row.Transform[4]),
                std::bit_cast<float>(row.Transform[5]));
            ref->MoveTo(&cell,glm::vec3{std::bit_cast<float>(row.Transform[0]),std::bit_cast<float>(row.Transform[1]),
                std::bit_cast<float>(row.Transform[2])});
            if (ref->IsDeleted() || ref->GetParentCellEx()!=&cell || !MatchTransform(*ref,row)) return false;
        }
        if (row.Inventory==1)
        {
            // All real transfers are through the server receipt proxy.
            // Never create a second spendable copy of the owner's stock.
            const auto current=HomeInventory::Capture(*ref);
            if (!current || !current->empty()) return false;
        }
        if (row.LockState)
        {
            auto* lock=ref->GetLock();
            if (!lock) lock=ref->CreateLock();
            if (!lock) return false;
            if (lock->lockLevel!=row.LockLevel || lock->IsLocked()!=(row.LockState==2))
            {
                lock->lockLevel=static_cast<uint8_t>(row.LockLevel);
                lock->SetLock(row.LockState==2);ref->LockChange();
            }
            if (lock->lockLevel!=row.LockLevel || lock->IsLocked()!=(row.LockState==2)) return false;
        }
        if (ref->IsDisabled()!=bool(row.Flags&1))
        {
            if (row.Flags&1) ref->Disable();
            else ref->Enable();
        }
        if (ref->IsDisabled()!=bool(row.Flags&1)) return false;
    }
    return true;
}

namespace
{
// Projection identity is transient; only the ledger account is persistent.
struct PlacementDisplay
{
    uint32_t Ref{},Handle{},Base{},Cell{},Revision{};
    HomePlacement::Pose Committed{};
    std::optional<HomePlacement::Pose> Pending;
    Clock::time_point Retry{},ObserveUntil{};
    bool Grabbed{};
};
std::map<std::string,PlacementDisplay> placedDisplays;
std::mutex placementGuard;
std::map<uint32_t,const TESObjectREFR*> protectedPlacements;
std::set<uint32_t> legacySources;
std::atomic_uint32_t legacyCheckedCell{};
std::set<uint32_t> reportedLegacyConflicts;
uint64_t displayCampaign{},displayCharacter{};
uint32_t displaySlot{},displayCell{};
std::atomic_uint64_t placementEpoch{1};
Clock::time_point placementAt{};
TESObjectREFR* DisplayRef(const PlacementDisplay& d) noexcept
{
    if (!d.Ref) return nullptr;
    const TESObjectREFR* expected{};
    {
        std::scoped_lock lock(placementGuard);
        const auto it=protectedPlacements.find(d.Ref);
        if (it==protectedPlacements.end()) return nullptr;
        expected=it->second;
    }
    // A detached cell may invalidate the old handle. Resolve only the
    // exact previously registered object, not a new object of the same base.
    auto* r=d.Handle?TESObjectREFR::GetByHandle(d.Handle):nullptr;
    if (r!=expected) r=Cast<TESObjectREFR>(TESForm::GetById(d.Ref));
    if (!r || r!=expected || r->formID!=d.Ref || !r->IsTemporary() ||
        r->IsDeleted() || !r->baseForm || r->baseForm->formID!=d.Base) return nullptr;
    return r;
}
auto FindPlacement(const TESObjectREFR* r)
{
    return std::find_if(placedDisplays.begin(),placedDisplays.end(),[&](const auto& entry)
    {return r && entry.second.Ref==r->formID && DisplayRef(entry.second)==r;});
}
void ForgetGuard(uint32_t form)
{
    std::scoped_lock lock(placementGuard);protectedPlacements.erase(form);
}
void ErasePlacement(std::map<std::string,PlacementDisplay>::iterator it)
{
    auto* r=DisplayRef(it->second);
    const auto form=it->second.Ref;
    // Keep the pickup guard until the physical reference is disabled.
    if (r) {r->Disable();r->Delete();}
    ForgetGuard(form);
    placedDisplays.erase(it);
}
HomePlacement::Pose PlacementPose(const NiPoint3& p,const NiPoint3& r)
{
    return {std::bit_cast<uint32_t>(p.x),std::bit_cast<uint32_t>(p.y),std::bit_cast<uint32_t>(p.z),
            std::bit_cast<uint32_t>(r.x),std::bit_cast<uint32_t>(r.y),std::bit_cast<uint32_t>(r.z)};
}
NiPoint3 PlacementPoint(const HomePlacement::Pose& pose,size_t i)
{return glm::vec3{std::bit_cast<float>(pose[i]),std::bit_cast<float>(pose[i+1]),std::bit_cast<float>(pose[i+2])};}
uint32_t ScopedSlot(const TESObjectREFR* r) noexcept
{
    const auto* cell=r?r->GetParentCellEx():nullptr;
    uint32_t mod{},base{};
    return cell && HomeInstance::Encode(cell->formID,mod,base) && HomeRegistry::Scoped(mod)?
        mod&HomeRegistry::MaxSlot:0;
}
std::optional<TradeProperties::FormKey> OrdinaryPlacementCell(const TESObjectREFR* r,
    const LiveDropMotion::Sample* release = nullptr)
{
    auto* cell=r?r->GetParentCellEx():nullptr;
    if (cell && release && cell->worldspace)
    {
        // The Havok node can cross the boundary before the reference's
        // parent changes. Resolve the settled coordinates in its own world.
        auto* mods=ModManager::Get();
        if (!mods || !release->Valid()) return {};
        auto* world=cell->worldspace;
        const auto coords=GridCellCoords::CalculateGridCellCoords(release->Position[0],release->Position[1]);
        cell=mods->GetCellFromCoordinates(coords.X,coords.Y,world,false);
        if (!cell || !cell->IsAttached() || cell->worldspace!=world) return {};
    }
    if (!cell||cell->IsTemporary()||HomeInstance::PrivateCell(cell->formID)||
        HomeInstance::ProjectionForm(cell->formID)||
        HomeInstance::ManagedCell(cell->formID)) return {};
    auto key=PropertyKey(cell->formID);
    return key&&key->Valid()?key:std::nullopt;
}
bool SameLegacyItem(const HomeSnapshot::LegacyStack& a,const HomeSnapshot::LegacyStack& b)
{
    return a.Source==b.Source && a.Value.Base.Encode()==b.Value.Base.Encode() &&
        a.Value.Count==b.Value.Count && a.Value.Variant==b.Value.Variant;
}
bool SetDisplayCount(ExtraDataList& extra,uint32_t count)
{
    if (!count || count>9999 || VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0") return false;
    if (auto* data=extra.GetByType(ExtraDataType::Count))
        static_cast<ExtraCount*>(data)->count=static_cast<int16_t>(count);
    else if (count!=1)
    {
        // CommonLibSSE-NG ExtraCount constructor, AE vtable ID 186679.
        auto** table=Address<void*>(186679);
        MEMORY_BASIC_INFORMATION info{};
        if (!table || !VirtualQuery(table,&info,sizeof(info)) || info.State!=MEM_COMMIT ||
            (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)) ||
            reinterpret_cast<uintptr_t>(table)+3*sizeof(void*)>reinterpret_cast<uintptr_t>(info.BaseAddress)+info.RegionSize ||
            !table[0] || !table[1] || !table[2]) return false;
        auto* data=Memory::Allocate<ExtraCount>();
        if (!data) return false;
        std::memset(static_cast<void*>(data),0,sizeof(*data));
        *reinterpret_cast<void***>(data)=table;
        data->count=static_cast<int16_t>(count);
        if (!extra.Add(ExtraDataType::Count,data)) {Memory::Free(data);return false;}
    }
    const auto* stored=extra.GetByType(ExtraDataType::Count);
    return stored?static_cast<const ExtraCount*>(stored)->count==static_cast<int>(count):count==1;
}
bool ApplyDisplayProperties(TESObjectREFR& ref,const HomeSnapshot::Item& item)
{
    auto props=TradeProperties::Decode(item.Variant);
    auto* list=ref.GetExtraDataList();
    if (!props || !list || !PropertiesAvailable(*props) || !SetDisplayCount(*list,item.Count)) return false;
    auto* enchant=(props->Mask&props->HasEnchant)?(props->Created?RecreateEnchant(*props->Created):
        PropertyForm<EnchantmentItem>(props->Enchant)):nullptr;
    auto* poison=(props->Mask&props->HasPoison)?PropertyForm<AlchemyItem>(props->Poison):nullptr;
    if (((props->Mask&props->HasEnchant)&&!enchant) || ((props->Mask&props->HasPoison)&&!poison)) return false;
    if (props->Mask&props->HasHealth) list->SetHealth(std::bit_cast<float>(props->Health));
    if (props->Mask&props->HasCharge) list->SetChargeData(std::bit_cast<float>(props->Charge));
    if (props->Mask&props->HasSoul) list->SetSoulData(static_cast<SOUL_LEVEL>(props->Soul));
    if (enchant) list->SetEnchantmentData(enchant,static_cast<uint16_t>(props->EnchantCharge),props->RemoveOnUnequip!=0);
    if (poison) list->SetPoison(poison,props->PoisonCount);
    if ((props->Mask&props->HasName) && !SetCustomName(*list,props->Name)) return false;
    if ((props->Mask&props->HasOwnership) && !SetTradeOwner(*list,props->Owner)) return false;
    return true;
}
bool SpawnPlacement(TESObjectCELL& cell,const HomePlacement::Stack& stack,PlacementDisplay& display)
{
    auto* base=ResolvePropertyForm(stack.Item.Base);
    auto* mods=ModManager::Get();
    if (!mods || !base || base->IsTemporary() || !Cast<TESBoundObject>(base) ||
        !HomeSnapshot::LooseType(static_cast<uint32_t>(base->formType))) return false;
    auto p=PlacementPoint(stack.Position,0),r=PlacementPoint(stack.Position,3);
    const auto handle=mods->SpawnObject(p,r,&cell,base);
    auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
    if (!ref || !ref->IsTemporary() || ref->baseForm!=base) return false;
    ref->SetSkipSaveFlag(true);
    const auto form=ref->formID;
    {std::scoped_lock lock(placementGuard);protectedPlacements[form]=ref;}
    if (ref->GetParentCellEx()!=&cell || ref->GetHandle().handle.iBits!=handle || !ApplyDisplayProperties(*ref,stack.Item))
    {ref->Disable();ref->Delete();ForgetGuard(form);return false;}
    display.Ref=form;display.Handle=handle;display.Base=base->formID;display.Cell=cell.formID;
    display.Revision=stack.Revision;display.Committed=stack.Position;
    return true;
}
void ApplyPlacementPose(TESObjectREFR& ref,TESObjectCELL& cell,const HomePlacement::Pose& pose)
{
    const auto r=PlacementPoint(pose,3);
    ref.SetRotation(r.x,r.y,r.z);
    ref.MoveTo(&cell,PlacementPoint(pose,0));
}
struct ManagedContainer {uint32_t Slot{};TradeProperties::FormKey Ref;bool Ready{};};
std::optional<ManagedContainer> ManagedHome(const TESObjectREFR* object)
{
    if (!object || !object->baseForm) return {};
    const bool loose=HomeSnapshot::LooseType(static_cast<uint32_t>(object->baseForm->formType));
    if (!loose && object->baseForm->formType!=FormType::Container) return {};
    auto* cell=const_cast<TESObjectREFR*>(object)->GetParentCellEx();
    if (!cell || cell->worldspace) return {};
    if (HomeInstance::ProjectionForm(cell->formID)) return {};
    auto id=CampaignAccess::LocalIdentity(World::Get());
    if (!id) return {};
    auto root=PropertyKey(cell->formID),ref=PropertyKey(object->formID);
    if (!root || !ref) return {};
    const auto slot=CampaignAccess::HomeScope(id->Save.Campaign,id->Save.Character,root->Encode());
    if (!slot) return {};
    const auto status=CampaignAccess::HomeContainerState(id->Save.Campaign,slot,ref->Encode());
    // An explicitly untracked legacy loose reference remains native for its owner.
    // The projection plan rejects that baseline; never invent its balance.
    if (status==3 || (status==2 && !loose)) return {};
    return ManagedContainer{slot,*ref,status==1};
}
bool ProtectHome(const TESObjectREFR* object) noexcept
{
    if (object && (HomeInstance::ProjectionForm(object->formID) || HomePlacementClient::Tracked(object) ||
        HomePlacementClient::LegacyBlocked(object))) return true;
    try {return ManagedHome(object).has_value();}
    catch (...) {return false;}
}
}
bool HomePlacementClient::Tracked(const TESObjectREFR* object) noexcept
{
    if (!object || !object->IsTemporary()) return false;
    std::scoped_lock lock(placementGuard);
    const auto it=protectedPlacements.find(object->formID);
    return it!=protectedPlacements.end() && it->second==object;
}
static std::optional<HomeSnapshot::LegacyStack> CaptureLooseReference(TESObjectREFR& object,bool ignoreRuntimeHavok)
{
    if (!object.IsTemporary() || object.IsDeleted() || object.scale!=100 ||
        !object.baseForm || object.baseForm->IsTemporary() || Cast<Actor>(&object) ||
        !HomeSnapshot::LooseType(static_cast<uint32_t>(object.baseForm->formType)) ||
        NativeTrade::IsProxy(&object) || HomePlacementClient::Tracked(&object)) return {};
    auto base=PropertyKey(object.baseForm->formID);
    auto* extra=object.GetExtraDataList();
    if (extra && extra->HasQuestObjectAlias()) return {};
    auto observed=ReadExtra(extra,ignoreRuntimeHavok);
    if (!base || !observed || observed->Count<=0 || observed->Count>9999) return {};
    auto props=TradeProperties::Decode(observed->Variant);
    if (!props || !PropertiesAvailable(*props)) return {};
    HomeSnapshot::LegacyStack result{object.formID,
        {*base,static_cast<uint32_t>(observed->Count),observed->Variant},
        PlacementPose(object.position,object.rotation)};
    return result.Valid()?std::optional<HomeSnapshot::LegacyStack>(result):std::nullopt;
}

std::optional<HomeSnapshot::LegacyStack> HomePlacementClient::CaptureLegacy(TESObjectREFR& object)
{
    return CaptureLooseReference(object,false);
}

bool LiveDropClient::InspectEssOriginal(uint64_t token,TESObjectREFR& ref,LiveDropEss::Original& result) noexcept
{
    try
    {
        const auto* parent=ref.GetParentCellEx();
        if (!parent || !parent->IsAttached() || ref.IsDisabled()) return false;
        const auto cell=OrdinaryPlacementCell(&ref);
        const auto original=CaptureLooseReference(ref,true);
        if (!cell || !original) return false;
        LiveDropHistory::Placement ground{*cell,original->Transform,original->Value.Variant};
        if (ground.Encode().size()>LiveDropHistory::MaxPlacementBytes) return false;
        result={token,original->Source,original->Value.Count,original->Value.Base,std::move(ground)};
        return true;
    }
    catch (...) {return false;}
}

std::string LiveDropClient::CapturePlacement(TESObjectREFR& ref, const LiveDropMotion::Sample* release) noexcept
{
    try
    {
        const auto cell=OrdinaryPlacementCell(&ref,release);
        const auto observed=CaptureLooseReference(ref,true);
        if (!cell || !observed) return {};
        auto pose=observed->Transform;
        if (release)
            for (size_t i=0;i<3;++i)
            {
                pose[i]=std::bit_cast<uint32_t>(release->Position[i]);
                pose[i+3]=std::bit_cast<uint32_t>(release->Rotation[i]);
            }
        auto payload=LiveDropHistory::Placement{*cell,pose,observed->Value.Variant}.Encode();
        return LiveDropHistory::DecodePlacement(payload)?std::move(payload):std::string{};
    }
    catch (...) { return {}; }
}

static TESObjectCELL* DroppedStackCell(const LiveDropHistory::Snapshot& snapshot, ModManager& mods)
{
    if (!snapshot.Ground) return nullptr;
    const auto& ground=*snapshot.Ground;
    auto* player=PlayerCharacter::Get();
    auto* cell=PropertyForm<TESObjectCELL>(ground.Cell);
    if (!player || !cell || !cell->IsAttached() ||
        HomeInstance::PrivateCell(cell->formID) || HomeInstance::ProjectionForm(cell->formID) ||
        HomeInstance::ManagedCell(cell->formID)) return nullptr;
    if (snapshot.Exterior)
    {
        auto* world=PropertyForm<TESWorldSpace>(snapshot.Location);
        if (!world || player->GetWorldSpace()!=world || cell->worldspace!=world) return nullptr;
        const auto position=PlacementPoint(ground.Pose,0);
        const auto coords=GridCellCoords::CalculateGridCellCoords(position.x,position.y);
        if (mods.GetCellFromCoordinates(coords.X,coords.Y,world,false)!=cell) return nullptr;
    }
    else if (cell->worldspace || player->GetParentCellEx()!=cell ||
        ground.Cell.Plugin!=snapshot.Location.Plugin || ground.Cell.Local!=snapshot.Location.Local) return nullptr;
    return cell;
}

bool LiveDropClient::ReadSettledMotion(const LiveDropHistory::Snapshot& snapshot, LiveDropMotion::Sample& motion) noexcept
{
    try
    {
        if (!snapshot.Settled || !snapshot.Remaining || !snapshot.Ground) return false;
        auto* mods=ModManager::Get();
        const auto* destination=mods?DroppedStackCell(snapshot,*mods):nullptr;
        auto* ref=Reference(snapshot.Token);
        const auto* origin=ref?ref->GetParentCellEx():nullptr;
        if (!destination || !origin || (snapshot.Exterior ? origin->worldspace!=destination->worldspace : origin!=destination) ||
            ref->baseForm!=ResolvePropertyForm(snapshot.Item)) return false;

        const auto& pose=snapshot.Ground->Pose;
        motion.State=LiveDropMotion::Phase::Released;
        for (size_t i=0;i<3;++i)
        {
            motion.Position[i]=std::bit_cast<float>(pose[i]);
            motion.Rotation[i]=std::bit_cast<float>(pose[i+3]);
        }
        return motion.Valid();
    }
    catch (...) { return false; }
}

uint32_t LiveDropClient::SpawnProjection(const LiveDropHistory::Snapshot& snapshot) noexcept
{
    try
    {
        if (!snapshot.Ground || !snapshot.Remaining || snapshot.Remaining>9999) return 0;
        const auto& ground=*snapshot.Ground;
        auto* mods=ModManager::Get();
        auto* cell=mods?DroppedStackCell(snapshot,*mods):nullptr;
        auto* base=Cast<TESBoundObject>(ResolvePropertyForm(snapshot.Item));
        if (!cell || !base || !HomeSnapshot::LooseType(static_cast<uint32_t>(base->formType))) return 0;
        auto position=PlacementPoint(ground.Pose,0), rotation=PlacementPoint(ground.Pose,3);

        const auto properties=TradeProperties::Decode(ground.Variant);
        if (!properties || !PropertiesAvailable(*properties)) return 0;
        const HomeSnapshot::Item item{snapshot.Item,snapshot.Remaining,ground.Variant};
        ScopedInventoryOverride suppress;
        const auto handle=mods->SpawnObject(position,rotation,cell,base);
        auto* ref=handle?TESObjectREFR::GetByHandle(handle):nullptr;
        if (!ref || !ref->IsTemporary() || ref->baseForm!=base) return 0;
        ref->SetSkipSaveFlag(true);
        try
        {
            if (ref->GetParentCellEx()==cell && ref->GetHandle().handle.iBits==handle && ApplyDisplayProperties(*ref,item))
                return handle;
        }
        catch (...) {}
        ref->Disable();ref->Delete();return 0;
    }
    catch (...) { return 0; }
}
bool HomePlacementClient::LegacyBlocked(const TESObjectREFR* object) noexcept
{
    if (!object || !object->IsTemporary() || !object->baseForm || !Scoped(object) ||
        !HomeSnapshot::LooseType(static_cast<uint32_t>(object->baseForm->formType))) return false;
    {
        std::scoped_lock lock(placementGuard);
        if (legacySources.count(object->formID)) return true;
    }
    const auto* cell=object->GetParentCellEx();
    if (!cell || Tracked(object) || HomeInstance::ProjectionForm(cell->formID) ||
        legacyCheckedCell.load()==cell->formID) return false;
    // Until the initial snapshot is reconciled, do not allow native pickup
    // to race its publication. Capture/ExtraData reads stay on the game thread.
    return true;
}
bool HomePlacementClient::Scoped(const TESObjectREFR* object) noexcept
{
    const auto* cell=object?object->GetParentCellEx():nullptr;
    uint32_t mod{},base{};
    return cell && (HomeInstance::ProjectionForm(cell->formID) ||
        (HomeInstance::Encode(cell->formID,mod,base) && (HomeRegistry::Scoped(mod)||HomeRegistry::Pending(mod))));
}
void HomePlacementClient::Forget() noexcept
{
    // After a confirmed world replacement, never dereference prior-world handles.
    placedDisplays.clear();
    {std::scoped_lock lock(placementGuard);protectedPlacements.clear();legacySources.clear();}
    legacyCheckedCell.store(0);reportedLegacyConflicts.clear();
    displayCampaign=displayCharacter=0;displaySlot=displayCell=0;
    placementAt={};++placementEpoch;
}
void HomePlacementClient::Clear() noexcept
{
    // Transient Loading Menu is not a new world; keep the guard until safe.
    if (!CampaignAccess::GameReady()) return;
    while (!placedDisplays.empty()) ErasePlacement(placedDisplays.begin());
    Forget();
}
bool HomePlacementClient::InterceptDrop(const TESObjectREFR* from,const TESBoundObject* item,ExtraDataList* extra,
                                        int32_t count,const NiPoint3* drop,const NiPoint3* rotate) noexcept
{
    // Only the specifically managed residence uses the durable placement
    // transaction. Ordinary drops return to native Skyrim immediately.
    if (!from||from->formID!=0x14||!Scoped(from)) return false;
    if (ScopedInventoryOverride::IsOverriden()) return true;
    try
    {
        const auto slot=ScopedSlot(from);
        const auto* cell=from->GetParentCellEx();
        // Already recorded ordinary world stacks are still replayed and
        // collected by the existing WorldPlacements path; no new ones here.
        if (!slot||!cell||!item||item->IsTemporary()||count<=0||count>9999||
            !HomeSnapshot::LooseType(static_cast<uint32_t>(item->formType))) return true;
        const auto selected=ReadExtra(extra);
        if (!selected || (extra && extra->HasQuestObjectAlias()) ||
            (!selected->Variant.empty() && count>selected->Count)) return true;
        const auto form=item->formID,cellId=cell->formID;
        auto position=from->position;
        if (drop) position=*drop;
        else {position.x+=60.f*std::sin(from->rotation.z);position.y+=60.f*std::cos(from->rotation.z);position.z+=40.f;}
        NiPoint3 rotation{};if (rotate) rotation=*rotate;
        const auto pose=PlacementPose(position,rotation);
        if (!HomePlacement::Valid(pose)) return true;
        const auto epoch=placementEpoch.load();
        World::Get().GetRunner().Queue([slot,cellId,form,count,selected,pose,epoch]()
        {
            auto& world=World::Get();auto* player=PlayerCharacter::Get();
            if (placementEpoch.load()!=epoch || !player || !player->GetParentCellEx() ||
                player->GetParentCellEx()->formID!=cellId || ScopedSlot(player)!=slot ||
                !CampaignAccess::GameReady() || !CampaignAccess::TradeEnabled()) return;
            const auto id=CampaignAccess::Current(world);
            Wallet w;
            if (!id || !GuardPlayer(player) ||
                (slot&&(!CampaignAccess::HomeCanModify(id->Save.Campaign,slot,id->Save.Character)||
                    !CampaignAccess::HomePlacements(id->Save.Campaign,slot)))||
                session || !w.Load(world) || !Ready(w))
            {pollAt={};Utils::ShowHudMessage("Размещение предмета: ожидается готовность журнала. Повторите попытку.");return;}
            const LocalItem key{form,selected->Variant};
            auto props=TradeProperties::Decode(key.second);
            const auto before=ReceiptCount(world,*player,key,false);
            if (!props || !PropertiesAvailable(*props) || !before || *before<count) return;
            if (props->Created && !RecreateEnchant(*props->Created)) return;
            PartyTrade request{TradeOp::HomePlace,slot,0,w.Cursor(),static_cast<uint32_t>(count),w.Stream()};
            request.Text=HomePlacement::EncodePose(pose).c_str();request.Variant=key.second.c_str();
            request.BeforePlusOne=static_cast<uint32_t>(*before+1);
            if (world.GetModSystem().GetServerModId(form,request.Item) && Send(request))
            {walletReady=false;pollAt={};}
        });
    }
    catch (...) {spdlog::error("STM: failed to queue campaign drop");}
    return true;
}
void HomePlacementClient::Update(World& world) noexcept
{
    try
    {
        if (!CampaignAccess::GameReady()) return;
        auto* player=PlayerCharacter::Get();
        auto* cell=player?player->GetParentCellEx():nullptr;
        const auto slot=ScopedSlot(player);
        const auto ordinary=slot?std::nullopt:OrdinaryPlacementCell(player);
        const auto id=(slot||ordinary)?CampaignAccess::Current(world):std::nullopt;
        if (!id || !cell || (!slot&&!ordinary))
        {
            if (displayCell) Clear();
            return;
        }
        if (displayCampaign!=id->Save.Campaign || displayCharacter!=id->Save.Character ||
            displaySlot!=slot || displayCell!=cell->formID)
        {
            Clear();displayCampaign=id->Save.Campaign;displayCharacter=id->Save.Character;
            displaySlot=slot;displayCell=cell->formID;
        }
        GuardPlayer(player);
        const auto now=Clock::now();
        if (!cell->IsAttached() || now<placementAt) return;
        placementAt=now+200ms;
        const auto bytes=slot?CampaignAccess::HomeBaseline(displayCampaign,slot):std::nullopt;
        const auto baseline=bytes?HomeSnapshot::Decode(*bytes):std::nullopt;
        const auto stacks=slot?CampaignAccess::HomePlacements(displayCampaign,slot):CampaignAccess::WorldPlacements(displayCampaign,*ordinary);
        if ((slot&&!baseline)||!stacks) return;
        std::set<uint32_t> conflicts;
        if (baseline&&!HomeInstance::ProjectionForm(cell->formID))
        {
            // Reserve the original even after its ledger balance is zero.
            for (const auto& source:baseline->Legacy)
            {
                {std::scoped_lock lock(placementGuard);legacySources.insert(source.Source);}
                auto* native=Cast<TESObjectREFR>(TESForm::GetById(source.Source));
                if (!native || native->IsDeleted()) continue;
                if (native->GetParentCellEx()!=cell || Tracked(native))
                {conflicts.insert(source.Source);continue;}
                const auto actual=CaptureLegacy(*native);
                if (!actual || !SameLegacyItem(*actual,source))
                {conflicts.insert(source.Source);continue;}
                if (!native->IsDisabled()) native->Disable();
                if (!native->IsDisabled()) conflicts.insert(source.Source);
            }
        }
        for (auto source:conflicts)
            if (reportedLegacyConflicts.insert(source).second)
                Utils::ShowHudMessage("Не удалось сопоставить прежний предмет дома. Исходный объект сохранён.");
        legacyCheckedCell.store(cell->formID);
        const bool modify=CampaignAccess::TradeEnabled() &&
            (!slot||CampaignAccess::HomeCanModify(displayCampaign,slot,displayCharacter));
        const auto grabbed=GrabbedHandle(*player);
        std::set<std::string> seen;
        for (const auto& stack:*stacks)
        {
            const auto account=stack.Id.Encode();
            if (stack.Id.LegacySource && conflicts.count(stack.Id.LegacySource)) continue;
            seen.insert(account);
            auto it=placedDisplays.try_emplace(account).first;
            auto& d=it->second;
            auto* object=DisplayRef(d);
            if (!object)
            {
                ForgetGuard(d.Ref);d={};
                if (!SpawnPlacement(*cell,stack,d))
                {placedDisplays.erase(it);continue;}
                object=DisplayRef(d);
                if (!object) {ForgetGuard(d.Ref);placedDisplays.erase(it);continue;}
                if (!stack.Id.LegacySource && stack.Id.Creator==displayCharacter && !stack.Revision) d.ObserveUntil=now+4s;
            }
            if (object->GetParentCellEx()!=cell)
            {
                ApplyPlacementPose(*object,*cell,stack.Position);
                if (object->GetParentCellEx()!=cell) {ErasePlacement(it);continue;}
            }
            if (stack.Revision!=d.Revision)
            {
                const bool acknowledged=d.Pending && *d.Pending==stack.Position;
                d.Revision=stack.Revision;d.Committed=stack.Position;d.Pending.reset();
                if (!acknowledged) {ApplyPlacementPose(*object,*cell,stack.Position);d.ObserveUntil={};}
            }
            d.Handle=object->GetHandle().handle.iBits;
            const bool holding=grabbed && grabbed==d.Handle;
            if (d.Grabbed && !holding) d.ObserveUntil=now+4s;
            d.Grabbed=holding;
            const auto pose=PlacementPose(object->position,object->rotation);
            if (!HomePlacement::Valid(pose)) continue;
            const bool observing=modify && (holding || now<d.ObserveUntil);
            if (!observing)
            {
                // Observer physics is not an authoritative move.
                if (now<d.Retry) continue;
                d.Pending.reset();
                if (HomePlacement::Different(pose,d.Committed))
                    {ApplyPlacementPose(*object,*cell,d.Committed);d.Retry=now+1s;}
                continue;
            }
            if (now<d.Retry || d.Revision==UINT32_MAX ||
                !HomePlacement::Different(pose,d.Committed)) continue;
            Wallet w;
            if (session || !w.Load(world) || !Ready(w)) continue;
            HomePlacement::Move move{account,d.Revision+1,pose};
            PartyTrade request{TradeOp::HomeMove,slot,0,w.Cursor(),0,w.Stream()};
            request.Text=move.Encode().c_str();
            d.Retry=now+2s;
            if (Send(request)) d.Pending=pose;
        }
        for (auto it=placedDisplays.begin();it!=placedDisplays.end();)
            if (!seen.count(it->first)) {auto stale=it++;ErasePlacement(stale);}
            else ++it;
    }
    catch (...) {spdlog::error("STM: residential placement projection update failed");}
}
bool InnRentalClient::LocalVariable(const Actor* actor) noexcept
{
    try
    {
        if(!actor||!actor->baseForm||!World::Exists()||!HomeEstateConstruction::SharedMode()||
            CampaignAccess::Mode()==CampaignReplication::Link::Mode::Disabled)return false;
        const auto key=PropertyKey(actor->baseForm->formID);
        return key&&HomeInn::Keeper(key->Plugin,key->Local);
    }
    catch (...) {return false;}
}
namespace
{
bool IsSleepFurniture(const TESObjectREFR* ref)
{
    if(!ref||!ref->baseForm||static_cast<uint32_t>(ref->baseForm->formType)!=40||
        ref->IsDeleted()||ref->IsDisabled())return false;
    // TESFurniture::furnFlags, 0xE4, kCanSleep (CommonLibSSE-NG AE).
    uint32_t flags{};
    std::memcpy(&flags,reinterpret_cast<const char*>(ref->baseForm)+0xE4,sizeof(flags));
    return (flags&0x80000000u)!=0;
}
TESForm* ExplicitResidenceOwner(const TESObjectREFR* ref)
{
    using GetOwner=TESForm*(const TESObjectREFR*);
    const auto* get=Address<GetOwner>(20194);
    return get&&ref?get(ref):nullptr;
}
TESForm* ResidenceOwner(const TESObjectREFR* ref,TESObjectCELL* cell)
{
    if(auto* owner=ExplicitResidenceOwner(ref))return owner;
    auto& vm=World::Get().ctx().at<PapyrusService>();
    const auto* actor=vm.Get("Cell","GetActorOwner");
    const auto* faction=vm.Get("Cell","GetFactionOwner");
    if(!actor||!faction||!cell)return nullptr;
    if(auto* owner=PapyrusFunction<TESNPC*,TESObjectCELL>(actor)(cell))return owner;
    return PapyrusFunction<TESFaction*,TESObjectCELL>(faction)(cell);
}
bool PlayerOwns(const TESForm* owner,const PlayerCharacter& player)
{return owner&&(owner->formID==7||owner==player.baseForm);}
bool GrantedOwner(TESForm* owner,PlayerCharacter& player)
{
    if(PlayerOwns(owner,player))return true;
    if(!owner||owner->formType!=static_cast<FormType>(0x0B))return false;
    auto& vm=World::Get().ctx().at<PapyrusService>();
    const auto* rank=vm.Get("Actor","GetFactionRank");
    return rank&&PapyrusFunction<int32_t,Actor,TESFaction*>(rank)(&player,static_cast<TESFaction*>(owner))>=0;
}
bool NativeAllowed(const TESObjectREFR* ref)
{
    if(!ref)return false;
    const auto* offLimits=World::Get().ctx().at<PapyrusService>().Get("ObjectReference","IsOffLimits");
    return offLimits&&!PapyrusFunction<bool,TESObjectREFR>(offLimits)(const_cast<TESObjectREFR*>(ref));
}
}
bool InnRentalClient::CanSleepAt(const TESObjectREFR* bed) noexcept
{
    try
    {
        if(!World::Exists()||VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0"||!IsSleepFurniture(bed))return false;
        auto* player=PlayerCharacter::Get();
        return player&&!player->IsDead()&&player->GetParentCellEx()==bed->GetParentCellEx()&&
            glm::distance(glm::vec3(player->position),glm::vec3(bed->position))<=420.f&&
            std::abs(player->position.z-bed->position.z)<=128.f&&NativeAllowed(bed);
    }
    catch (...) {return false;}
}
const HomeInn::Room* InnRentalClient::RentedRoom(const TESObjectREFR* object) noexcept
{
    try
    {
        if(!object||!object->baseForm||object->baseForm->formType!=FormType::Container||
            object->IsTemporary()||object->IsDeleted()||object->IsDisabled()||
            !World::Exists()||!HomeEstateConstruction::SharedMode()||
            CampaignAccess::Mode()!=CampaignReplication::Link::Mode::Ready||
            VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0")return nullptr;
        auto* player=PlayerCharacter::Get();
        auto* cell=object->GetParentCellEx();
        if(!player||!player->baseForm||!cell||cell->worldspace||player->GetParentCellEx()!=cell||
            HomeInstance::PrivateCell(cell->formID))return nullptr;
        const auto ck=PropertyKey(cell->formID),rk=PropertyKey(object->formID),bk=PropertyKey(object->baseForm->formID);
        if(!ck||!rk||!bk||
            (ck->Plugin=="skyrim.esm"&&HomeCityPurchase::Find(ck->Local))||
            ck->Plugin=="hearthfires.esm")return nullptr;
        const auto* room=HomeInn::Storage(ck->Plugin,ck->Local,rk->Plugin,rk->Local);
        if(!room||bk->Encode()!=room->BaseKey().Encode()||
            !HomeInn::Near(*room,object->position.x,object->position.y,object->position.z,96.f)||
            !HomeInn::Near(*room,player->position.x,player->position.y,player->position.z))return nullptr;
        if(const auto* lock=object->GetLock();lock&&lock->IsLocked())return nullptr;
        for(const auto& key:{room->BedKey(),room->AltKey()})
        {
            if(!key.Valid())continue;
            auto* bed=Cast<TESObjectREFR>(ResolvePropertyForm(key));
            if(!IsSleepFurniture(bed)||bed->GetParentCellEx()!=cell)continue;
            if(room->Rental)
            {
                if(PlayerOwns(ExplicitResidenceOwner(bed),*player))return room;
                continue;
            }
            // Native rank/ownership and the engine's full ownership check
            // are both required. Friendship alone is not a storage grant.
            auto* bedOwner=ResidenceOwner(bed,cell);
            auto* storageOwner=ResidenceOwner(object,cell);
            if(!GrantedOwner(bedOwner,*player)||!NativeAllowed(bed)||!NativeAllowed(object))continue;
            if(storageOwner&&!GrantedOwner(storageOwner,*player))continue;
            const auto* direct=ExplicitResidenceOwner(object);
            if(direct&&direct!=bedOwner&&!PlayerOwns(direct,*player))continue;
            return room;
        }
        return nullptr;
    }
    catch (...) {return nullptr;}
}
bool NativeTrade::IsProxy(const TESObjectREFR* object) noexcept
{
    const auto id=proxyId.load();
    return id && object && object->formID==id;
}
namespace
{
struct EstateContainerAddress
{
    HomeSharedStorage::Address Address;
    TradeProperties::FormKey Room,Base;
};
std::optional<EstateContainerAddress> OriginalEstateContainer(const TESObjectREFR* object)
{
    if(!object||!object->baseForm||object->baseForm->formType!=FormType::Container||
        !HomeEstateConstruction::SharedMode()||!World::Exists()||
        CampaignAccess::Mode()==CampaignReplication::Link::Mode::Disabled)return {};
    const auto* cell=object->GetParentCellEx();
    if(!cell||cell->worldspace)return {};
    const auto room=PropertyKey(cell->formID),ref=PropertyKey(object->formID),base=PropertyKey(object->baseForm->formID);
    const auto* plot=room?HomeSharedStorage::NativeEstate(*room):nullptr;
    if(!plot||!ref||!base||object->IsTemporary())return {};
    return EstateContainerAddress{{plot->Cell,*ref},*room,*base};
}
bool EstateCandidate(TESObjectREFR* object,const EstateContainerAddress& a)
{
    auto* player=PlayerCharacter::Get();
    const auto* plot=HomeCityPurchase::Find(a.Address.Cell);
    if(!player||!plot||object->GetParentCellEx()!=player->GetParentCellEx()||
        object->IsDisabled()||object->IsDeleted()||!object->GetNiNode()||!NativeAllowed(object))return false;
    auto* extra=object->GetExtraDataList();
    if(extra&&extra->HasQuestObjectAlias())return false;
    const auto* blocked=World::Get().ctx().at<PapyrusService>().Get("ObjectReference","IsActivationBlocked");
    if(!blocked||PapyrusFunction<bool,TESObjectREFR>(blocked)(object))return false;
    return CityHomeClient::EstateStorageCandidate(plot->EstateQuest,object);
}
}
bool NativeTrade::EstateInteriorContainer(const TESObjectREFR* object) noexcept
{
    try{return OriginalEstateContainer(object).has_value();}
    catch(...){return false;}
}
bool NativeTrade::IsSharedContainer(const TESObjectREFR* object) noexcept
{
    try
    {
        if(!object||!object->baseForm||object->baseForm->formType!=FormType::Container||
            object->IsTemporary()||!HomeEstateConstruction::SharedMode()||!World::Exists())return false;
        const auto mode=CampaignAccess::Mode();
        if(mode==CampaignReplication::Link::Mode::Disabled)return false;
        const auto* cell=const_cast<TESObjectREFR*>(object)->GetParentCellEx();
        if(!cell||cell->worldspace||HomeInstance::PrivateCell(cell->formID))return false;
        const auto* house=HomeCityPurchase::Find(cell->formID);
        if(house&&!house->Parent&&!house->EstateQuest)
            return mode!=CampaignReplication::Link::Mode::Ready||CampaignAccess::NativeSharedCityHome(cell->formID);
        if(const auto estate=OriginalEstateContainer(object))
            return estateOpening.load()==object->formID||sharedTarget.load()==object->formID||
                CampaignAccess::NativeEstateStorage(estate->Address,estate->Room,estate->Base,true);
        const auto room=PropertyKey(cell->formID),ref=PropertyKey(object->formID),base=PropertyKey(object->baseForm->formID);
        const auto& catalog=HomeEstateCatalog::Host();
        const auto address=room&&ref&&base?HomeSharedStorage::FromRoom(*room,*ref,catalog?&*catalog:nullptr,&*base):std::nullopt;
        return address&&(mode!=CampaignReplication::Link::Mode::Ready||CampaignAccess::NativeSharedStorage(*address));
    }
    catch (...) {return false;}
}
bool Workbench::MaterialObserverReady() noexcept
{
    try{return CraftRange().has_value()&&GuardPlayer(PlayerCharacter::Get());}
    catch(...){return false;}
}
Workbench::MaterialRecovery Workbench::RecoverMaterials(const std::vector<HomeSnapshot::Item>& items) noexcept
{
    try{return RecoverCraftMaterials(items);}
    catch(...){return MaterialRecovery::Failed;}
}
bool NativeTrade::BlockAdd(const TESObjectREFR* to,const TESObjectREFR* from) noexcept
{
    if(IsSharedContainer(to)||IsSharedContainer(from))
        return !(shadowMutation&&to&&to->formID==sharedTarget.load()&&!from);
    if (ProtectHome(to) || ProtectHome(from)) return true;
    if (HomeActorProtection::Resident(to) || HomeActorProtection::Resident(from))
        return !(ScopedInventoryOverride::IsOverriden() && !from && HomeActorProtection::Resident(to));
    if (shadowMutation && IsProxy(to) && !from) return false;
    return IsProxy(to)||IsProxy(from);
}
bool NativeTrade::BlockRemove(const TESObjectREFR* from,const TESObjectREFR* to,
                              const TESBoundObject* item,int32_t count,ExtraDataList* extra) noexcept
{
    const bool sharedFrom=IsSharedContainer(from),sharedTo=IsSharedContainer(to);
    if(sharedFrom||sharedTo)
    {
        const auto target=sharedTarget.load();
        if(!target||(sharedFrom&&from->formID!=target)||(sharedTo&&to->formID!=target))return true;
    }
    else
    {
        if (ProtectHome(from) || ProtectHome(to)) return true;
        if (HomeActorProtection::Resident(from) || HomeActorProtection::Resident(to))
            return !(ScopedInventoryOverride::IsOverriden() && !to && HomeActorProtection::Resident(from));
    }
    const bool source=sharedFrom||IsProxy(from), destination=sharedTo||IsProxy(to);
    if (!source && !destination) return false;
    if (shadowMutation && source && !to) return false;
    if((sharedFrom||sharedTo)&&sharedControlsBlocked.load())return true;
    const auto token=nativeToken.load();
    // Always suppress native mutations involving this reference, including
    // stale menu callbacks, direct transfers and TakeAll loops.
    if (!token || source==destination || !item || count<=0 ||
        (source ? (!to || to->formID!=0x14) : (!from || from->formID!=0x14))) return true;
    if(rescueFall.load()&&(source||!RescueEligible(TESForm::GetById(item->formID))))return true;
    const auto selected=ReadExtra(extra);
    if(rescueFall.load()&&(!selected||!selected->Variant.empty()))return true;
    const auto id=item->formID;
    World::Get().GetRunner().Queue([token,id,count,source,selected]()
    {
        auto& world=World::Get();
        if (nativeToken.load()!=token || !world.GetTransport().IsOnline() ||
            !CampaignAccess::GameReady() || !NativeMenuOpen() || sharedControlsBlocked.load()) return;
        if (!selected || (!selected->Variant.empty() && count>selected->Count))
        {
            Utils::ShowHudMessage("Этот экземпляр пока нельзя передать через обмен.");
            return;
        }
        if (nativeIntents.size()>=128)
        {Utils::ShowHudMessage("Дождитесь завершения перемещений.");return;}
        nativeIntents.push_back({{id,selected->Variant},static_cast<uint32_t>(count),source});
    });
    return true;
}

uint32_t OverlayService::TradePeer(uint32_t form) const noexcept
{
    if (!form || !m_transport.IsOnline()) return UINT32_MAX;
    auto view=m_world.view<PlayerComponent,FormIdComponent>();
    for (auto e:view)
        if (view.get<FormIdComponent>(e).Id==form)
        {
            const auto id=view.get<PlayerComponent>(e).Id;
            if (id!=m_transport.GetLocalPlayerId()) return id;
        }
    return UINT32_MAX;
}
bool OverlayService::TryTrade(uint32_t form) noexcept
{
    auto* object=Cast<TESObjectREFR>(TESForm::GetById(form));
    if (object && !HomePlacementClient::Tracked(object) && HomePlacementClient::LegacyBlocked(object)) return true;
    if (object && HomePlacementClient::Tracked(object))
    {
        const auto found=FindPlacement(object);
        const auto id=CampaignAccess::Current(m_world);
        auto* player=PlayerCharacter::Get();
        const auto slot=ScopedSlot(player);
        Wallet w;
        const auto ordinary=slot?std::nullopt:OrdinaryPlacementCell(player);
        if (found==placedDisplays.end() || !id || !player || (!slot&&!ordinary) || slot!=displaySlot ||
            object->GetParentCellEx()!=player->GetParentCellEx() ||
            !CampaignAccess::TradeEnabled() || session || m_active || !w.Load(m_world) || !Ready(w) ||
            (slot&&!CampaignAccess::HomeCanModify(id->Save.Campaign,slot,id->Save.Character)))
        {pollAt={};return true;}
        const auto stacks=slot?CampaignAccess::HomePlacements(id->Save.Campaign,slot):CampaignAccess::WorldPlacements(id->Save.Campaign,*ordinary);
        if (!stacks) return true;
        const auto stack=std::find_if(stacks->begin(),stacks->end(),[&](const auto& x){return x.Id.Encode()==found->first;});
        if (stack==stacks->end()) return true;
        auto* base=ResolvePropertyForm(stack->Item.Base);
        const auto props=TradeProperties::Decode(stack->Item.Variant);
        if (!base || base!=object->baseForm || !props || !PropertiesAvailable(*props)) return true;
        if (props->Created && !RecreateEnchant(*props->Created)) return true;
        const LocalItem key{base->formID,stack->Item.Variant};
        const auto before=ReceiptCount(m_world,*player,key,true);
        if (!before || *before+stack->Item.Count>INT32_MAX) return true;
        PartyTrade request{TradeOp::HomeTake,slot,0,w.Cursor(),stack->Item.Count,w.Stream()};
        request.Text=found->first.c_str();request.Variant=key.second.c_str();
        request.BeforePlusOne=static_cast<uint32_t>(*before+1);
        if (m_world.GetModSystem().GetServerModId(base->formID,request.Item) && Send(request))
        {walletReady=false;pollAt={};}
        return true;
    }
    if(const auto* point=InnRentalClient::RentedRoom(object))
    {
        Wallet w;
        if(!CampaignAccess::TradeEnabled()||!NativeEnabled()||!m_transport.IsOnline()||
            !w.Load(m_world)||!Ready(w)||session||m_active||sharedOpening)
        {pollAt={};Utils::ShowHudMessage("Личное хранилище: ожидается журнал имущества.");return true;}
        PartyTrade request{TradeOp::InnOpen,0,0,w.Cursor(),0,w.Stream()};
        request.Text=point->Binding().c_str();
        if(!m_world.GetModSystem().GetServerModId(object->formID,request.Item))return true;
        if(Send(request))
        {sharedOpening=form;innPending=true;sharedOpenUntil=Clock::now()+15s;sharedSeed={};}
        else Utils::ShowHudMessage("Не удалось открыть личное хранилище.");
        return true;
    }
    const auto estate=OriginalEstateContainer(object);
    const bool discovered=estate&&EstateCandidate(object,*estate);
    const bool registered=NativeTrade::IsSharedContainer(object);
    if(estate&&!discovered&&registered)
    {Utils::ShowHudMessage("Общий сундук сейчас недоступен.");return true;}
    if(registered||discovered)
    {
        if(const auto* lock=object->GetLock();lock&&lock->IsLocked())return false;
        if(estate&&(Workbench::LumberBusy()||
            !CampaignAccess::NativeEstateStorage(estate->Address,estate->Room,estate->Base,false)))
        {Utils::ShowHudMessage("Общий сундук: ожидается завершение строительства или журнал имущества.");return true;}
        Wallet w;
        auto* player=PlayerCharacter::Get();
        auto* cell=object->GetParentCellEx();
        if(!player||!cell||player->GetParentCellEx()!=cell||object->IsDisabled()||object->IsDeleted()||
            CampaignAccess::Mode()!=CampaignReplication::Link::Mode::Ready||
            (!HomeCityPurchase::Find(cell->formID)&&!NativeAllowed(object))||!CampaignAccess::TradeEnabled()||
            !NativeEnabled()||!m_transport.IsOnline()||!w.Load(m_world)||!Ready(w)||session||m_active||sharedOpening)
        {pollAt={};Utils::ShowHudMessage("Общий сундук: ожидается журнал имущества.");return true;}
        PartyTrade request{TradeOp::HomeOpen,0,0,w.Cursor(),0,w.Stream()};
        if(!m_world.GetModSystem().GetServerModId(object->formID,request.Item))return true;
        // An established container never uploads its local ESS contents.
        if(Send(request)){sharedOpening=form;if(estate)estateOpening.store(form);sharedOpenUntil=Clock::now()+15s;sharedSeed={};}
        else Utils::ShowHudMessage("Не удалось открыть общий сундук.");
        return true;
    }
    if (auto home=ManagedHome(object))
    {
        Wallet w;
        if (object && object->baseForm && HomeSnapshot::LooseType(static_cast<uint32_t>(object->baseForm->formType)))
        {
            // Normal activation, no second physical pickup or scratch menu.
            const auto id=CampaignAccess::Current(m_world);
            if (!home->Ready || !id || !CampaignAccess::TradeEnabled() || session || m_active ||
                !w.Load(m_world) || !Ready(w))
            {pollAt={};Utils::ShowHudMessage("Предмет дома: ожидается журнал имущества.");return true;}
            const auto bytes=CampaignAccess::HomeBaseline(id->Save.Campaign,home->Slot);
            const auto state=bytes?HomeSnapshot::Decode(*bytes):std::nullopt;
            if (!state) return true;
            for (const auto& row:state->Refs)
            {
                if (row.Key.Encode()!=home->Ref.Encode() || row.Inventory!=3 || (row.Flags&3u) ||
                    row.Items.size()!=1) continue;
                const auto& item=row.Items.front();
                auto* base=ResolvePropertyForm(item.Base);
                const auto props=TradeProperties::Decode(item.Variant);
                auto* player=PlayerCharacter::Get();
                if (!base || object->baseForm!=base || !props || !PropertiesAvailable(*props) || !player) return true;
                if (props->Created && !RecreateEnchant(*props->Created)) return true;
                const LocalItem key{base->formID,item.Variant};
                auto before=ReceiptCount(m_world,*player,key,true);
                if (!before || *before+item.Count>INT32_MAX) return true;
                PartyTrade request{TradeOp::Take,home->Slot,0,w.Cursor(),item.Count,w.Stream()};
                request.Text=home->Ref.Encode().c_str();request.Variant=item.Variant.c_str();
                request.BeforePlusOne=static_cast<uint32_t>(*before+1);
                if (!m_world.GetModSystem().GetServerModId(base->formID,request.Item)) return true;
                if (Send(request)) {walletReady=false;pollAt={};}
                return true;
            }
            return true;
        }
        if (!home->Ready || !m_transport.IsOnline() || !CampaignAccess::TradeEnabled() ||
            !NativeEnabled() || !w.Load(m_world) || !Ready(w) || session || m_active)
        {
            pollAt={};
            Utils::ShowHudMessage("Домашний контейнер: ожидается доступ к журналу имущества.");
            return true;
        }
        if (!HomeInstance::ProjectionForm(form))
            if (const auto* lock=object->GetLock();lock && lock->IsLocked()) return false;
        PartyTrade request{TradeOp::HomeOpen,home->Slot,0,w.Cursor(),0,w.Stream()};
        request.Text=home->Ref.Encode().c_str();
        if (!Send(request)) Utils::ShowHudMessage("Не удалось открыть домашний контейнер.");
        return true;
    }
    if (HomeInstance::ProjectionForm(form)) return true;
    const auto id=TradePeer(form);
    if (id==UINT32_MAX) return false;
    auto& life = m_world.ctx().at<PlayerService>();
    if(auto* player=PlayerCharacter::Get();!player||player->actorState.IsBleedingOut())return true;
    Wallet w;
    if (receiptFailure) {Utils::ShowHudMessage("Обмен остановлен: загрузите сохранение до ошибки квитанции.");return true;}
    if (!CampaignAccess::TradeEnabled()) {Utils::ShowHudMessage("Обмен кампании отключён.");return true;}
    if (!w.Load(m_world)) {Utils::ShowHudMessage("Не удалось прочитать данные обмена.");return true;}
    if(session||rescueRequest.Fall||m_active||sharedOpening) return true;
    const auto fallen=life.IsFallenPeer(id);
    const auto fall=fallen?life.FallenToken():0u;
    spdlog::info("STM rescue peer activation: player {}, token {}, wallet ready {}",id,fall,Ready(w));
    if(fallen&&!fall) return true;
    if(Ready(w))
    {
        peerActivation={};
        if(!SendPeerActivation(w,id,fall)) Utils::ShowHudMessage("Не удалось начать обмен.");
    }
    else
    {
        peerActivation={form,id,fall,Clock::now()+5s};
        pollAt={}; // resume this exact activation when the wallet is ready
    }
    return true;
}
void OverlayService::ClearTrade() noexcept
{
    peerActivation={};rescueRequest={};rescueReceipt={};rescueFall.store(0);
    nativeToken.store(0);
    ResetNativeIntents();takeAllRegistered=false;
    shadowCleanupPending=true;cleanupRetry={};
    if (nativeRequested && CampaignAccess::GameReady()) NativeHide();
    ShowChestHud(*this,HomeChestHud::Hidden,0);
    ResetSharedHud();sharedTarget.store(0);CancelSharedOpen();
    nativeRequested=nativeOpened=stockComplete=false;
    stockReceipt={};
    nativeDeadline={};stockRemaining=0;incomingStock.clear();
    if (session && m_pOverlay) m_pOverlay->ExecuteAsync("hideTrade");
    if (ownsUI && m_gameOverlayClient && GetActive()) m_gameOverlayClient->SetUIVisible(false);
    session=peer=0; tradeOpen=ownsUI=dirty=false; buffer.clear(); partner.clear(); pollAt={};
    walletReady=false;readyStream=0;readyCursor=0;
}
void OverlayService::RecheckTradeAfterLoad() noexcept
{
    HomePlacementClient::Forget();
    peerActivation={};rescueReceipt={};rescueRequest={};
    CancelSharedOpen();ResetSharedHud();
    ResetNativeIntents();
    shadowCleanupPending=true;cleanupRetry={};
    // A confirmed world replacement permits a new receipt check, not automatic acceptance.
    // Legacy receipts have no verified before-count; retain their failure latch.
    if (receiptFailure && receiptFailureCampaign)
    {
        receiptFailure=false;
        receiptFailureCampaign=false;
    }
    walletReady=false;readyStream=0;readyCursor=0;lastConflict=UINT32_MAX;pollAt={};
}
void OverlayService::TradeAction(uint32_t token,int action,uint32_t id,uint32_t count) noexcept
{
    if (!session || session!=token) return;
    Wallet w;
    if(action>=int(HomeChestHud::Ask)&&action<=int(HomeChestHud::MakeShared))
    {
        if(!sharedTarget.load()||nativeToken.load()!=token||!hudAvailable||!nativeOpened||
            !NativeMenuOpen()||GetActive()||m_promptOpen||m_showingProgress||m_observerCamera||sharedSwitchPending)return;
        if(action==HomeChestHud::No)
        {
            sharedPrompt=false;sharedControlsBlocked=false;return;
        }
        if(!stockComplete||dirty||nativeAwaiting||!nativeIntents.empty()||!w.Load(m_world)||!Ready(w))return;
        if(action==HomeChestHud::Ask)
        {
            if(sharedEligible!=1||sharedMode||sharedPrompt)return;
            sharedPrompt=true;sharedPromptRevision=sharedRevision;sharedPromptVersion=sharedStockVersion;
            sharedControlsBlocked=true;return;
        }
        const bool assign=action==HomeChestHud::Yes;
        if(assign)
        {
            if(!sharedPrompt)return;
            if(sharedEligible!=1||sharedMode||sharedPromptRevision!=sharedRevision||sharedPromptVersion!=sharedStockVersion)
            {
                sharedPrompt=false;sharedControlsBlocked=false;
                Utils::ShowHudMessage("Содержимое или доступ изменились. Подтвердите заново.");return;
            }
        }
        else if(action!=HomeChestHud::MakeShared||sharedEligible!=2||!sharedMode||sharedPrompt)return;
        PartyTrade request{TradeOp::HomePersonal,sharedRevision,session,w.Cursor(),assign?1u:0u,w.Stream()};
        request.Text=std::to_string(sharedStockVersion).c_str();
        sharedPrompt=false;
        if(Send(request))
        {
            sharedSwitchPending=true;sharedSwitchReply=false;
            sharedExpectedRevision=sharedRevision;sharedSwitchDeadline=Clock::now()+15s;sharedControlsBlocked=true;
        }
        else {sharedControlsBlocked=false;Utils::ShowHudMessage("Не удалось изменить назначение сундука.");}
        return;
    }
    if (action==0) {Send({TradeOp::Close,peer,session}); ClearTrade();return;}
    if (!w.Load(m_world) || !Ready(w)) return;
    PartyTrade e{TradeOp::Accept,peer,session,w.Cursor(),count,w.Stream()};
    if (action==1 && !tradeOpen) {Send(e);return;}
    // Ordinary item transfers originate only from the guarded native menu.
    // CEF may accept/decline an offer or close the session, not move items.
}
void OverlayService::OnTrade(const NotifyPartyTrade& msg) noexcept
{
    auto* p=PlayerCharacter::Get();
    if ((receiptFailure && msg.Event.Op!=TradeOp::Close) || !m_transport.IsOnline() || !m_inGame || !p || !CampaignAccess::GameReady() || !CampaignAccess::TradeEnabled() || !m_pOverlay || !m_gameOverlayClient) return;
    const auto& e=msg.Event;
    using Mode=CampaignReplication::Link::Mode;
    if (CampaignAccess::Mode()!=Mode::Disabled)
    {
        const auto identity=CampaignAccess::Current(m_world);
        if (!identity || e.Campaign!=identity->Save.Campaign || e.Character!=identity->Save.Character) return;
    }
    else if (e.Campaign || e.Character) return;
    Wallet w; if (!w.Load(m_world)) return;
    if (e.Stream && w.Stream() && w.Stream()!=e.Stream) {Utils::ShowHudMessage("Обмен привязан к другому журналу сервера.");return;}
    if(e.Op==TradeOp::RescueOffer)
    {
        auto& life=m_world.ctx().at<PlayerService>();
        const auto& members=m_world.GetPartyService().GetPartyMembers();
        if(session||rescueReceipt.Fall||!e.Session||!e.Stream||e.Cursor!=w.Cursor()||
            !e.Count||e.Count>9999||!e.Item.BaseId||!e.Variant.empty()||!e.BeforePlusOne||
            life.LocalFallenToken()!=e.BeforePlusOne||!p->actorState.IsBleedingOut()||
            members.size()!=2||std::find(members.begin(),members.end(),e.Peer)==members.end())return;
        auto* mod=ModManager::Get()->GetByName(e.Text.c_str());
        if(!mod||!mod->IsLoaded())return;
        const auto id=mod->GetFormId(e.Item.BaseId);
        auto* form=TESForm::GetById(id);
        if(!RescueEligible(form))return;
        const auto before=ReceiptCount(m_world,*p,{id,{}},true);
        if(!before||*before>=INT32_MAX||p->GetItemCountInInventory(form)!=*before)return;
        PartyTrade request{TradeOp::RescueTake,e.BeforePlusOne,e.Session,w.Cursor(),e.Count,e.Stream};
        if(!m_world.GetModSystem().GetServerModId(id,request.Item))return;
        request.BeforePlusOne=static_cast<uint32_t>(*before+1);
        if(Send(request))
        {rescueReceipt={e.Stream,w.Cursor()+1,e.BeforePlusOne,id,e.Count,*before,e.Session};walletReady=false;pollAt={};}
        return;
    }
    if (e.Op==TradeOp::ReturnOffer)
    {
        walletReady=false;
        if (session || !e.Stream || e.Cursor!=w.Cursor() || !e.Count || e.Count>9999 || !e.Item.BaseId || p->IsDead()) return;
        auto* manager=ModManager::Get();
        auto* mod=manager?manager->GetByName(e.Text.c_str()):nullptr;
        if (!mod || !mod->IsLoaded()) return;
        const auto id=mod->GetFormId(e.Item.BaseId);
        auto* form=TESForm::GetById(id);
        if (!form || !Cast<TESBoundObject>(form))
        {
            if (lastConflict!=e.Cursor) {lastConflict=e.Cursor;Utils::ShowHudMessage("Возврат обмена приостановлен: предмет недоступен или имеет особые свойства.");}
            return;
        }
        const LocalItem key{id,{e.Variant.data(),e.Variant.size()}};
        const auto before=ReceiptCount(m_world,*p,key,true);
        if (!before || *before+e.Count>INT32_MAX)
        {
            if (lastConflict!=e.Cursor) {lastConflict=e.Cursor;Utils::ShowHudMessage("Возврат обмена приостановлен: инвентарь не соответствует записи.");}
            return;
        }
        PartyTrade request{TradeOp::Return,0,0,w.Cursor(),e.Count,e.Stream};
        if (!m_world.GetModSystem().GetServerModId(id,request.Item)) return;
        request.BeforePlusOne=static_cast<uint32_t>(*before+1);request.Variant=e.Variant;
        Send(request);return;
    }
    if (e.Op==TradeOp::Receipt)
    {
        if (!e.Stream || e.Cursor!=w.Cursor()+1 || !e.Count || e.Count>9999 || !e.Item.BaseId || p->IsDead() || !p->GetNiNode()) return;
        if (e.Peer>1) return;
        const int count=(e.Peer?1:-1)*int(e.Count);
        walletReady=false;
        // A receipt can arrive ahead of its authoritative journal record.
        // Retry promptly instead of waiting for the idle wallet poll.
        const auto retry=Clock::now()+250ms;
        if (pollAt>retry) pollAt=retry;
        const int64_t checkpoint=e.BeforePlusOne?static_cast<int64_t>(e.BeforePlusOne)-1:-1;
        if(e.Session)
        {
            // U receipts already consume confirmed escrow. Validate the durable
            // operation before retiring it, even if the native item or the
            // transient fall context is no longer available.
            if(count<=0||!e.Variant.empty()||checkpoint<0||
                e.BeforePlusOne>0x80000000u)return;
            if(CampaignAccess::Mode()!=Mode::Disabled&&!CampaignAccess::ConfirmReceipt(m_world,e.Stream,w.Stream(),w.Cursor(),e.Cursor,
                {e.Text.data(),e.Text.size()},e.Item.BaseId,count,checkpoint,{},e.Session))return;
            auto& life=m_world.ctx().at<PlayerService>();
            auto* mod=ModManager::Get()->GetByName(e.Text.c_str());
            const auto id=mod&&mod->IsLoaded()?mod->GetFormId(e.Item.BaseId):0u;
            const auto r=rescueReceipt;
            const bool mayApply=id&&r.Stream==e.Stream&&r.Cursor==e.Cursor&&r.Fall==e.Session&&
                r.Item==id&&r.Count==e.Count&&r.Before==checkpoint&&life.LocalFallenToken()==e.Session&&
                p->actorState.IsBleedingOut();
            // The live authorization is one-shot. Never reapply a committed
            // effect after a disconnect, rollback, or uncertain native result.
            rescueReceipt={};
            const bool applied=mayApply&&ApplyRescueNative(m_world,*p,id,e.Count,checkpoint);
            if (mayApply && !applied && p->actorState.IsBleedingOut() && p->GetActorValue(ActorValueInfo::kHealth)<=0.f)
                p->SetNoBleedoutRecovery(true);
            spdlog::info("STM rescue potion dispatched: player {}, token {}, cursor {}, authorized {}, native accepted {}",m_transport.GetLocalPlayerId(),e.Session,e.Cursor,mayApply,applied);
            if(applied)life.ObserveRescuePotion();
            if(!w.Write(e.Stream,e.Cursor))
            {
                receiptFailure=true;receiptFailureCampaign=CampaignAccess::Mode()==Mode::Ready;
                ClearTrade();Utils::ShowHudMessage("Лечение остановлено: не удалось сохранить квитанцию. Не сохраняйте игру.");
                return;
            }
            if(!applied)
            {
                spdlog::warn("Rescue receipt {} settled without confirmed effect; no replay or inventory credit",e.Cursor);
                Utils::ShowHudMessage("Зелье израсходовано. Результат лечения не подтверждён.");
            }
            walletReady=false;pollAt={};return;
        }
        auto* mod=ModManager::Get()->GetByName(e.Text.c_str());
        if (!mod || !mod->IsLoaded()) return;
        const auto id=mod->GetFormId(e.Item.BaseId);
        auto* form=TESForm::GetById(id);
        if (!form || !Cast<TESBoundObject>(form)) return;
        const LocalItem key{id,{e.Variant.data(),e.Variant.size()}};
        if (!TradeProperties::Decode(key.second)) return;
        if (CampaignAccess::Mode()!=Mode::Disabled)
        {
            if (!CampaignAccess::ConfirmReceipt(m_world,e.Stream,w.Stream(),w.Cursor(),e.Cursor,
                                           {e.Text.data(),e.Text.size()},e.Item.BaseId,count,checkpoint,key.second))
                return; // replica may still be behind; poll again after it catches up
        }
        if (CampaignAccess::Mode()!=Mode::Disabled || checkpoint>=0)
        {
            const auto actual=ReceiptCount(m_world,*p,key,count>0);
            TradeLedger::Row row{"","","",e.Item.BaseId,count,checkpoint,false,key.second};
            if (!actual || !TradeLedger::CanApply(row,*actual))
            {
                if (lastConflict!=e.Cursor)
                {
                    lastConflict=e.Cursor;
                    spdlog::warn("Trade recovery conflict at receipt {}: expected {}, found {}",e.Cursor,checkpoint,actual.value_or(-1));
                    Utils::ShowHudMessage("Обмен приостановлен: имущество не соответствует квитанции.");
                }
                ClearTrade();
                return;
            }
        }
        const auto before=ReceiptCount(m_world,*p,key,count>0);
        if (!before || (count<0 && *before<-count) || *before+count>INT32_MAX) return;
        const auto totalBefore=p->GetItemCountInInventory(form);
        if (totalBefore<0 || totalBefore+count<0 || totalBefore+count>INT32_MAX) return;
        Inventory::Entry item{};
        if (!m_world.GetModSystem().GetServerModId(id,item.BaseId)) return;
        item.Count=count;
        // Preserve ordinary STR player inventory synchronization. Only the
        // local display copy suppresses inventory events.
        bool changed=true;
        if (key.second.empty()) p->AddOrRemoveItem(item,true);
        else changed=ChangeVariant(*p,key,count);
        static const BSFixedString inventoryMenu("InventoryMenu");
        const bool exchangeMenu = nativeRequested && NativeMenuOpen() && !sharedTarget.load();
        if (exchangeMenu)
            QueueContainerStockRefresh(*p);
        else if ((nativeRequested && NativeMenuOpen()) || (UI::Get() && UI::Get()->GetMenuOpen(inventoryMenu)))
        {
            using Refresh=void(TESObjectREFR*,const TESBoundObject*);
            if (auto* refresh=Address<Refresh>(52849)) refresh(p,Cast<TESBoundObject>(form));
        }
        const auto after=ReceiptCount(m_world,*p,key,count>0);
        if (!changed || !after || *after!=*before+count ||
            p->GetItemCountInInventory(form)!=totalBefore+count || !w.Write(e.Stream,e.Cursor))
        {
            receiptFailure=true;
            receiptFailureCampaign=CampaignAccess::Mode()==Mode::Ready;
            spdlog::error("Trade receipt {} has uncertain local result; stop further trade until save recovery",e.Cursor);
            ClearTrade();
            Utils::ShowHudMessage("Обмен остановлен: ошибка квитанции. Не сохраняйте игру.");
            return;
        }
        spdlog::info("STM native trade receipt applied: session {}, player {}, cursor {}, base {:X}, before {}, after {}",session,m_transport.GetLocalPlayerId(),e.Cursor,id,*before,*after);
        nativeAwaiting=false;nativeReceiptDeadline={};
        lastConflict=UINT32_MAX;
        // The native debit/credit and cursor have been verified. Acknowledge
        // now, rather than waiting for another UI action or frame poll.
        // Keep the existing poll as a retry if transport delivery fails.
        const bool acknowledged=Send({TradeOp::Poll,peer,session,w.Cursor(),0,w.Stream()});
        spdlog::info("STM native trade receipt ack: session {}, player {}, cursor {}, sent {}",session,m_transport.GetLocalPlayerId(),e.Cursor,acknowledged);
        pollAt=acknowledged?Clock::now()+250ms:Clock::time_point{}; return;
    }
    if (e.Op==TradeOp::Ready)
    {
        if (e.Stream && e.Cursor==w.Cursor() && (!w.Stream() || e.Stream==w.Stream()))
        { walletReady=true;readyCursor=e.Cursor;readyStream=e.Stream;lastConflict=UINT32_MAX; }
        return;
    }
    if (e.Op==TradeOp::RecoveryConflict)
    {
        walletReady=false;
        if (lastConflict!=w.Cursor())
        {
            lastConflict=w.Cursor();
            Utils::ShowHudMessage("Обмен приостановлен: сохранение или журнал несовместимы.");
        }
        ClearTrade();return;
    }
    if (e.Op==TradeOp::Error)
    {
        // A rejected, uncommitted rescue request must not suppress all
        // subsequent offers. Only the matching authoritative rejection may
        // retire it; timeouts and unrelated errors prove no such outcome.
        if(rescueReceipt.Fall&&e.Stream&&e.Stream==rescueReceipt.Stream&&
            e.Session==rescueReceipt.Session&&e.Cursor==w.Cursor()&&
            rescueReceipt.Cursor==w.Cursor()+1)
            rescueReceipt={};
        peerActivation={};CancelSharedOpen();
        ResetNativeIntents();walletReady=false;pollAt={};
        Utils::ShowHudMessage(e.Text.empty()?"Сервер не подтвердил операцию обмена.":e.Text.c_str());return;
    }
    if(e.Op==TradeOp::HomeStockNeeded)
    {
        const auto form=m_world.GetModSystem().GetGameId(e.Item);
        auto* object=Cast<TESObjectREFR>(TESForm::GetById(form));
        if(innPending||!sharedOpening||sharedOpening!=form||session||!sharedSeed.Bytes.empty()||
            !NativeTrade::IsSharedContainer(object)||!Ready(w)||e.Cursor!=w.Cursor()||
            !e.Stream||(w.Stream()&&e.Stream!=w.Stream()))return;
        if(!object||object->IsDeleted()||object->IsDisabled()||
            object->GetParentCellEx()!=p->GetParentCellEx())
        {CancelSharedOpen();return;}
        if(const auto* lock=object->GetLock();lock&&lock->IsLocked())
        {CancelSharedOpen();return;}
        if(const auto estate=OriginalEstateContainer(object);estate&&
            (!EstateCandidate(object,*estate)||Workbench::LumberBusy()||
             !CampaignAccess::NativeEstateStorage(estate->Address,estate->Room,estate->Base,false)))
        {CancelSharedOpen();return;}
        const auto key=PropertyKey(object->formID),base=PropertyKey(object->baseForm->formID);
        const auto items=HomeInventory::Capture(*object);
        if(!key||!base||!items){CancelSharedOpen();Utils::ShowHudMessage("Не удалось прочитать содержимое общего сундука.");return;}
        HomeSnapshot::Ref row;
        row.Key=*key;row.Base=*base;row.Type=28;row.Inventory=1;row.Scale=object->scale;row.Items=*items;
        const std::array<float,6> pose{object->position.x,object->position.y,object->position.z,
            object->rotation.x,object->rotation.y,object->rotation.z};
        for(size_t i=0;i<pose.size();++i)row.Transform[i]=std::bit_cast<uint32_t>(pose[i]);
        HomeSnapshot::State seed;seed.Refs.push_back(std::move(row));
        if(!seed.Valid()){CancelSharedOpen();return;}

        auto bytes=seed.Encode();
        if(bytes.empty()||bytes.size()>HomeSnapshot::MaxBytes)
        {CancelSharedOpen();Utils::ShowHudMessage("Не удалось зарегистрировать содержимое общего сундука.");return;}
        sharedSeed={e.Item,0,w.Cursor(),w.Stream(),HomeSnapshot::Digest(bytes),std::move(bytes)};
        sharedOpenUntil=Clock::now()+15s;
        return;
    }
    if (e.Op==TradeOp::Offer || e.Op==TradeOp::Open)
    {
        if(p->actorState.IsBleedingOut()|| (e.Count&&(e.Op!=TradeOp::Open||e.Item.BaseId||rescueRequest.Peer!=e.Peer||rescueRequest.Fall!=e.Count||Clock::now()>=rescueRequest.Until)))
        {Send({TradeOp::Close,e.Peer,e.Session});return;}
        if ((session && session!=e.Session) || m_promptOpen || m_showingProgress || m_observerCamera || (GetActive() && !ownsUI))
        {Send({TradeOp::Close,e.Peer,e.Session});return;}
        const bool peerOpening=e.Op==TradeOp::Offer||(e.Op==TradeOp::Open&&e.Peer&&!e.Item.BaseId);
        if(peerOpening?!AdoptPeerSessionReady(w,e):!Ready(w))
        {Send({TradeOp::Close,e.Peer,e.Session});return;}
        peerActivation={};
        if(e.Op==TradeOp::Open&&e.Item.BaseId)
        {
            const auto form=m_world.GetModSystem().GetGameId(e.Item);
            auto* object=Cast<TESObjectREFR>(TESForm::GetById(form));
            if(!sharedOpening||form!=sharedOpening||!NativeEnabled()||
                (innPending?!InnRentalClient::RentedRoom(object):!NativeTrade::IsSharedContainer(object)))
            {Send({TradeOp::Close,e.Peer,e.Session});return;}
            if(const auto estate=OriginalEstateContainer(object);estate&&
                (!EstateCandidate(object,*estate)||Workbench::LumberBusy()))
            {Send({TradeOp::Close,e.Peer,e.Session});CancelSharedOpen();return;}
            ResetSharedHud();
            if(innPending){innTarget=form;sharedTarget.store(0);}
            else sharedTarget.store(form);
            CancelSharedOpen();
        }
        else if(sharedOpening){Send({TradeOp::Close,e.Peer,e.Session});return;}
        rescueFall.store(e.Count);rescueRequest={};
        session=e.Session;peer=e.Peer;partner=e.Text.c_str();tradeOpen=e.Op==TradeOp::Open;
        if (tradeOpen)
        {
            if (m_pOverlay) m_pOverlay->ExecuteAsync("hideTrade");
            if (ownsUI && GetActive()) m_gameOverlayClient->SetUIVisible(false);
            ownsUI=false;nativeRequested=true;nativeOpened=false;nativeDeadline=Clock::now()+5s;
        }
        else {ownsUI=true;m_gameOverlayClient->SetUIVisible(true);}
    }
    else if (!session || e.Session!=session) return;
    else if (e.Op==TradeOp::Close) {ClearTrade();return;}
    else if(e.Op==TradeOp::HomePersonal)
    {
        if(!sharedTarget.load()||!sharedSwitchPending||e.Count>1)return;
        if(e.Cursor!=(sharedExpectedRevision+(e.Count?1u:0u)))
        {Send({TradeOp::Close,peer,session});ClearTrade();return;}
        sharedExpectedRevision=e.Cursor;sharedSwitchReply=true;
        if(!e.Count)Utils::ShowHudMessage("Назначение сундука не изменилось. Повторите попытку.");
        return;
    }
    else if (e.Op==TradeOp::Reset)
    {
        if(sharedTarget.load())
        {
            uint32_t version{};
            if(e.Peer>1||e.BeforePlusOne>2||
                (e.BeforePlusOne==1&&e.Peer)||(e.BeforePlusOne==2&&!e.Peer)||
                !TradeProperties::Number({e.Text.data(),e.Text.size()},version))
            {Send({TradeOp::Close,peer,session});ClearTrade();return;}
            sharedRevision=e.Cursor;sharedMode=e.Peer;sharedEligible=e.BeforePlusOne;sharedStockVersion=version;
        }
        incomingStock.clear();stockRemaining=e.Count;stockComplete=stockRemaining==0;
        stockReceipt=sharedTarget.load()?StockReceipt{}:StockReceipt{e.BeforePlusOne,e.Cursor};
        if(stockReceipt.Cursor)
            spdlog::info("STM native trade confirmed stock received: session {}, player {}, cursor {}, receiver {}, rows {}",session,stockReceipt.Player,stockReceipt.Cursor,m_transport.GetLocalPlayerId(),e.Count);
        spdlog::info("STM native trade stock reset: session {}, rows {}",session,e.Count);
        if (stockComplete) buffer.clear();
    }
    else if (e.Op==TradeOp::Entry)
    {
        if (!stockRemaining) return;
        auto* mod=ModManager::Get()->GetByName(e.Text.c_str());
        const std::string variant(e.Variant.data(),e.Variant.size());
        if (!mod || !mod->IsLoaded() || !e.Item.BaseId || !e.Count || e.Count>INT32_MAX ||
            !TradeProperties::Decode(variant) || (!nativeRequested && !variant.empty()) ||
            !incomingStock.emplace(LocalItem{mod->GetFormId(e.Item.BaseId),variant},int(e.Count)).second)
        {Send({TradeOp::Close,peer,session});ClearTrade();return;}
        spdlog::info("STM native trade stock entry: session {}, base {:X}, count {}",session,e.Item.BaseId,e.Count);
        if (!--stockRemaining) {buffer=std::move(incomingStock);stockComplete=true;}
    }
    dirty=true;
}
void OverlayService::UpdateTrade() noexcept
{
    if(rescueRequest.Fall&&Clock::now()>=rescueRequest.Until)rescueRequest={};
    if(session)
    {
        auto* player=PlayerCharacter::Get();
        auto& life=m_world.ctx().at<PlayerService>();
        const auto fall=rescueFall.load();
        const bool peerFallen=peer&&life.IsFallenPeer(peer);
        if(!player||player->actorState.IsBleedingOut()||
            (fall?(!peerFallen||life.FallenToken()!=fall):peerFallen))
        {Send({TradeOp::Close,peer,session});ClearTrade();}
    }
    if(sharedOpening&&Clock::now()>=sharedOpenUntil)
    {CancelSharedOpen();Utils::ShowHudMessage("Не удалось открыть хранилище. Повторите попытку.");}
    MaintainShadow();
    HomePlacementClient::Update(m_world);
    if (receiptFailure || !m_transport.IsOnline() || !m_inGame || !CampaignAccess::GameReady())
    {
        ShowChestHud(*this,HomeChestHud::Hidden,0);
        peerActivation={};CancelSharedOpen();walletReady=false;pollAt={};
        if(innTarget&&session)ClearTrade();
        return;
    }
    if(peerActivation.Form)
    {
        const auto a=peerActivation;
        auto* player=PlayerCharacter::Get();
        auto* target=Cast<TESObjectREFR>(TESForm::GetById(a.Form));
        auto& life=m_world.ctx().at<PlayerService>();
        const bool sameFall=a.Fall?(life.IsFallenPeer(a.Peer)&&life.FallenToken()==a.Fall):!life.IsFallenPeer(a.Peer);
        if(session||rescueRequest.Fall||m_active||sharedOpening||
            !CampaignAccess::TradeEnabled()||!player||player->actorState.IsBleedingOut()||!target||
            TradePeer(a.Form)!=a.Peer||!sameFall||target->GetParentCellEx()!=player->GetParentCellEx()||
            glm::distance(glm::vec3(player->position),glm::vec3(target->position))>(a.Fall?250.f:420.f))
            peerActivation={};
        else if(Clock::now()>=a.Until)
        {
            peerActivation={};
            Utils::ShowHudMessage("Обмен не начат: проверка имущества не завершилась.");
        }
        else
        {
            Wallet w;
            if(w.Load(m_world)&&Ready(w))
            {
                peerActivation={};
                if(!SendPeerActivation(w,a.Peer,a.Fall)) Utils::ShowHudMessage("Не удалось начать обмен.");
            }
        }
    }
    if(innPending&&!InnRentalClient::RentedRoom(Cast<TESObjectREFR>(TESForm::GetById(sharedOpening))))
        CancelSharedOpen();
    if(innTarget&&!InnRentalClient::RentedRoom(Cast<TESObjectREFR>(TESForm::GetById(innTarget))))
    {
        Send({TradeOp::Close,peer,session});ClearTrade();
        Utils::ShowHudMessage("Доступ к личному хранилищу закрыт.");
        return;
    }
    if(sharedOpening&&!sharedSeed.Bytes.empty())
    {
        auto* object=Cast<TESObjectREFR>(TESForm::GetById(sharedOpening));
        auto* player=PlayerCharacter::Get();
        Wallet w;
        if(m_world.IsLoadingSave()||!player||!NativeTrade::IsSharedContainer(object)||
            object->IsDisabled()||object->IsDeleted()||object->GetParentCellEx()!=player->GetParentCellEx()||
            !w.Load(m_world)||w.Cursor()!=sharedSeed.Cursor||w.Stream()!=sharedSeed.Stream)
        {CancelSharedOpen();return;}
        auto& u=sharedSeed;
        const auto count=static_cast<uint32_t>((u.Bytes.size()+HomeSnapshot::PartBytes-1)/HomeSnapshot::PartBytes);
        // Same bounded batching as the existing home baseline uploader.
        for(unsigned n=0;n<8&&u.Next<count;++n)
        {
            PartyTrade part{TradeOp::HomeStockPart,u.Next,0,u.Cursor,count,u.Stream};
            part.Item=u.Item;part.Variant=std::to_string(u.Digest).c_str();
            part.Text=u.Bytes.substr(size_t(u.Next)*HomeSnapshot::PartBytes,HomeSnapshot::PartBytes).c_str();
            if(!Send(part)){CancelSharedOpen();return;}
            ++u.Next;sharedOpenUntil=Clock::now()+15s;
        }
        // Keep the opening identity until Open/Error; no duplicate upload.
        if(u.Next==count)u.Bytes.clear();
    }
    if (session && nativeRequested)
    {
        if (nativeToken.load())
        {
            if (NativeMenuOpen())
            {
                if (!takeAllRegistered)
                {Utils::ShowHudMessage("Не удалось защитить штатное меню обмена.");Send({TradeOp::Close,peer,session});ClearTrade();return;}
                if(!nativeOpened)
                {
                    nativeOpened=true;
                    spdlog::info("STM native trade opened: session {}",session);
                    if(const auto fall=rescueFall.load())
                        spdlog::info("STM rescue menu opened: player {}, token {}, session {}",peer,fall,session);
                }
            }
            else if (nativeOpened || Clock::now()>=nativeDeadline)
            {
                if (!nativeOpened)
                {
                    NativeOpenFailed("engine did not open ContainerMenu for expected handle");
                    Utils::ShowHudMessage("Не удалось открыть штатное меню обмена.");
                }
                Send({TradeOp::Close,peer,session});ClearTrade();return;
            }
        }
        else if (stockComplete)
        {
            // The invitation can be accepted while a native menu is closing.
            // Wait for that transition, bounded by the existing deadline.
            auto* ui=UI::Get();
            if (ui&&(ui->GetMenuOpen("ContainerMenu")||ui->IsUnpausedMenuOpen()))
            {
                if (Clock::now()<nativeDeadline) return;
                NativeOpenFailed("another native menu remained open until deadline");
                Utils::ShowHudMessage("Обмен: закройте открытое меню и повторите попытку.");
                Send({TradeOp::Close,peer,session});ClearTrade();return;
            }
            if (!OpenNative(m_world))
            {Utils::ShowHudMessage("Не удалось открыть штатное меню обмена.");Send({TradeOp::Close,peer,session});ClearTrade();return;}
        }
        else if (Clock::now()>=nativeDeadline)
        {Send({TradeOp::Close,peer,session});ClearTrade();return;}
        if (stockComplete && dirty && nativeOpened)
        {
            bool refreshRequested=false;
            const bool projected=SetShadow(m_world,buffer,&refreshRequested);
            if(stockReceipt.Cursor)
                spdlog::info("STM native trade confirmed stock projected: session {}, player {}, cursor {}, receiver {}, applied {}, refresh requested {}",session,stockReceipt.Player,stockReceipt.Cursor,m_transport.GetLocalPlayerId(),projected,refreshRequested);
            if (!projected)
            {Utils::ShowHudMessage("Обмен закрыт: ошибка отображения буфера.");Send({TradeOp::Close,peer,session});ClearTrade();return;}
            spdlog::info("STM native trade stock projected: session {}, rows {}",session,buffer.size());
            dirty=false;
            if(sharedSwitchPending&&sharedSwitchReply&&sharedRevision==sharedExpectedRevision)
            {sharedSwitchPending=sharedSwitchReply=false;sharedControlsBlocked=false;}
        }
        if(sharedSwitchPending&&Clock::now()>=sharedSwitchDeadline)
        {Send({TradeOp::Close,peer,session});ClearTrade();return;}
        if (nativeAwaiting && Clock::now()>=nativeReceiptDeadline)
        {
            Utils::ShowHudMessage("Обмен закрыт: ожидание квитанции. Остаток будет возвращён.");
            Send({TradeOp::Close,peer,session});ClearTrade();return;
        }
        if (nativeOpened && stockComplete && !dirty && !nativeIntents.empty() && !sharedControlsBlocked.load())
        {
            Wallet w;
            if (w.Load(m_world) && Ready(w))
            {
                auto& intent=nativeIntents.front();
                if (intent.Take)
                {
                    const auto found=buffer.find(intent.Item);
                    const auto available=found==buffer.end()?0u:static_cast<uint32_t>(found->second);
                    intent.Count=std::min(intent.Count,available);
                }
                if (!intent.Count) nativeIntents.pop_front();
                else
                {
                    const auto chunk=std::min(intent.Count,9999u);
                    const auto* refusal=SubmitTransfer(m_world,w,intent.Item,chunk,intent.Take);
                    if(!intent.Take&&!sharedTarget.load()&&!innTarget&&!rescueFall.load())
                        spdlog::info("STM native trade deposit submitted: session {}, player {}, cursor {}, base {:X}, count {}, submitted {}, reason {}",session,m_transport.GetLocalPlayerId(),w.Cursor()+1,intent.Item.first,chunk,!refusal,refusal?refusal:"none");
                    if (!nativeAwaiting)
                    {
                        // A rejected local operation must not silently take a different item.
                        nativeIntents.pop_front();
                        Utils::ShowHudMessage("Часть запрошенных предметов недоступна для обмена.");
                    }
                    else
                    {
                        intent.Count-=chunk;
                        if (!intent.Count) nativeIntents.pop_front();
                    }
                }
            }
        }
    }
    else if (session && !GetActive())
    {Send({TradeOp::Close,peer,session});ClearTrade();}
    if (session && !nativeRequested && !tradeOpen && dirty && m_pOverlay)
    {
        dirty=false;
        auto args=CefListValue::Create();
        args->SetInt(0,session); args->SetString(1,partner);args->SetBool(2,false);
        args->SetString(3,"[]");args->SetString(4,"[]");
        m_pOverlay->ExecuteAsync("partyTrade",args);
    }
    uint32_t phase=HomeChestHud::Hidden;
    if(hudAvailable&&sharedTarget.load()&&nativeOpened&&NativeMenuOpen()&&!GetActive()&&
        !m_promptOpen&&!m_showingProgress&&!m_observerCamera)
    {
        if(sharedSwitchPending)phase=HomeChestHud::Busy;
        else if(sharedPrompt)phase=HomeChestHud::Confirm;
        else if(stockComplete&&!dirty&&!nativeAwaiting&&nativeIntents.empty())
        {
            Wallet hudWallet;
            if(hudWallet.Load(m_world)&&Ready(hudWallet))phase=sharedEligible;
        }
    }
    else if(sharedPrompt){sharedPrompt=false;sharedControlsBlocked=sharedSwitchPending;}
    ShowChestHud(*this,phase,session);
    const auto now=Clock::now();
    if (now<pollAt) return;
    // Outstanding receipts are latency-sensitive. Idle wallets retain the
    // old five-second maintenance interval; no unbounded per-frame polling.
    pollAt=now+(!walletReady?250ms:
        (session||m_world.ctx().at<PlayerService>().LocalFallenToken())?1s:5s);
    Wallet w;
    if (w.Load(m_world)) Send({TradeOp::Poll,peer,session,w.Cursor(),0,w.Stream()});
}
