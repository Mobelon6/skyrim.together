#include <Misc/BSScript.h>
#include <Misc/NativeFunction.h>

#include <World.h>
#include <Events/PapyrusFunctionRegisterEvent.h>
#include <Forms/TESForm.h>
#include <Misc/GameVM.h>
#include <Actor.h>
#include <PlayerCharacter.h>
#include <Games/ActorExtension.h>
#include <Games/PapyrusFunctions.h>
#include <mutex>
#include <cstring>
#include <atomic>
#include <map>
#include <cmath>
#include <Forms/ActorValueInfo.h>
#include <Forms/TESQuest.h>
#include <UniqueQuestReward.h>
#include <CampaignRewardPolicy.h>
#include <array>
#include <Services/ScriptedTravelClient.h>
#include <Services/QuestPhysicalStageClient.h>
#include <AI/Movement/PlayerControls.h>
#include <Games/Memory.h>
#include <HomeCityPurchase.h>
#include <HomeLumber.h>
#include <Games/Overrides.h>
#include <Forms/TESBoundObject.h>
#include <Forms/BGSListForm.h>
#include <Services/CityHomeClient.h>
#include <Services/Workbench.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESFaction.h>
#include <Forms/TESGlobal.h>
#include <Games/TES.h>

TP_THIS_FUNCTION(TRegisterPapyrusFunction, void, BSScript::IVirtualMachine, NativeFunction*);
TP_THIS_FUNCTION(TBindEverythingToScript, void, BSScript::IVirtualMachine*);
TP_THIS_FUNCTION(TSignaturesMatch, bool, BSScript::NativeFunction, BSScript::NativeFunction*);
TP_THIS_FUNCTION(TCompareVariables, int64_t, void, BSScript::Variable*, BSScript::Variable*);

TRegisterPapyrusFunction* RealRegisterPapyrusFunction = nullptr;
TBindEverythingToScript* RealBindEverythingToScript = nullptr;
TSignaturesMatch* RealSignaturesMatch = nullptr;
TCompareVariables* RealCompareVariables = nullptr;

namespace
{
std::mutex wordNativeMutex;
void* teachWordAddress{};
bool teachWordLong{};
}
bool TeachCampaignWord(TESForm* word) noexcept
{
    if (!CampaignRewardPolicy::SupplementWords) return false;
    if (!word||static_cast<uint8_t>(word->formType)!=0x76) return false;
    if (word->flags&0x40u) return true;
    void* address{};
    bool longSignature{};
    {
        std::lock_guard lock(wordNativeMutex);
        address=teachWordAddress;longSignature=teachWordLong;
    }
    auto* vm=GameVM::Get();
    if (!address||!vm||!vm->virtualMachine||vm->inactive) return false;
    // Static native methods take a null StaticFunctionTag. The long form
    // additionally takes VM and stack id.
    if (longSignature)
        reinterpret_cast<void(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,void*,TESForm*)>(address)
            (vm->virtualMachine,0,nullptr,word);
    else
        reinterpret_cast<void(__fastcall*)(void*,TESForm*)>(address)(nullptr,word);
    return (word->flags&0x40u)!=0;
}

// Skyrim 1.6.1170: CommonLibSSE-NG Stack::top/StackFrame fields and
// STR's existing NativeFunctionBase::Call (AE ID 104651).
// Inspect only the exact Actor.ModActorValue registration and its immediate
// MQKillDragonScript.DeathSequence caller; never alter the VM frame.
#ifdef TP_SKYRIM_1_6_1170
TP_THIS_FUNCTION(TDragonNativeCall, BSScript::CallResult, BSScript::NativeFunctionBase,
                 void*, void*, BSScript::IVirtualMachine*, bool);
TDragonNativeCall* realDragonNativeCall{};
std::atomic<const void*> modActorValueNative{},addItemNative{},removeItemNative{},moveToNative{};
std::atomic<const void*> cityFactionOwner{};
std::atomic_bool cityFactionOwnerLong{};
std::atomic<const void*> trophyLinkedRef{};
std::atomic_bool trophyLinkedRefLong{};
std::atomic<const void*> stewardAliasRef{},stewardSetValue{};
std::atomic_bool stewardAliasRefLong{},stewardSetValueLong{};
std::atomic<const void*> stewardCurrentLocation{},stewardLocationChild{};
std::atomic_bool stewardCurrentLocationLong{},stewardLocationChildLong{};
thread_local uint32_t cityChargeContext{};
uint32_t CityHomeClient::ChargeContext() noexcept {return cityChargeContext;}
bool CityHomeClient::NativeReady() noexcept
{return realDragonNativeCall&&removeItemNative.load(std::memory_order_acquire)&&cityFactionOwner.load(std::memory_order_acquire);}
thread_local uint32_t nativeQuestRemovalQuest{};
uint32_t NativeQuestRemovalQuest() noexcept {return nativeQuestRemovalQuest;}
thread_local uint32_t nativeUniqueRewardQuest{};
thread_local uint16_t nativeUniqueRewardStage{};
thread_local uint32_t nativeUniqueRewardInstance{};
uint32_t NativeUniqueRewardQuest() noexcept {return nativeUniqueRewardQuest;}
uint16_t NativeUniqueRewardStage() noexcept {return nativeUniqueRewardStage;}
uint32_t NativeUniqueRewardInstance() noexcept {return nativeUniqueRewardInstance;}
namespace
{
enum class DragonAwardState { NativePending, NativePaid, SupplementPending, SupplementPaid, Retired };
std::mutex dragonAwardMutex;
std::map<uint32_t,DragonAwardState> dragonAwards;
}
bool DragonAwardHookReady() noexcept {return CampaignRewardPolicy::SupplementDragonSouls&&realDragonNativeCall&&modActorValueNative.load(std::memory_order_acquire);}
void ResetCampaignDragonAwards() noexcept
{
    std::lock_guard lock(dragonAwardMutex);dragonAwards.clear();
}
void RefreshCampaignDragonAwards() noexcept
{
    std::lock_guard lock(dragonAwardMutex);
    for (auto& [form,state]:dragonAwards)
        if (auto* actor=Cast<Actor>(TESForm::GetById(form));actor&&!actor->IsDead())
            state=DragonAwardState::Retired;
}
void RememberCampaignDragonAward(uint32_t form) noexcept
{
    try {std::lock_guard lock(dragonAwardMutex);dragonAwards.try_emplace(form,DragonAwardState::SupplementPaid);}
    catch (...) {}
}
int ApplyCampaignDragonAward(uint32_t form) noexcept
{
    try
    {
        auto* player=PlayerCharacter::Get();
        if (!player||!DragonAwardHookReady()) return 0;
        const float before=player->GetActorValue(ActorValueInfo::kDragonSouls);
        if (!std::isfinite(before)||before<0.f||before+1.f==before) return 0;
        {
            std::lock_guard lock(dragonAwardMutex);
            const auto it=dragonAwards.find(form);
            if (it!=dragonAwards.end())
            {
                if (it->second==DragonAwardState::NativePaid) return 1;
                if (it->second==DragonAwardState::SupplementPaid) return 2;
                return 0;
            }
            dragonAwards[form]=DragonAwardState::SupplementPending;
        }
        player->actorValueOwner.ModValue(ActorValueInfo::kDragonSouls,1.f);
        const bool applied=player->GetActorValue(ActorValueInfo::kDragonSouls)==before+1.f;
        {
            std::lock_guard lock(dragonAwardMutex);
            if (applied) dragonAwards[form]=DragonAwardState::SupplementPaid;
            else dragonAwards.erase(form);
        }
        return applied?2:0;
    }
    catch (...) {return 0;}
}
static bool BeginNativeDragonAward(uint32_t form,bool& suppress) noexcept
{
    try
    {
        std::lock_guard lock(dragonAwardMutex);
        const auto it=dragonAwards.find(form);
        if (it!=dragonAwards.end())
        {
            suppress=it->second==DragonAwardState::SupplementPaid||it->second==DragonAwardState::SupplementPending;
            return false;
        }
        dragonAwards.emplace(form,DragonAwardState::NativePending);
        return true;
    }
    catch (...) {return false;}
}
static void FinishNativeDragonAward(uint32_t form,bool paid) noexcept
{
    std::lock_guard lock(dragonAwardMutex);
    const auto it=dragonAwards.find(form);
    if (it!=dragonAwards.end()&&it->second==DragonAwardState::NativePending)
    {
        if (paid) it->second=DragonAwardState::NativePaid;
        else dragonAwards.erase(it);
    }
}
struct DragonFrameView
{
    BSScript::Stack* Parent;
    DragonFrameView* Previous;
    BSScript::IFunction* Function;
    void* ObjectType;
    uint32_t Ip,Pad24;
    BSScript::Variable Self;
    uint32_t Size;
    uint8_t Pad3C[4];
};
static_assert(offsetof(DragonFrameView,Previous)==0x08);
static_assert(offsetof(DragonFrameView,Self)==0x28);
static_assert(offsetof(DragonFrameView,Size)==0x38);
static_assert(sizeof(DragonFrameView)==0x40);
struct DragonStackView
{
    uint8_t Pad[0x60];
    DragonFrameView* Top;
};
static_assert(offsetof(DragonStackView,Top)==0x60);

static Actor* DragonFrameActor(const BSScript::Variable* variable)
{
    auto* vm=GameVM::Get();
    auto* policy=vm&&vm->virtualMachine?vm->virtualMachine->GetObjectHandlePolicy():nullptr;
    auto* object=variable?variable->GetObject():nullptr;
    if (!policy||!object) return nullptr;
    const auto handle=object->GetHandle();
    if (!handle||!policy->HandleIsType(static_cast<uint32_t>(Actor::Type),handle)||
        !policy->IsHandleObjectAvailable(handle)) return nullptr;
    return policy->GetObjectForHandle<Actor>(handle);
}
namespace
{
constexpr auto questFormType=static_cast<uint32_t>(FormType::QuestItem);
constexpr const char* houseScript="HousePurchaseScript";
constexpr const char* houseFragments="QF_HousePurchase_000A7B33";
TESQuest* HouseQuest()
{return Cast<TESQuest>(TESForm::GetById(HomeCityPurchase::Quest));}
uint64_t HouseHandle(BSScript::IVirtualMachine* vm,TESQuest* quest)
{
    auto* p=vm?vm->GetObjectHandlePolicy():nullptr;
    const auto h=p&&quest?p->GetHandleForObject(questFormType,quest):0;
    return h&&p->HandleIsType(questFormType,h)&&p->IsHandleObjectAvailable(h)&&
        p->GetObjectForHandle(questFormType,h)==quest?h:0;
}
// CommonLibSSE-NG Object::DecRef AE 104253, Object::Dtor AE 104246.
// FindBoundObject returns an owning smart pointer, not a borrowed raw pointer.
struct BoundScript
{
    BSScript::Object* Value{};
    ~BoundScript()
    {
        if (!Value) return;
        TP_THIS_FUNCTION(TDecRef,uint32_t,BSScript::Object);
        POINTER_SKYRIMSE(TDecRef,dec,104253);
        if (!TiltedPhoques::ThisCall(dec,Value))
        {
            TP_THIS_FUNCTION(TObjectDtor,void,BSScript::Object);
            POINTER_SKYRIMSE(TObjectDtor,dtor,104246);
            TiltedPhoques::ThisCall(dtor,Value);Memory::Free(Value);
        }
    }
};
struct EmptyHouseArguments final:BSScript::IFunctionArguments
{
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override {out.SetSize(0);return out.size==0;}
};
// The existing verified simple furniture fragments take one ObjectReference
// argument but do not use akSpeaker after its initial cast. A null reference
// is packed as Papyrus None (CommonLib PackHandle with null source).
// Do not use this argument adapter for arbitrary TIFs or speaker-dependent mods.
struct CityTifArguments final:BSScript::IFunctionArguments
{
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override
    {
        static_assert(offsetof(Statement,vars)==8&&offsetof(Statement,size)==0x18);
        out.SetSize(1);
        if(!out.vars||out.size!=1||out.capacity<1)return false;
        out.vars[0].Clear();
        return true;
    }
};
bool FrameIsHouseQuest(const DragonFrameView* frame,BSScript::IObjectHandlePolicy* policy)
{
    if (!frame||!frame->Function||!policy) return false;
    auto* object=frame->Self.GetObject();
    const auto h=object?object->GetHandle():0;
    return h&&policy->HandleIsType(questFormType,h)&&policy->IsHandleObjectAvailable(h)&&
        policy->GetObjectForHandle(questFormType,h)==HouseQuest();
}
// Resolve the original estate quest and its already bound native script.
// The engine owns its properties; never fabricate the VMAD or a plot object.
TESQuest* PlotQuest(const HomeCityPurchase::House& plot)
{return Cast<TESQuest>(TESForm::GetById(CityHomeClient::PlotQuestId(plot.Cell)));}
bool PlotBound(const HomeCityPurchase::House& plot,BSScript::IVirtualMachine* vm,TESQuest* quest,BoundScript& bound)
{
    if(!plot.EstateQuest||!quest||quest->IsStopped()||quest->GetStageItemCount(HomeCityPurchase::PlotPurchaseStage)!=1)return false;
    const auto h=HouseHandle(vm,quest);
    return h&&vm->FindBoundObject(h,"BYOHHouseScript",bound.Value)&&bound.Value&&bound.Value->GetHandle()==h;
}
uint32_t PlotCharge(DragonFrameView* caller, BSScript::IObjectHandlePolicy* policy)
{
    if(!caller||!caller->Function||!policy)return 0;
    const auto* script=caller->Function->GetObjectTypeName().AsAscii();
    const auto* name=caller->Function->GetName().AsAscii();
    if(!script||!name||_stricmp(script,"BYOHHouseScript")||_stricmp(name,"BuyProperty")||
        caller->Function->GetParamCount()!=0)return 0;
    const auto* prior=caller->Previous;
    if(!prior||prior->Parent!=caller->Parent||!prior->Function)return 0;
    auto* self=caller->Self.GetObject();auto* fragment=prior->Self.GetObject();
    const auto h=self?self->GetHandle():0;
    if(!h||!fragment||fragment->GetHandle()!=h||!policy->HandleIsType(questFormType,h)||
        !policy->IsHandleObjectAvailable(h))return 0;
    const auto* owner=static_cast<const TESQuest*>(policy->GetObjectForHandle(questFormType,h));
    const auto* f=prior->Function->GetObjectTypeName().AsAscii();
    const auto* m=prior->Function->GetName().AsAscii();
    if(!owner||!f||!m)return 0;
    for(const auto& plot:HomeCityPurchase::Plots)
        if(owner==PlotQuest(plot)&&!_stricmp(f,plot.Variable)&&!_stricmp(m,plot.Fragment))return plot.Cell;
    return 0;
}
CityHomeClient::Local ReadPlot(const HomeCityPurchase::House& plot)
{
    using L=CityHomeClient::Local;
    auto* game=GameVM::Get();auto* quest=PlotQuest(plot);
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    BoundScript bound;
    if(!vm||!PlotBound(plot,vm,quest,bound))return L::Unknown;
    BSScript::Variable value;
    if(!vm->GetPropertyValue(bound.Value,"bOwnProperty",value)||value.type!=BSScript::Variable::kBoolean)return L::Unknown;
    const bool stage=quest->IsStageReached(HomeCityPurchase::PlotPurchaseStage);
    if(value.data.b&&stage)return L::Owned;
    if(!value.data.b&&!stage)return L::Unowned;
    return L::Partial;
}
// Exact native REFR operations used by the non-replaceable TIF fragments.
struct DecorRefs{TESObjectREFR* Marker{};TESObjectREFR* Old{};};
DecorRefs CityDecorRefs(const HomeCityPurchase::House& house)
{
    auto get=[](uint32_t id)->TESObjectREFR*{
        auto* ref=Cast<TESObjectREFR>(TESForm::GetById(id));
        return ref&&ref->baseForm&&ref->baseForm->formID==0x3B&&
            !ref->IsDeleted()&&!ref->IsTemporary()?ref:nullptr;
    };
    return {get(house.Marker),house.OldMarker?get(house.OldMarker):nullptr};
}
CityHomeClient::Local ReadCityDecor(const HomeCityPurchase::House& house)
{
    const auto refs=CityDecorRefs(house);
    if(!refs.Marker||(house.OldMarker&&!refs.Old))return CityHomeClient::Local::Unknown;
    if(refs.Marker->IsDisabled()!=house.Hide)return CityHomeClient::Local::Unowned;
    if(refs.Old&&!refs.Old->IsDisabled())return CityHomeClient::Local::Partial;
    return CityHomeClient::Local::Owned;
}
bool ApplyCityDecor(const HomeCityPurchase::House& house)
{
    if(ReadCityDecor(house)!=CityHomeClient::Local::Unowned)return false;
    const auto refs=CityDecorRefs(house);
    if(!refs.Marker||(house.OldMarker&&!refs.Old))return false;
    if(house.Hide)refs.Marker->Disable();else refs.Marker->Enable();
    if(refs.Old&&!refs.Old->IsDisabled())refs.Old->Disable();
    return true; // read back on the normal main-thread update
}
uint32_t StewardCharge(DragonFrameView* caller,BSScript::IObjectHandlePolicy* policy);
CityHomeClient::Local ReadStewardOrder(const HomeCityPurchase::House&);
bool ApplyStewardOrder(const HomeCityPurchase::House&);
// Only a player's exact native RemoveItem within PurchaseHouse, below the
// verified QF branch and with the matching CELL argument, may skip a debit.
uint32_t CityCharge(void* stackArgument)
{
    if(!stackArgument||!World::Exists()||World::Get().IsLoadingSave())return 0;
    auto* stack=*static_cast<DragonStackView**>(stackArgument);
    auto* frame=stack?stack->Top:nullptr;
    auto* caller=frame?frame->Previous:nullptr;
    auto* vm=GameVM::Get();
    auto* policy=vm&&vm->virtualMachine&&!vm->inactive?vm->virtualMachine->GetObjectHandlePolicy():nullptr;
    if(!frame||!frame->Parent||!caller||caller->Parent!=frame->Parent||!policy||
        !PlayerCharacter::Get()||DragonFrameActor(&frame->Self)!=PlayerCharacter::Get()||
        !caller->Function)return 0;
    const auto* script=caller->Function->GetObjectTypeName().AsAscii();
    const auto* name=caller->Function->GetName().AsAscii();
    if(!script||!name)return 0;
    if(const auto plot=PlotCharge(caller,policy))return plot;
    if(const auto order=StewardCharge(caller,policy))return order;
    // INFO (0x4C), actual bound script + original plugin identity. This
    // observes the buyer's genuine TIF payment, not any unrelated debit.
    constexpr uint32_t infoType=0x4C;
    if(auto* obj=caller->Self.GetObject();obj)
    {
        const auto h=obj->GetHandle();
        if(h&&policy->HandleIsType(infoType,h)&&policy->IsHandleObjectAvailable(h))
        {
            const auto* form=static_cast<const TESForm*>(policy->GetObjectForHandle(infoType,h));
            if(form&&static_cast<uint32_t>(form->formType)==infoType)
                if(const auto* op=HomeCityPurchase::Find(CityHomeClient::OperationForInfo(form->formID));
                    op&&op->Parent&&!_stricmp(script,op->Variable)&&!_stricmp(name,op->Fragment))
                    return op->Cell;
        }
    }
    if(!FrameIsHouseQuest(caller,policy)||caller->Size<4||
        _stricmp(script,houseScript)||_stricmp(name,"PurchaseHouse")||
        caller->Function->GetParamCount()!=4)return 0;
    auto* args=reinterpret_cast<BSScript::StackFrame*>(caller);
    auto* arg=args->GetStackFrameVariable(0,args->GetPageForFrame());
    auto* object=arg?arg->GetObject():nullptr;
    const auto handle=object?object->GetHandle():0;
    constexpr uint32_t cellType=60;
    if(!handle||!policy->HandleIsType(cellType,handle)||!policy->IsHandleObjectAvailable(handle))return 0;
    const auto* cell=static_cast<const TESForm*>(policy->GetObjectForHandle(cellType,handle));
    const auto* house=cell?HomeCityPurchase::Find(cell->formID):nullptr;
    if(!house||static_cast<uint32_t>(cell->formType)!=cellType)return 0;
    auto* fragment=caller->Previous;
    if(!fragment||fragment->Parent!=frame->Parent||!FrameIsHouseQuest(fragment,policy))return 0;
    const auto* f=fragment->Function->GetObjectTypeName().AsAscii();
    const auto* method=fragment->Function->GetName().AsAscii();
    return f&&method&&!_stricmp(f,houseFragments)&&!_stricmp(method,house->Fragment)?house->Cell:0;
}
}
uint32_t CityHomeClient::PlotPrice(uint32_t operation) noexcept
{
    try
    {
        const auto* plot=HomeCityPurchase::Find(operation);
        auto* game=GameVM::Get();auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
        if(!plot||!plot->EstateQuest||!vm)return 0;
        auto* quest=PlotQuest(*plot);
        BoundScript bound;
        if(!PlotBound(*plot,vm,quest,bound))return 0;
        BSScript::Variable value;
        if(!vm->GetPropertyValue(bound.Value,"BYOHHPCost",value))return 0;
        auto* obj=value.GetObject();auto* policy=vm->GetObjectHandlePolicy();
        const auto h=obj?obj->GetHandle():0;
        const auto* price=policy&&h&&policy->HandleIsType(9,h)&&policy->IsHandleObjectAvailable(h)?
            static_cast<const TESGlobal*>(policy->GetObjectForHandle(9,h)):nullptr;
        if(!price||static_cast<unsigned>(price->formType)!=9||!std::isfinite(price->f)||
            price->f<1.f||double(price->f)>INT32_MAX)return 0;
        return static_cast<uint32_t>(price->f);
    }
    catch (...) {return 0;}
}
CityHomeClient::Local CityHomeClient::ReadNative(uint32_t id) noexcept
{
    try
    {
        const auto* house=HomeCityPurchase::Find(id);
        if(house&&house->EstateQuest)return ReadPlot(*house);
        if(house&&house->StewardRoom)
            return ReadNative(house->Parent)==Local::Owned?ReadStewardOrder(*house):Local::Unknown;
        if(house&&house->Parent)
            return ReadNative(house->Parent)==Local::Owned?ReadCityDecor(*house):Local::Unknown;
        auto* gameVM=GameVM::Get();auto* quest=HouseQuest();
        auto* cell=TESForm::GetById(id);
        if(!house||!quest||quest->IsStopped()||!gameVM||!gameVM->virtualMachine||gameVM->inactive||
            !cell||static_cast<uint32_t>(cell->formType)!=60||!NativeReady())return Local::Unknown;
        auto* vm=gameVM->virtualMachine;const auto handle=HouseHandle(vm,quest);
        BoundScript object;
        if(!handle||!vm->FindBoundObject(handle,houseScript,object.Value)||!object.Value)return Local::Unknown;
        BSScript::Variable value;
        if(!vm->GetPropertyValue(object.Value,house->Variable,value)||
            value.type!=BSScript::Variable::kInteger||value.data.i<0)return Local::Unknown;
        auto* address=cityFactionOwner.load(std::memory_order_acquire);
        if(!address)return Local::Unknown;
        const auto* owner=cityFactionOwnerLong.load(std::memory_order_acquire)?
            reinterpret_cast<TESFaction*(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,const TESForm*)>(const_cast<void*>(address))(vm,0,cell):
            reinterpret_cast<TESFaction*(__fastcall*)(const TESForm*)>(const_cast<void*>(address))(cell);
        const bool faction=owner&&owner->formID==HomeCityPurchase::PlayerFaction;
        if(value.data.i>0&&faction)return Local::Owned;
        if(value.data.i==0&&!faction)return Local::Unowned;
        return Local::Partial;
    }
    catch (...) {return Local::Unknown;}
}
CityHomeClient::TifDispatch CityHomeClient::TryTif(uint32_t id) noexcept
{
    // Do not create/bind an empty TIF object: its VMAD properties and quest
    // context must have been supplied by Skyrim itself.
    try
    {
        const auto* op=HomeCityPurchase::Find(id);
        if(!op||!op->Parent||ReadNative(id)!=Local::Unowned||!NativeReady())
            return TifDispatch::Rejected;
        // BuyRoomFurniture's only shared effect is its original room flag.
        // A receiving client need not have the same steward alias filled.
        if(op->StewardRoom)return TifDispatch::Unavailable;
        auto* gameVM=GameVM::Get();
        auto* info=TESForm::GetById(RuntimeInfo(id));
        constexpr uint32_t infoType=0x4C;
        if(!gameVM||!gameVM->virtualMachine||gameVM->inactive||!info||
            static_cast<uint32_t>(info->formType)!=infoType||OperationForInfo(info->formID)!=id)
            return TifDispatch::Unavailable;
        auto* vm=gameVM->virtualMachine;
        auto* policy=vm->GetObjectHandlePolicy();
        const auto handle=policy?policy->GetHandleForObject(infoType,info):0;
        if(!handle||!policy->HandleIsType(infoType,handle)||!policy->IsHandleObjectAvailable(handle)||
            policy->GetObjectForHandle(infoType,handle)!=info)
        {
            spdlog::info("STM TIF {:X}: native INFO handle unavailable before dispatch",info->formID);
            return TifDispatch::Unavailable;
        }
        BoundScript object;
        if(!vm->FindBoundObject(handle,op->Variable,object.Value)||!object.Value||object.Value->GetHandle()!=handle)
        {
            spdlog::info("STM TIF {:X}: script {} not bound before dispatch",info->formID,op->Variable);
            return TifDispatch::Unavailable;
        }
        BSFixedString scope(op->Variable),method(op->Fragment);void* callback=nullptr;
        auto* storage=Memory::Allocate(sizeof(CityTifArguments));
        if(!storage)return TifDispatch::Rejected;
        auto* args=::new(storage) CityTifArguments;
        const bool accepted=vm->DispatchMethodCall2(handle,scope,method,args,callback);
        spdlog::info("STM TIF {:X}: {}.{} dispatch accepted={}",info->formID,op->Variable,op->Fragment,accepted);
        return accepted?TifDispatch::Dispatched:TifDispatch::Rejected;
    }
    catch (...) {return TifDispatch::Rejected;}
}

bool CityHomeClient::DispatchNative(uint32_t id) noexcept
{
    try
    {
        const auto* house=HomeCityPurchase::Find(id);
        if(house&&house->EstateQuest)
        {
            auto* quest=PlotQuest(*house);
            if(!quest||ReadPlot(*house)!=Local::Unowned||!PlotPrice(id))return false;
            // Execute the paid native stage, including charter alias,
            // ownership, objectives, initial site/map and starter logs.
            // A dispatched stage must not be blindly repeated on a false
            // immediate readback; wait for its stage-item completion event.
            quest->ScriptSetStage(HomeCityPurchase::PlotPurchaseStage);
            return true;
        }
        if(house&&house->StewardRoom)
            return ReadNative(house->Parent)==Local::Owned&&ApplyStewardOrder(*house);
        if(house&&house->Parent)
            return ReadNative(house->Parent)==Local::Owned&&ApplyCityDecor(*house);
        auto* gameVM=GameVM::Get();auto* quest=HouseQuest();
        if(!house||!quest||!gameVM||!gameVM->virtualMachine||gameVM->inactive||
            ReadNative(id)!=Local::Unowned)return false;
        auto* vm=gameVM->virtualMachine;const auto handle=HouseHandle(vm,quest);
        BoundScript object;
        if(!handle||!vm->FindBoundObject(handle,houseFragments,object.Value)||!object.Value)return false;
        BSFixedString scope(houseFragments),method(house->Fragment);void* callback=nullptr;
        auto* storage=Memory::Allocate(sizeof(EmptyHouseArguments));
        if(!storage)return false;
        auto* args=::new(storage) EmptyHouseArguments;
        return vm->DispatchMethodCall2(handle,scope,method,args,callback);
    }
    catch (...) {return false;}
}
static uint32_t NativeDragonSource(void* stackArgument,BSScript::Variable*& reward)
{
    if (!stackArgument) return 0;
    auto* stack=*static_cast<DragonStackView**>(stackArgument);
    auto* frame=stack?stack->Top:nullptr;
    auto* caller=frame?frame->Previous:nullptr;
    if (!frame||!frame->Parent||frame->Size<2||!caller||!caller->Parent||
        !caller->Function||caller->Size<1) return 0;
    const auto* scope=caller->Function->GetObjectTypeName().AsAscii();
    const auto* name=caller->Function->GetName().AsAscii();
    if (!scope||!name||_stricmp(scope,"MQKillDragonScript")||
        _stricmp(name,"DeathSequence")||caller->Function->GetParamCount()<1) return 0;
    auto* nativeFrame=reinterpret_cast<BSScript::StackFrame*>(frame);
    auto* callerFrame=reinterpret_cast<BSScript::StackFrame*>(caller);
    const auto page=nativeFrame->GetPageForFrame();
    auto* av=nativeFrame->GetStackFrameVariable(0,page);
    auto* amount=nativeFrame->GetStackFrameVariable(1,page);
    if (!av||av->type!=BSScript::Variable::kString||!av->data.s||
        _stricmp(av->data.s,"DragonSouls")||!amount||
        amount->type!=BSScript::Variable::kFloat||amount->data.f!=1.f) return 0;
    auto* player=PlayerCharacter::Get();
    if (!player||DragonFrameActor(&frame->Self)!=player) return 0;
    auto* dragon=DragonFrameActor(callerFrame->GetStackFrameVariable(0,callerFrame->GetPageForFrame()));
    if (!dragon||!dragon->IsDragon()||!dragon->IsDead()||dragon->IsTemporary()) return 0;
    reward=amount;return dragon->formID;
}
namespace
{
// Exact native registrations, not script or quest names. ObjectReference.psc
// declares these methods in SE. TranslateToRef calls native TranslateTo.
constexpr const char* physicalMethods[]={"Enable","Disable","EnableNoWait","DisableNoWait",
    "Lock","SetOpen","SetDestroyed","MoveTo","MoveToMyEditorLocation","MoveToNode",
    "MoveToInteractionLocation","SetPosition","SetAngle","SetScale","SetMotionType",
    "TranslateTo","PlayAnimation","PlayAnimationAndWait"};
std::array<std::atomic<const void*>,std::size(physicalMethods)> physicalNatives{};
struct PhysicalCall
{
    uint32_t Form{},Instance{};uint16_t Stage{};uint64_t Epoch{};
    QuestPhysicalStage::Effect Effect{};
};
std::optional<PhysicalCall> ObservePhysicalCall(const void* function,void* stackArgument)
{
    size_t index=std::size(physicalMethods);
    for(size_t i=0;i<std::size(physicalMethods);++i)
        if(function==physicalNatives[i].load(std::memory_order_acquire)){index=i;break;}
    if(index==std::size(physicalMethods)||!stackArgument||!World::Exists()||World::Get().IsLoadingSave()) return {};
    auto* stack=*static_cast<DragonStackView**>(stackArgument);
    auto* frame=stack?stack->Top:nullptr;
    auto* gameVM=GameVM::Get();
    auto* policy=gameVM&&gameVM->virtualMachine&&!gameVM->inactive?gameVM->virtualMachine->GetObjectHandlePolicy():nullptr;
    if(!frame||!frame->Parent||!policy) return {};
    auto* self=frame->Self.GetObject();
    const auto handle=self?self->GetHandle():0;
    if(!handle||!policy->IsHandleObjectAvailable(handle)) return {};
    using E=QuestPhysicalStage::Effect;
    E effect=E::None;
    const bool moves=index>=7&&index<=15;
    if(moves&&DragonFrameActor(&frame->Self)==PlayerCharacter::Get()&&PlayerCharacter::Get())
        effect=E::PlayerTravel;
    else
    {
        constexpr uint32_t refrType=61;
        if(!policy->HandleIsType(refrType,handle)) return {};
        auto* ref=static_cast<TESObjectREFR*>(policy->GetObjectForHandle(refrType,handle));
        if(!ref||static_cast<uint32_t>(ref->formType)!=refrType||ref->IsDeleted()||!ref->baseForm) return {};
        const auto type=static_cast<uint8_t>(ref->baseForm->formType);
        if(type!=0x18&&type!=0x19&&type!=0x1C&&type!=0x1D&&type!=0x22&&type!=0x23&&type!=0x24) return {};
        // Ignore no-op enable/disable, and do not classify actor, loose
        // inventory, lights or sound/effect records as geometry.
        if((index==0||index==2)&&!ref->IsDisabled()) return {};
        if((index==1||index==3)&&ref->IsDisabled()) return {};
        effect=E::Geometry;
    }
    // Walk through synchronous helpers/latent continuation frames to the
    // real QF fragment. Do not assign arbitrary quest methods to a stage.
    for(auto* caller=frame->Previous;caller&&caller->Parent==frame->Parent;caller=caller->Previous)
    {
        if(!caller->Function) continue;
        const auto* script=caller->Function->GetObjectTypeName().AsAscii();
        const auto* method=caller->Function->GetName().AsAscii();
        if(!script||!method||_strnicmp(script,"qf_",3)||_strnicmp(method,"fragment_",9)) continue;
        auto* object=caller->Self.GetObject();const auto qh=object?object->GetHandle():0;
        constexpr uint32_t qt=static_cast<uint32_t>(FormType::QuestItem);
        if(!qh||!policy->HandleIsType(qt,qh)||!policy->IsHandleObjectAvailable(qh)) return {};
        auto* quest=static_cast<TESQuest*>(policy->GetObjectForHandle(qt,qh));
        if(!quest||quest->IsTemporary()||(quest->flags&TESQuest::AllowRepeatStages)) return {};
        return PhysicalCall{quest->formID,quest->currentInstanceID,quest->currentStage,ScriptedTravelEpoch(),effect};
    }
    return {};
}
}

static std::optional<ScriptedMoveObservation> NativeScriptedMove(void* stackArgument)
{
    if (!stackArgument||!World::Exists()||World::Get().IsLoadingSave()||
        BSInputEnableManager::IsMovementControlsEnabled()) return {};
    auto* stack=*static_cast<DragonStackView**>(stackArgument);
    auto* frame=stack?stack->Top:nullptr;
    auto* caller=frame?frame->Previous:nullptr;
    if (!frame||!frame->Parent||frame->Size<5||!caller||!caller->Parent||!caller->Function||
        DragonFrameActor(&frame->Self)!=PlayerCharacter::Get()||!PlayerCharacter::Get()) return {};
    auto* gameVM=GameVM::Get();
    auto* policy=gameVM&&gameVM->virtualMachine&&!gameVM->inactive?gameVM->virtualMachine->GetObjectHandlePolicy():nullptr;
    auto* self=caller->Self.GetObject();
    const auto handle=self?self->GetHandle():0;
    constexpr auto qt=static_cast<uint32_t>(FormType::QuestItem);
    if (!policy||!handle||!policy->HandleIsType(qt,handle)||!policy->IsHandleObjectAvailable(handle)) return {};
    auto* quest=static_cast<TESQuest*>(policy->GetObjectForHandle(qt,handle));
    if (!quest||quest->IsTemporary()||quest->IsStopped()||!(quest->flags&TESQuest::RunOnce)||
        (quest->flags&(TESQuest::Failed|TESQuest::AllowRepeatStages))||!quest->currentStage) return {};
    auto* f=reinterpret_cast<BSScript::StackFrame*>(frame);
    const auto page=f->GetPageForFrame();
    auto* arg=f->GetStackFrameVariable(0,page);
    auto* object=arg?arg->GetObject():nullptr;
    const auto targetHandle=object?object->GetHandle():0;
    // Papyrus ObjectReference type REFR (61), not a dynamic actor target.
    constexpr uint32_t refType=61;
    if (!targetHandle||!policy->HandleIsType(refType,targetHandle)||!policy->IsHandleObjectAvailable(targetHandle)) return {};
    auto* target=static_cast<TESObjectREFR*>(policy->GetObjectForHandle(refType,targetHandle));
    if (!target||target->IsTemporary()||static_cast<uint32_t>(target->formType)!=refType||
        target->IsDeleted()||!target->GetParentCellEx()) return {};
    // Only the standard marker MoveTo without offsets is observed here.
    for (uint32_t i=1;i<=3;++i)
    {
        auto* offset=f->GetStackFrameVariable(i,page);
        if (!offset||offset->type!=BSScript::Variable::kFloat||offset->data.f!=0.f) return {};
    }
    const auto* name=caller->Function->GetName().AsAscii();
    const auto* script=caller->Function->GetObjectTypeName().AsAscii();
    if (!name||!script||!*script) return {};
    ScriptedMoveObservation result;
    result.Quest=quest->formID;result.Target=target->formID;result.Instance=quest->currentInstanceID;
    result.Stage=quest->currentStage;result.Epoch=ScriptedTravelEpoch();
    result.Script=script;result.WasAtTarget=AtScriptedTravelTarget(target);
    // Stage fragments and their quest methods already execute on both
    // clients through native stage replay. Only a missing external sleep
    // trigger is reproduced, never arbitrary methods from a network string.
    if (!_stricmp(name,"OnSleepStart")&&caller->Function->GetParamCount()==2&&caller->Size>=2)
    {
        auto* cf=reinterpret_cast<BSScript::StackFrame*>(caller);
        const auto cp=cf->GetPageForFrame();
        auto* start=cf->GetStackFrameVariable(0,cp);
        auto* end=cf->GetStackFrameVariable(1,cp);
        if (start&&end&&start->type==BSScript::Variable::kFloat&&end->type==BSScript::Variable::kFloat&&
            std::isfinite(start->data.f)&&std::isfinite(end->data.f)&&start->data.f>=0.f&&
            end->data.f>start->data.f&&end->data.f-start->data.f<=24.5f)
        {result.Sleep=true;result.Start=start->data.f;result.End=end->data.f;}
    }
    return result;
}

namespace
{
// Engine owns the IFunctionArguments after DispatchMethodCall2. Allocate
// on the Skyrim heap and use the exact bool-returning callback ABI.
struct SleepTravelArguments final:BSScript::IFunctionArguments
{
    float Start,End;
    SleepTravelArguments(float start,float end):Start(start),End(end){}
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override
    {
        static_assert(offsetof(Statement,vars)==8&&offsetof(Statement,size)==0x18);
        out.SetSize(2);
        if (!out.vars||out.size!=2||out.capacity<2) return false;
        out.vars[0].Set(Start);out.vars[1].Set(End);
        return true;
    }
};
}
bool DispatchScriptedSleep(uint32_t questId,const std::string& script,float start,float end) noexcept
{
    try
    {
        auto* vm=GameVM::Get();
        auto* quest=Cast<TESQuest>(TESForm::GetById(questId));
        if (!vm||!vm->virtualMachine||vm->inactive||!quest||quest->IsStopped()||
            !std::isfinite(start)||!std::isfinite(end)||end<=start||end-start>24.5f) return false;
        auto* policy=vm->virtualMachine->GetObjectHandlePolicy();
        constexpr auto qt=static_cast<uint32_t>(FormType::QuestItem);
        const auto handle=policy?policy->GetHandleForObject(qt,quest):0;
        if (!handle||!policy->HandleIsType(qt,handle)||!policy->IsHandleObjectAvailable(handle)||
            policy->GetObjectForHandle(qt,handle)!=quest) return false;
        BSFixedString scope(script.c_str()),method("OnSleepStart");
        void* callback=nullptr;
        auto* storage=Memory::Allocate(sizeof(SleepTravelArguments));
        if (!storage) return false;
        auto* args=::new(storage) SleepTravelArguments(start,end);
        return vm->virtualMachine->DispatchMethodCall2(handle,scope,method,args,callback);
    }
    catch (...) {return false;}
}

namespace
{
struct SleepBonusArguments final:BSScript::IFunctionArguments
{
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override
    {
        out.SetSize(1);
        if(!out.vars||out.size!=1||out.capacity<1)return false;
        out.vars[0].Set(false);
        return true;
    }
};
}
namespace
{
constexpr const char* survivalPlugin="ccQDRSSE001-SurvivalMode.esl";
constexpr const char* survivalScript="Survival_NeedExhaustion";
constexpr const char* survivalAliasScript="Survival_ExhaustionSleepDetection";
constexpr uint32_t globalType=9; // CommonLibSSE-NG FormType::Global (GLOB)
struct SurvivalSleepArguments final:BSScript::IFunctionArguments
{
    explicit SurvivalSleepArguments(float amount):Amount(amount){}
    float Amount;
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override
    {
        out.SetSize(2);
        if(!out.vars||out.size!=2||out.capacity<2)return false;
        out.vars[0].Set(Amount);
        out.vars[1].Set(true); // the admitted shared sleep is indoors
        return true;
    }
};
uint64_t ScriptPropertyHandle(BSScript::IVirtualMachine* vm,BoundScript& bound,const char* name)
{
    BSScript::Variable value;
    if(!vm->GetPropertyValue(bound.Value,name,value))return 0;
    auto* object=value.GetObject();
    return object?object->GetHandle():0;
}
void* ScriptPropertyForm(BSScript::IVirtualMachine* vm,BoundScript& bound,const char* name,uint32_t type)
{
    auto* policy=vm->GetObjectHandlePolicy();
    const auto h=ScriptPropertyHandle(vm,bound,name);
    return policy&&h&&policy->HandleIsType(type,h)&&policy->IsHandleObjectAvailable(h)?
        policy->GetObjectForHandle(type,h):nullptr;
}
TESGlobal* SurvivalEnabledGlobal(const Mod* mod)
{
    // Plugin-local 0x826 is Survival_ModeEnabled, corroborated by the
    // Starfrost-Widgets native reader. Runtime plugin ID is never hardcoded.
    auto* form=mod&&mod->IsLoaded()?TESForm::GetById(mod->GetFormId(0x826)):nullptr;
    return form&&static_cast<uint32_t>(form->formType)==globalType?static_cast<TESGlobal*>(form):nullptr;
}
}
PersonalSleepEffect PreparePersonalSleepBonus(uint8_t hours) noexcept
{
    // Resolve only the installed game's official survival quest, its bound
    // script and PlayerAlias. Do not copy fatigue, rates or bonuses from the host.
    try
    {
        if(!hours||hours>24)return {};
        auto* manager=ModManager::Get();
        if(!manager)return {};
        auto* mod=manager->GetByName(survivalPlugin);
        auto* enabled=SurvivalEnabledGlobal(mod);
        const auto mode=RestSleepPolicy::Select(mod&&mod->IsLoaded(),enabled!=nullptr,enabled?enabled->f:0.f);
        if(mode==RestSleepPolicy::Mode::Vanilla)return {mode,0,0};
        if(mode!=RestSleepPolicy::Mode::Survival)return {};
        auto* game=GameVM::Get();
        auto* player=PlayerCharacter::Get();
        if(!game||!game->virtualMachine||game->inactive||!player)return {};
        auto* vm=game->virtualMachine;
        const auto mask=mod->IsLite()?0xFFFFF000u:0xFF000000u;
        TESQuest* found{};
        BoundScript exhaustion;
        for(auto* q:manager->quests)
        {
            if(!q||q->IsStopped()||(q->formID&mask)!=(mod->GetFormId(0)&mask))continue;
            const auto handle=HouseHandle(vm,q);
            BoundScript candidate;
            if(!handle||!vm->FindBoundObject(handle,survivalScript,candidate.Value)||
                !candidate.Value||candidate.Value->GetHandle()!=handle)continue;
            if(found)return {}; // ambiguous binding; never call an arbitrary script
            found=q;exhaustion.Value=candidate.Value;candidate.Value=nullptr;
        }
        if(!found)return {};
        const auto aliasHandle=ScriptPropertyHandle(vm,exhaustion,"PlayerAlias");
        BoundScript alias;
        if(!aliasHandle||!vm->FindBoundObject(aliasHandle,survivalAliasScript,alias.Value)||
            !alias.Value||alias.Value->GetHandle()!=aliasHandle)return {};
        if(ScriptPropertyForm(vm,alias,"PlayerRef",static_cast<uint32_t>(Actor::Type))!=player||
            ScriptPropertyForm(vm,alias,"Survival_ModeEnabled",globalType)!=enabled)return {};
        auto* rate=static_cast<TESGlobal*>(ScriptPropertyForm(vm,alias,"Survival_ExhaustionRestorePerHour",globalType));
        float amount{};
        if(!rate||!RestSleepPolicy::RestoreAmount(hours,rate->f,amount))return {};
        // This is the native OnSleepStart flag, set before GameDaysPassed
        // advances so the native exhaustion update treats the interval as rest.
        // OnSleepStop's stale lastSleepStartTime is deliberately not reused.
        BSScript::Variable sleeping;
        if(!vm->GetPropertyValue(exhaustion.Value,"playerSleeping",sleeping)||sleeping.type!=BSScript::Variable::kBoolean)return {};
        if(!sleeping.data.b)
        {
            sleeping.Set(true);
            if(!vm->SetPropertyValue(exhaustion.Value,"playerSleeping",sleeping))return {};
        }
        return {mode,found->formID,amount};
    }
    catch (...) {return {};}
}
bool DispatchPersonalSleepBonus(PersonalSleepEffect effect) noexcept
{
    // Do not broadcast sleep events: DBEntranceQuest and other story
    // listeners must only see the initiating native sleep.
    try
    {
        const bool survival=effect.Kind==RestSleepPolicy::Mode::Survival;
        if(!survival&&effect.Kind!=RestSleepPolicy::Mode::Vanilla)return false;
        auto* game=GameVM::Get();
        auto* quest=Cast<TESQuest>(TESForm::GetById(survival?effect.Quest:0xFC1A2));
        if(!game||!game->virtualMachine||game->inactive||!quest||quest->IsStopped())return false;
        auto* vm=game->virtualMachine;
        const auto handle=HouseHandle(vm,quest);
        BoundScript object;
        const char* script=survival?survivalScript:"PlayerSleepQuestScript";
        if(!handle||!vm->FindBoundObject(handle,script,object.Value)||!object.Value||object.Value->GetHandle()!=handle)return false;
        BSFixedString scope(script);
        void* callback=nullptr;
        if(survival)
        {
            if(!std::isfinite(effect.Amount)||effect.Amount<0.f)return false;
            auto* storage=Memory::Allocate(sizeof(SurvivalSleepArguments));
            if(!storage)return false;
            BSFixedString method("DecreaseExhaustion");
            return vm->DispatchMethodCall2(handle,scope,method,::new(storage) SurvivalSleepArguments(effect.Amount),callback);
        }
        BSFixedString method("OnSleepStop");
        auto* storage=Memory::Allocate(sizeof(SleepBonusArguments));
        if(!storage)return false;
        return vm->DispatchMethodCall2(handle,scope,method,::new(storage) SleepBonusArguments(),callback);
    }
    catch (...) {return false;}
}

void RecordNativeDragonAbsorption(uint32_t form) noexcept;
namespace
{
// Exact original exterior construction stack. No manual list of recipes.
// Record only the lower native effect reached from a crafted token's event,
// not our own replay or arbitrary EnableNoWait calls.
struct ExteriorObservation {uint32_t Plot{},Token{},Index{},Marker{};uint64_t Epoch{};};
bool ExteriorFrame(const DragonFrameView* f,const char* script,const char* name,uint32_t params)
{
    return f&&f->Parent&&f->Function&&f->Function->GetParamCount()==params&&f->Size>=params&&
        f->Function->GetObjectTypeName().AsAscii()&&f->Function->GetName().AsAscii()&&
        !_stricmp(f->Function->GetObjectTypeName().AsAscii(),script)&&!_stricmp(f->Function->GetName().AsAscii(),name);
}
BSScript::Variable* ExteriorArg(DragonFrameView* f,uint32_t index)
{
    auto* frame=reinterpret_cast<BSScript::StackFrame*>(f);
    return frame->GetStackFrameVariable(index,frame->GetPageForFrame());
}
void* ExteriorObject(BSScript::IObjectHandlePolicy* policy,const BSScript::Variable* value,uint32_t type)
{
    auto* object=value?value->GetObject():nullptr;
    const auto handle=object?object->GetHandle():0;
    return policy&&handle&&policy->HandleIsType(type,handle)&&policy->IsHandleObjectAvailable(handle)?
        policy->GetObjectForHandle(type,handle):nullptr;
}
std::optional<ExteriorObservation> ObserveExteriorNative(BSScript::NativeFunctionBase* function,void* argument)
{
    if(!argument||!World::Exists()||World::Get().IsLoadingSave()||
        !function->GetName().AsAscii()||_stricmp(function->GetName().AsAscii(),"EnableNoWait")||
        !function->GetObjectTypeName().AsAscii()||_stricmp(function->GetObjectTypeName().AsAscii(),"ObjectReference"))return {};
    auto* stack=*static_cast<DragonStackView**>(argument);
    auto* native=stack?stack->Top:nullptr;
    auto* house=native?native->Previous:nullptr;
    auto* master=house?house->Previous:nullptr;
    auto* source=master?master->Previous:nullptr;
    if(!ExteriorFrame(house,"BYOHHouseScript","BuildHouseExteriorPart",1)||
        !ExteriorFrame(master,"BYOHHouseBuildingScript","BuildHouseExteriorPart",3)||
        !ExteriorFrame(source,"BYOHBuildingObjectExteriorScript","OnContainerChanged",2)||
        native->Parent!=house->Parent||house->Parent!=master->Parent||master->Parent!=source->Parent)return {};
    auto* game=GameVM::Get();auto* policy=game&&game->virtualMachine&&!game->inactive?
        game->virtualMachine->GetObjectHandlePolicy():nullptr;
    auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if(!policy||!dlc||!dlc->IsLoaded()||dlc->IsLite())return {};
    constexpr uint32_t qt=static_cast<uint32_t>(FormType::QuestItem),rt=61,mt=32;
    auto* q=static_cast<TESQuest*>(ExteriorObject(policy,&house->Self,qt));
    auto* m=static_cast<TESQuest*>(ExteriorObject(policy,&master->Self,qt));
    auto* ref=static_cast<TESObjectREFR*>(ExteriorObject(policy,&native->Self,rt));
    auto* token=static_cast<TESForm*>(ExteriorObject(policy,ExteriorArg(master,2),mt));
    const auto* index=ExteriorArg(house,0);
    if(!q||!m||m->formID!=dlc->GetFormId(0x305D)||!ref||ref->IsTemporary()||ref->IsDeleted()||
        !ref->IsDisabled()||!token||static_cast<uint32_t>(token->formType)!=mt||
        ExteriorObject(policy,&source->Self,mt)!=token||
        DragonFrameActor(ExteriorArg(source,0))!=PlayerCharacter::Get()||!PlayerCharacter::Get()||
        !index||index->type!=BSScript::Variable::kInteger||index->data.i<0||index->data.i>=128)return {};
    const auto* old=ExteriorArg(source,1);
    if(!old||old->GetObject())return {};
    const auto local=[](uint32_t id){return id&0xFFFFFFu;};
    if(!HomeCityPurchase::PlotByQuest(local(q->formID))||dlc->GetFormId(local(q->formID))!=q->formID||
        dlc->GetFormId(local(token->formID))!=token->formID||dlc->GetFormId(local(ref->formID))!=ref->formID)return {};
    return ExteriorObservation{local(q->formID),local(token->formID),static_cast<uint32_t>(index->data.i),
        local(ref->formID),ScriptedTravelEpoch()};
}
struct ExteriorBinding
{
    BSScript::IVirtualMachine* Vm{};
    uint64_t Handle{};
    TESObjectREFR* Marker{};
    TESObjectREFR* Holding{};
    TESBoundObject* Token{};
    bool InTrigger{};
    TESQuest* Quest{};
    uint64_t MasterHandle{};
    uint32_t Location{};
    bool Remodeled{};
    TESBoundObject* OtherToken{};
};
// Read an original VMAD object-array entry. The local property variable
// retains the VM reference while reading; do not modify VM arrays.
void* ConstructionArrayEntry(BSScript::IVirtualMachine* vm,BoundScript& bound,const char* name,
    uint32_t index,uint32_t type)
{
    BSScript::Variable list;list.type=BSScript::Variable::kEmpty;list.data.pObj=nullptr;
    if(!vm->GetPropertyValue(bound.Value,name,list)||list.type<=BSScript::Variable::kMax||
        !(list.type&1)||!list.data.pObj)return nullptr;
    const auto* bytes=reinterpret_cast<const uint8_t*>(list.data.pObj);
    uint32_t size{};std::memcpy(&size,bytes+0x10,sizeof(size));
    if(!size||size>1024||index>=size)return nullptr;
    static_assert(sizeof(BSScript::Variable)==0x10);
    return ExteriorObject(vm->GetObjectHandlePolicy(),
        reinterpret_cast<const BSScript::Variable*>(bytes+0x20)+index,type);
}
// Resolve the exact native master, room flag and price via its live
// properties. CommonLibSSE-NG ReferenceAlias VMTYPEID=140; the registered
// GetReference native callback avoids guessing the alias object's layout.
struct StewardMasterBinding
{
    BSScript::IVirtualMachine* Vm{};
    TESQuest* Quest{};
    BoundScript Script;
};
bool StewardMaster(StewardMasterBinding& b)
{
    auto* game=GameVM::Get();auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if(!game||game->inactive||!game->virtualMachine||!dlc||!dlc->IsLoaded()||dlc->IsLite())return false;
    b.Vm=game->virtualMachine;
    b.Quest=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(HomeCityPurchase::StewardMaster)));
    const auto handle=HouseHandle(b.Vm,b.Quest);
    return handle&&!b.Quest->IsStopped()&&b.Vm->FindBoundObject(handle,"BYOHHouseBuildingScript",b.Script.Value)&&
        b.Script.Value&&b.Script.Value->GetHandle()==handle;
}
const HomeCityPurchase::House* StewardForActor(StewardMasterBinding& b,const Actor* actor,uint32_t room)
{
    if(!actor||room>=HomeCityPurchase::StewardRoomCount)return nullptr;
    const auto* address=stewardAliasRef.load(std::memory_order_acquire);
    if(!address)return nullptr;
    const HomeCityPurchase::House* order=nullptr;
    for(uint32_t i=0;i<HomeCityPurchase::Plots.size();++i)
    {
        const auto& plot=HomeCityPurchase::Plots[i];
        if(ConstructionArrayEntry(b.Vm,b.Script,"HouseQuests",i,questFormType)!=PlotQuest(plot))return nullptr;
        auto* alias=ConstructionArrayEntry(b.Vm,b.Script,"HouseStewards",i,140);
        if(!alias)continue;
        const auto* ref=stewardAliasRefLong.load(std::memory_order_acquire)?
            reinterpret_cast<TESObjectREFR*(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,void*)>(const_cast<void*>(address))(b.Vm,0,alias):
            reinterpret_cast<TESObjectREFR*(__fastcall*)(void*)>(const_cast<void*>(address))(alias);
        if(ref!=static_cast<const TESObjectREFR*>(actor))continue;
        if(order)return nullptr; // ambiguous steward binding
        order=HomeCityPurchase::StewardOrder(plot.EstateQuest,room);
    }
    return order;
}
struct StewardRoomBinding {BSScript::IVirtualMachine* Vm{};TESGlobal* Flag{};TESGlobal* Cost{};};
TESGlobal* StewardGlobal(BGSListForm* list,uint32_t index)
{
    if(!list||list->iScriptAddedFormCount||!list->ArrayOfForms.data||
        list->ArrayOfForms.length>1024||index>=list->ArrayOfForms.length)return nullptr;
    auto* form=list->ArrayOfForms[index];
    return form&&static_cast<uint32_t>(form->formType)==9&&!form->IsDeleted()&&!form->IsTemporary()?
        static_cast<TESGlobal*>(form):nullptr;
}
bool ResolveStewardRoom(const HomeCityPurchase::House& order,StewardRoomBinding& out)
{
    if(!order.StewardRoom||order.StewardRoom>HomeCityPurchase::StewardRoomCount)return false;
    const auto* plot=HomeCityPurchase::Find(order.Parent);
    if(!plot||!plot->EstateQuest)return false;
    StewardMasterBinding master;
    if(!StewardMaster(master))return false;
    uint32_t location=0;
    while(location<HomeCityPurchase::Plots.size()&&HomeCityPurchase::Plots[location].Cell!=plot->Cell)++location;
    auto* quest=PlotQuest(*plot);
    BoundScript house;
    if(location>=HomeCityPurchase::Plots.size()||!quest||
        ConstructionArrayEntry(master.Vm,master.Script,"HouseQuests",location,questFormType)!=quest||
        !PlotBound(*plot,master.Vm,quest,house))return false;
    if(order.StewardRoom==1)
    {
        // The small-house order is superseded by the original remodel;
        // never restore it into the entryway or revive its old furniture.
        BSScript::Variable remodeled;
        if(!master.Vm->GetPropertyValue(house.Value,"bRoom1Remodeled",remodeled)||
            remodeled.type!=BSScript::Variable::kBoolean||remodeled.data.b)return false;
    }
    auto* flags=static_cast<BGSListForm*>(ScriptPropertyForm(master.Vm,house,"RoomDoneFlags",0x5B));
    auto* prices=static_cast<BGSListForm*>(ScriptPropertyForm(master.Vm,master.Script,"BYOHHouseRoomCostList",0x5B));
    const auto room=order.StewardRoom-1;
    auto* flag=StewardGlobal(flags,room);auto* cost=StewardGlobal(prices,room);
    if(!flag||!cost||flag==cost||!std::isfinite(cost->f)||cost->f<1.f||double(cost->f)>INT32_MAX)return false;
    out={master.Vm,flag,cost};return true;
}
CityHomeClient::Local ReadStewardOrder(const HomeCityPurchase::House& order)
{
    using L=CityHomeClient::Local;
    StewardRoomBinding b;
    if(!ResolveStewardRoom(order,b))return L::Unknown;
    if(b.Flag->f==1.f)return L::Unowned;
    if(b.Flag->f==2.f||b.Flag->f==3.f)return L::Owned;
    return L::Unknown; // not built, or ambiguous state
}
bool ApplyStewardOrder(const HomeCityPurchase::House& order)
{
    StewardRoomBinding b;
    const auto* address=stewardSetValue.load(std::memory_order_acquire);
    if(!address||!ResolveStewardRoom(order,b)||b.Flag->f!=1.f)return false;
    // This is the exact non-gold effect of vanilla BuyRoomFurniture.
    // Do not call EnableRoomFurniture here: an order isn't an arrival.
    if(stewardSetValueLong.load(std::memory_order_acquire))
        reinterpret_cast<void(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,TESGlobal*,float)>(const_cast<void*>(address))(b.Vm,0,b.Flag,2.f);
    else reinterpret_cast<void(__fastcall*)(TESGlobal*,float)>(const_cast<void*>(address))(b.Flag,2.f);
    return b.Flag->f==2.f;
}
uint32_t StewardCharge(DragonFrameView* caller,BSScript::IObjectHandlePolicy* policy)
{
    if(!ExteriorFrame(caller,"BYOHHouseBuildingScript","BuyRoomFurniture",2))return 0;
    StewardMasterBinding b;
    if(!StewardMaster(b)||ExteriorObject(policy,&caller->Self,questFormType)!=b.Quest)return 0;
    const auto* room=ExteriorArg(caller,1);
    if(!room||room->type!=BSScript::Variable::kInteger||room->data.i<0)return 0;
    const auto* order=StewardForActor(b,DragonFrameActor(ExteriorArg(caller,0)),static_cast<uint32_t>(room->data.i));
    return order?order->Cell:0;
}
bool ExactInt(BSScript::IVirtualMachine* vm,BoundScript& bound,const char* name,uint32_t expected)
{
    BSScript::Variable value;
    return vm->GetPropertyValue(bound.Value,name,value)&&value.type==BSScript::Variable::kInteger&&
        value.data.i>=0&&static_cast<uint32_t>(value.data.i)==expected;
}
bool EmptyProperty(BSScript::IVirtualMachine* vm,BoundScript& bound,const char* name)
{
    BSScript::Variable value;
    return vm->GetPropertyValue(bound.Value,name,value)&&!value.GetObject();
}
// The native trophy base stores no estate-specific trophy catalog.
// Resolve the original base's two linked refs, using the registered
// ObjectReference.GetLinkedRef callback and its native signature flag.
TESObjectREFR* TrophyLink(BSScript::IVirtualMachine* vm,TESObjectREFR* ref,TESForm* keyword)
{
    const auto* address=trophyLinkedRef.load(std::memory_order_acquire);
    if(!address||!ref)return nullptr;
    return trophyLinkedRefLong.load(std::memory_order_acquire)?
        reinterpret_cast<TESObjectREFR*(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,TESObjectREFR*,TESForm*)>(const_cast<void*>(address))(vm,0,ref,keyword):
        reinterpret_cast<TESObjectREFR*(__fastcall*)(TESObjectREFR*,TESForm*)>(const_cast<void*>(address))(ref,keyword);
}
uint32_t TrophyPlot(TESObjectREFR* ref)
{
    auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* cell=ref?ref->GetParentCellEx():nullptr;
    if(!dlc||!cell||!dlc->IsLoaded()||dlc->IsLite())return 0;
    const auto local=cell->formID&0xFFFFFFu;
    return dlc->GetFormId(local)==cell->formID?HomeCityPurchase::PlotByInteriorCell(local):0;
}
struct TrophyBinding
{
    BSScript::IVirtualMachine* Vm{};
    uint64_t Handle{};
    TESObjectREFR *Base{},*Build{},*Idle{};
    BGSListForm* PlaceList{};
    TESForm* Placed{};
};
bool ResolveTrophy(HomeLumber::Exterior& e,TrophyBinding& out,bool describe=false)
{
    if(!e.Trophy||(!describe&&!HomeLumber::Valid(e)))return false;
    auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* game=GameVM::Get();auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    if(!dlc||!dlc->IsLoaded()||dlc->IsLite()||!policy||!trophyLinkedRef.load(std::memory_order_acquire))return false;
    auto* master=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(0x305D)));
    auto* quest=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(e.Plot)));
    if(!master||!quest||quest->IsStopped())return false;
    auto getRef=[&](uint32_t id)->TESObjectREFR*{
        if(!id||id>0xFFFFFFu)return nullptr;
        auto* ref=Cast<TESObjectREFR>(TESForm::GetById(dlc->GetFormId(id)));
        return ref&&!ref->IsTemporary()&&!ref->IsDeleted()?ref:nullptr;
    };
    auto* base=getRef(e.Marker);auto* build=getRef(e.BuildMarker);
    auto* idle=getRef(e.IdleMarker);
    if(!base||!build||(e.IdleMarker&&!idle)||TrophyPlot(base)!=e.Plot||
        base->GetParentCellEx()!=build->GetParentCellEx()||
        (idle&&idle->GetParentCellEx()!=base->GetParentCellEx())||!base->baseForm||
        static_cast<uint32_t>(base->baseForm->formType)!=40)return false;
    const auto bh=policy->GetHandleForObject(61,base),mh=HouseHandle(vm,master);
    BoundScript bench,building;
    if(!bh||!mh||!vm->FindBoundObject(bh,"BYOHHouseTrophyBaseScript",bench.Value)||
        !bench.Value||bench.Value->GetHandle()!=bh||
        ScriptPropertyForm(vm,bench,"BYOHHouseBuilding",questFormType)!=master||
        !vm->FindBoundObject(mh,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=mh)return false;
    auto* keyword=static_cast<TESForm*>(ScriptPropertyForm(vm,bench,"BYOHBuildingTrophyLink",4));
    if(!keyword||TrophyLink(vm,base,nullptr)!=build||TrophyLink(vm,base,keyword)!=idle)return false;
    auto* list=static_cast<BGSListForm*>(ScriptPropertyForm(vm,building,"BYOHHouseBuildingTrophyMasterList",0x5B));
    auto* placed=static_cast<BGSListForm*>(ScriptPropertyForm(vm,building,"BYOHHouseBuildingTrophyPlaceList",0x5B));
    if(!list||!placed||ScriptPropertyForm(vm,bench,"BYOHHouseBuildingTrophyMasterList",0x5B)!=list||
        list->iScriptAddedFormCount||placed->iScriptAddedFormCount||!list->ArrayOfForms.data||
        !placed->ArrayOfForms.data||!list->ArrayOfForms.length||list->ArrayOfForms.length>1024||
        list->ArrayOfForms.length!=placed->ArrayOfForms.length)return false;
    auto* token=TESForm::GetById(dlc->GetFormId(e.Token));
    if(!token||static_cast<uint32_t>(token->formType)!=32)return false;
    // BuildTrophy calls GetFormListIndex with only the ID. Verify its
    // first matching recipe, not just membership of the token in the list.
    uint32_t index=0;
    for(;index<list->ArrayOfForms.length;++index)
    {
        auto* form=list->ArrayOfForms[index];
        if(!form||static_cast<uint32_t>(form->formType)!=32)return false;
        const auto h=policy->GetHandleForObject(32,form);BoundScript recipe;
        if(!h||!vm->FindBoundObject(h,"BYOHBuildingObjectTrophyScript",recipe.Value)||
            !recipe.Value||recipe.Value->GetHandle()!=h||
            ScriptPropertyForm(vm,recipe,"BYOHHouseBuilding",questFormType)!=master)return false;
        if(!ExactInt(vm,recipe,"ID",e.PartId))continue;
        if(form!=token)return false;
        break;
    }
    if(index>=list->ArrayOfForms.length||(!describe&&e.Index!=index)||!placed->ArrayOfForms[index])return false;
    if(describe)e.Index=index;
    if(!HomeLumber::Valid(e))return false;
    out={vm,mh,base,build,idle,placed,placed->ArrayOfForms[index]};return true;
}
Workbench::ExteriorState TrophyReadback(bool attached,bool destroyed,bool idleReady,bool idleInitial,
    uint32_t matching,uint32_t other)
{
    using E=Workbench::ExteriorState;
    if(matching==1&&!other&&destroyed&&idleReady)return E::Complete;
    if(!matching&&!other&&attached&&!destroyed&&idleInitial)return E::Missing;
    // A verified trophy can later unload. Its durable base/idle flags
    // must still agree; an unverified partial state is not completion.
    if(!attached&&destroyed&&idleReady&&!matching&&!other)return E::Deferred;
    return E::Unknown;
}
Workbench::ExteriorState ReadTrophy(const HomeLumber::Exterior& e)
{
    using E=Workbench::ExteriorState;
    auto copy=e;TrophyBinding b;
    if(!ResolveTrophy(copy,b))return E::Unknown;
    auto* cell=b.Build->GetParentCellEx();
    if(!cell)return E::Unknown;
    // PlaceAtMe creates a save-local reference. Never transfer its FF id.
    // Check the actual created base form at the original placement marker.
    // A missing/unattached cell cannot prove absence and authorize a spawn.
    uint32_t matching=0,other=0;
    for(uint32_t i=0;cell->refData.refArray&&i<cell->refData.capacity;++i)
    {
        auto* ref=cell->refData.refArray[i].Get();
        if(!ref||!ref->IsTemporary()||ref->IsDeleted()||!ref->baseForm||
            ref->GetParentCellEx()!=cell)continue;
        const float dx=ref->position.x-b.Build->position.x,dy=ref->position.y-b.Build->position.y,
            dz=ref->position.z-b.Build->position.z;
        if(!std::isfinite(dx)||!std::isfinite(dy)||!std::isfinite(dz)||dx*dx+dy*dy+dz*dz>256.f)continue;
        for(uint32_t k=0;k<b.PlaceList->ArrayOfForms.length;++k)
            if(b.PlaceList->ArrayOfForms[k]==ref->baseForm)
            {
                if(ref->baseForm==b.Placed&&!ref->IsDisabled())++matching;
                else ++other;
                break;
            }
    }
    // TESForm::RecordFlags::kDestroyed, CommonLibSSE-NG (1 << 23).
    const bool attached=cell->IsAttached();
    if(attached&&!cell->refData.refArray)return E::Unknown;
    return TrophyReadback(attached,(b.Base->flags&(1u<<23))!=0,
        !b.Idle||!b.Idle->IsDisabled(),!b.Base->IsDisabled()&&(!b.Idle||b.Idle->IsDisabled()),matching,other);
}
// Only pack an existing, verified original reference; no custom script
// instances. CommonLibSSE-NG PackHandle/BindID, Object::type at 0x08,
// ObjectBindPolicy::BindObject AE 104184. Transfer the owning reference
// returned by FindBoundObject/CreateObject2 into the Variable.
bool PackTrophyRef(BSScript::IVirtualMachine* vm,TESObjectREFR* ref,BSScript::Variable& value)
{
    value.Clear();
    if(!ref)return true;
    auto* policy=vm->GetObjectHandlePolicy();
    const auto handle=policy?policy->GetHandleForObject(61,ref):0;
    if(!handle||!policy->HandleIsType(61,handle)||!policy->IsHandleObjectAvailable(handle)||
        policy->GetObjectForHandle(61,handle)!=ref)return false;
    BoundScript object;
    if(!vm->FindBoundObject(handle,"ObjectReference",object.Value))
    {
        if(object.Value)return false;
        BSFixedString name("ObjectReference");
        auto* bind=vm->GetObjectBindPolicy1();
        if(!bind||!vm->CreateObject2(name,object.Value)||!object.Value)return false;
        TP_THIS_FUNCTION(TBindObject,void,void,BSScript::Object*&,uint64_t);
        POINTER_SKYRIMSE(TBindObject,bindObject,104184);
        TiltedPhoques::ThisCall(bindObject,bind,object.Value,handle);
    }
    if(!object.Value||object.Value->GetHandle()!=handle)return false;
    uint64_t type{};
    std::memcpy(&type,reinterpret_cast<const uint8_t*>(object.Value)+0x08,sizeof(type));
    if(type<=BSScript::Variable::kMax||(type&1))return false;
    value.type=static_cast<BSScript::Variable::Type>(type);
    value.data.pObj=object.Value;object.Value=nullptr;
    return ExteriorObject(policy,&value,61)==ref;
}
constexpr std::array<const char*,3> TrophyProperties{"TrophyBase","TrophyBuildMarker","TrophyIdleMarker"};
// Original SetTrophyBase is exactly these three assignments. Store actual
// previous VM variables for rollback if dispatch cannot be accepted.
bool SetTrophyContext(const TrophyBinding& b,BoundScript& building,
    std::array<BSScript::Variable,3>& previous)
{
    if(!b.Vm->FindBoundObject(b.Handle,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=b.Handle)return false;
    std::array<BSScript::Variable,3> next;
    TESObjectREFR* refs[]={b.Base,b.Build,b.Idle};
    for(size_t i=0;i<3;++i)
        if(!b.Vm->GetPropertyValue(building.Value,TrophyProperties[i],previous[i])||
            !PackTrophyRef(b.Vm,refs[i],next[i]))return false;
    for(size_t i=0;i<3;++i)
    {
        if(!b.Vm->SetPropertyValue(building.Value,TrophyProperties[i],next[i])||
            ScriptPropertyForm(b.Vm,building,TrophyProperties[i],61)!=refs[i])
        {
            for(size_t j=0;j<=i;++j)b.Vm->SetPropertyValue(building.Value,TrophyProperties[j],previous[j]);
            return false;
        }
    }
    return true;
}
struct TrophyObservation
{
    uint32_t Plot{},Token{},Part{},Base{},Build{},Idle{};uint64_t Epoch{};
};
std::optional<TrophyObservation> ObserveTrophyNative(BSScript::NativeFunctionBase* function,void* argument)
{
    if(!argument||!World::Exists()||World::Get().IsLoadingSave()||
        !function->GetName().AsAscii()||_stricmp(function->GetName().AsAscii(),"SetValue")||
        !function->GetObjectTypeName().AsAscii()||_stricmp(function->GetObjectTypeName().AsAscii(),"GlobalVariable"))return {};
    auto* stack=*static_cast<DragonStackView**>(argument);
    auto* native=stack?stack->Top:nullptr;
    auto* update=native?native->Previous:nullptr;
    auto* master=update?update->Previous:nullptr;
    auto* source=master?master->Previous:nullptr;
    if(!ExteriorFrame(update,"BYOHHouseBuildingScript","UpdateLogCount",0)||
        !ExteriorFrame(master,"BYOHHouseBuildingScript","BuildTrophy",1)||
        native->Parent!=update->Parent||update->Parent!=master->Parent)return {};
    auto* game=GameVM::Get();auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if(!policy||!dlc||!dlc->IsLoaded()||dlc->IsLite())return {};
    auto* quest=static_cast<TESQuest*>(ExteriorObject(policy,&master->Self,questFormType));
    const auto* part=ExteriorArg(master,0);
    if(!quest||quest->formID!=dlc->GetFormId(0x305D)||
        ExteriorObject(policy,&update->Self,questFormType)!=quest||
        !part||part->type!=BSScript::Variable::kInteger||part->data.i<0)return {};
    const auto h=HouseHandle(vm,quest);BoundScript building;
    if(!h||!vm->FindBoundObject(h,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=h)return {};
    auto* base=static_cast<TESObjectREFR*>(ScriptPropertyForm(vm,building,"TrophyBase",61));
    auto* build=static_cast<TESObjectREFR*>(ScriptPropertyForm(vm,building,"TrophyBuildMarker",61));
    auto* idle=static_cast<TESObjectREFR*>(ScriptPropertyForm(vm,building,"TrophyIdleMarker",61));
    const auto local=[&](const TESForm* form)->uint32_t{
        if(!form||form->IsTemporary()||form->IsDeleted())return 0;
        const auto id=form->formID&0xFFFFFFu;
        return dlc->GetFormId(id)==form->formID?id:0;
    };
    const auto plot=TrophyPlot(base),b=local(base),m=local(build),i=local(idle);
    if(!plot||!b||!m||(idle&&!i)||!(base->flags&(1u<<23)))return {};
    uint32_t token=0;
    if(source)
    {
        if(!ExteriorFrame(source,"BYOHBuildingObjectTrophyScript","OnContainerChanged",2)||
            source->Parent!=master->Parent)return {};
        auto* form=static_cast<TESForm*>(ExteriorObject(policy,&source->Self,32));
        const auto* old=ExteriorArg(source,1);
        if(!form||!old||old->GetObject()||!PlayerCharacter::Get()||
            DragonFrameActor(ExteriorArg(source,0))!=PlayerCharacter::Get())return {};
        token=local(form);if(!token)return {};
    }
    return TrophyObservation{plot,token,static_cast<uint32_t>(part->data.i),b,m,i,ScriptedTravelEpoch()};
}
bool StructureRecipe(BSScript::IVirtualMachine* vm,BoundScript& recipe,const HomeLumber::Exterior& e,bool describe)
{
    BSScript::Variable layout;
    // The source event also removes mutually exclusive tokens. Do not
    // skip that behavior for a replaceable plan or workbench operation.
    return ExactInt(vm,recipe,"ID",e.PartId)&&ExactInt(vm,recipe,"FinishRoomID",e.Finish)&&
        ExactInt(vm,recipe,"StartRoomID",e.Start)&&
        vm->GetPropertyValue(recipe.Value,"bDisableAdditionLayouts",layout)&&
        layout.type==BSScript::Variable::kBoolean&&layout.data.b==bool(e.LayoutSequence)&&
        (describe||e.LayoutSequence||e.ToggleSequence||
            (EmptyProperty(vm,recipe,"RemoveItem")&&EmptyProperty(vm,recipe,"RemoveItem2")));
}
// Resolve exactly one native reciprocal hidden token. No guessed item IDs.
TESForm* ToggleOther(BSScript::IVirtualMachine* vm,BoundScript& recipe)
{
    TESForm* other=nullptr;
    for(const auto* name:{"RemoveItem","RemoveItem2"})
    {
        if(EmptyProperty(vm,recipe,name))continue;
        auto* form=static_cast<TESForm*>(ScriptPropertyForm(vm,recipe,name,32));
        if(!form||other)return nullptr;
        other=form;
    }
    return other;
}
TESObjectREFR* ToggleEffect(BSScript::IVirtualMachine* vm,BoundScript& house,uint32_t index,bool& disabled)
{
    TESObjectREFR* ref=nullptr;
    for(const auto* name:{"EnableList","EnableList2","EnableList3","EnableList4","DisableList","DisableList2"})
    {
        auto* entry=static_cast<TESObjectREFR*>(ConstructionArrayEntry(vm,house,name,index,61));
        if(!entry)continue;
        const bool disable=name[0]=='D';
        if(ref&&(entry!=ref||disable!=disabled))return nullptr;
        ref=entry;disabled=disable;
    }
    return ref;
}
bool ResolveToggle(BSScript::IVirtualMachine* vm,BoundScript& house,BoundScript& recipe,
    BGSListForm* list,TESQuest* master,TESForm* form,HomeLumber::Exterior& e,
    bool describe,TESBoundObject*& otherToken,TESObjectREFR*& marker)
{
    if(e.Start||e.Finish||e.LayoutSequence)return false;
    auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* policy=vm->GetObjectHandlePolicy();
    auto* other=ToggleOther(vm,recipe);
    if(!dlc||!policy||!other||other==form||static_cast<uint32_t>(other->formType)!=32)return false;
    const auto local=other->formID&0xFFFFFFu;
    if(!local||dlc->GetFormId(local)!=other->formID)return false;
    const auto h=policy->GetHandleForObject(32,other);BoundScript opposite;
    if(!h||!vm->FindBoundObject(h,"BYOHBuildingObjectScript",opposite.Value)||
        !opposite.Value||opposite.Value->GetHandle()!=h||
        ScriptPropertyForm(vm,opposite,"myself",32)!=other||
        ScriptPropertyForm(vm,opposite,"BYOHHouseBuilding",questFormType)!=master||
        ToggleOther(vm,opposite)!=form||!ExactInt(vm,opposite,"StartRoomID",0)||
        !ExactInt(vm,opposite,"FinishRoomID",0))return false;
    BSScript::Variable layout;
    if(!vm->GetPropertyValue(opposite.Value,"bDisableAdditionLayouts",layout)||
        layout.type!=BSScript::Variable::kBoolean||layout.data.b)return false;
    uint32_t index=0;
    while(index<list->ArrayOfForms.length&&list->ArrayOfForms[index]!=other)++index;
    if(index==list->ArrayOfForms.length||index==e.Index)return false;
    bool disabled=false,oppositeDisabled=false;
    marker=ToggleEffect(vm,house,e.Index,disabled);
    if(!marker||ToggleEffect(vm,house,index,oppositeDisabled)!=marker||disabled==oppositeDisabled||
        marker->IsTemporary()||marker->IsDeleted()||!marker->baseForm||
        static_cast<uint32_t>(marker->baseForm->formType)!=40)return false;
    // The pair must actually affect a native interior construction bench.
    const auto mh=policy->GetHandleForObject(61,marker);BoundScript bench;
    if(!mh||!vm->FindBoundObject(mh,"BYOHWorkbenchScript",bench.Value)||
        !bench.Value||bench.Value->GetHandle()!=mh||
        ScriptPropertyForm(vm,bench,"BYOHHouseBuilding",questFormType)!=master)return false;
    otherToken=Cast<TESBoundObject>(other);
    if(!otherToken)return false;
    if(describe){e.ToggleSequence=1;e.OtherToken=local;e.Disabled=disabled;}
    return e.ToggleSequence&&e.OtherToken==local&&e.Disabled==disabled;
}
struct StructureObservation
{
    uint32_t Plot{},Token{},Part{},Finish{},Start{};uint64_t Epoch{};bool Layout{};
};
std::optional<StructureObservation> ObserveStructureNative(BSScript::NativeFunctionBase* function,void* argument)
{
    if(!argument||!World::Exists()||World::Get().IsLoadingSave()||
        !function->GetName().AsAscii()||_stricmp(function->GetName().AsAscii(),"SetValue")||
        !function->GetObjectTypeName().AsAscii()||_stricmp(function->GetObjectTypeName().AsAscii(),"GlobalVariable"))return {};
    auto* stack=*static_cast<DragonStackView**>(argument);
    auto* native=stack?stack->Top:nullptr;
    auto* update=native?native->Previous:nullptr;
    auto* master=update?update->Previous:nullptr;
    auto* source=master?master->Previous:nullptr;
    // UpdateLogCount follows the complete structural/room/family effects
    // in the original master script. Not a generic EnableNoWait hook.
    if(!ExteriorFrame(update,"BYOHHouseBuildingScript","UpdateLogCount",0)||
        !ExteriorFrame(master,"BYOHHouseBuildingScript","BuildHousePart",6)||
        native->Parent!=update->Parent||update->Parent!=master->Parent)return {};
    auto* game=GameVM::Get();auto* policy=game&&game->virtualMachine&&!game->inactive?
        game->virtualMachine->GetObjectHandlePolicy():nullptr;
    auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if(!policy||!dlc||!dlc->IsLoaded()||dlc->IsLite())return {};
    auto* quest=static_cast<TESQuest*>(ExteriorObject(policy,&master->Self,questFormType));
    if(!quest||quest->formID!=dlc->GetFormId(0x305D)||
        ExteriorObject(policy,&update->Self,questFormType)!=quest)return {};
    auto integer=[&](uint32_t i,uint32_t max)->std::optional<uint32_t>{
        const auto* v=ExteriorArg(master,i);
        if(!v||v->type!=BSScript::Variable::kInteger||v->data.i<0||uint32_t(v->data.i)>max)return {};
        return static_cast<uint32_t>(v->data.i);
    };
    const auto location=integer(0,2),part=integer(1,INT32_MAX),finish=integer(3,12),start=integer(4,12);
    const auto* layout=ExteriorArg(master,5);
    if(!location||!part||!finish||!start||!layout||layout->type!=BSScript::Variable::kBoolean||
        (layout->data.b&&(*finish||*start)))return {};
    const auto* formArg=ExteriorArg(master,2);
    if(!formArg)return {};
    uint32_t tokenId=0;
    if(formArg->GetObject())
    {
        if(!ExteriorFrame(source,"BYOHBuildingObjectScript","OnContainerChanged",2)||
            source->Parent!=master->Parent)return {};
        const auto* token=static_cast<TESForm*>(ExteriorObject(policy,formArg,32));
        const auto* old=ExteriorArg(source,1);
        if(!token||ExteriorObject(policy,&source->Self,32)!=token||!old||old->GetObject()||
            !PlayerCharacter::Get()||DragonFrameActor(ExteriorArg(source,0))!=PlayerCharacter::Get())return {};
        tokenId=token->formID&0xFFFFFFu;
        if(!tokenId||dlc->GetFormId(tokenId)!=token->formID)return {};
    }
    // A replay supplies None to the verified master ID lookup. It can
    // acknowledge only the corresponding outstanding client dispatch.
    return StructureObservation{HomeCityPurchase::Plots[*location].EstateQuest,tokenId,*part,*finish,*start,
        ScriptedTravelEpoch(),layout->data.b};
}
struct RemodelObservation
{
    uint32_t Plot{},Token{},Part{},Marker{};uint64_t Epoch{};
};
std::optional<RemodelObservation> ObserveRemodelNative(BSScript::NativeFunctionBase* function,void* argument)
{
    if(!argument||!World::Exists()||World::Get().IsLoadingSave()||
        !function->GetName().AsAscii()||_stricmp(function->GetName().AsAscii(),"DisableNoWait")||
        !function->GetObjectTypeName().AsAscii()||_stricmp(function->GetObjectTypeName().AsAscii(),"ObjectReference"))return {};
    auto* stack=*static_cast<DragonStackView**>(argument);
    auto* native=stack?stack->Top:nullptr;
    auto* house=native?native->Previous:nullptr;
    auto* master=house?house->Previous:nullptr;
    auto* source=master?master->Previous:nullptr;
    if(!ExteriorFrame(house,"BYOHHouseScript","RemodelEntryRoom",1)||native->Parent!=house->Parent)return {};
    auto* game=GameVM::Get();auto* policy=game&&game->virtualMachine&&!game->inactive?
        game->virtualMachine->GetObjectHandlePolicy():nullptr;
    auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if(!policy||!dlc||!dlc->IsLoaded()||dlc->IsLite())return {};
    auto* q=static_cast<TESQuest*>(ExteriorObject(policy,&house->Self,questFormType));
    auto* marker=static_cast<TESObjectREFR*>(ExteriorObject(policy,&native->Self,61));
    const auto* part=ExteriorArg(house,0);
    if(!q||!marker||marker->IsTemporary()||marker->IsDeleted()||!part||
        part->type!=BSScript::Variable::kInteger||part->data.i<0)return {};
    const uint32_t plot=q->formID&0xFFFFFFu,ref=marker->formID&0xFFFFFFu;
    if(!HomeCityPurchase::PlotByQuest(plot)||dlc->GetFormId(plot)!=q->formID||
        !ref||dlc->GetFormId(ref)!=marker->formID)return {};
    uint32_t token=0;
    if(master)
    {
        if(!ExteriorFrame(master,"BYOHHouseBuildingScript","RemodelEntryRoom",2)||
            !ExteriorFrame(source,"BYOHBuildingRemodelEntryScript","OnContainerChanged",2)||
            house->Parent!=master->Parent||master->Parent!=source->Parent)return {};
        auto* m=static_cast<TESQuest*>(ExteriorObject(policy,&master->Self,questFormType));
        const auto* loc=ExteriorArg(master,0);
        const auto* id=ExteriorArg(master,1);
        auto* form=static_cast<TESForm*>(ExteriorObject(policy,&source->Self,32));
        const auto* old=ExteriorArg(source,1);
        if(!m||m->formID!=dlc->GetFormId(0x305D)||!loc||loc->type!=BSScript::Variable::kInteger||
            loc->data.i<0||loc->data.i>=3||HomeCityPurchase::Plots[loc->data.i].EstateQuest!=plot||
            !id||id->type!=BSScript::Variable::kInteger||id->data.i!=part->data.i||
            !form||!old||old->GetObject()||!PlayerCharacter::Get()||
            DragonFrameActor(ExteriorArg(source,0))!=PlayerCharacter::Get())return {};
        token=form->formID&0xFFFFFFu;
        if(!token||dlc->GetFormId(token)!=form->formID)return {};
    }
    // A direct lower replay is accepted only for an outstanding receipt.
    return RemodelObservation{plot,token,static_cast<uint32_t>(part->data.i),ref,ScriptedTravelEpoch()};
}
struct InteriorObservation
{
    uint32_t Plot{},Token{},Part{},Room{},Variant{},Index{},Marker{};
    uint64_t Epoch{};
    bool Completed{};
};
std::optional<InteriorObservation> ObserveInteriorNative(BSScript::NativeFunctionBase* function,void* argument)
{
    if(!argument||!World::Exists()||World::Get().IsLoadingSave()||
        !function->GetName().AsAscii()||!function->GetObjectTypeName().AsAscii())return {};
    const bool tail=!_stricmp(function->GetName().AsAscii(),"SetValue")&&
        !_stricmp(function->GetObjectTypeName().AsAscii(),"GlobalVariable");
    const bool enable=!_stricmp(function->GetName().AsAscii(),"EnableNoWait")&&
        !_stricmp(function->GetObjectTypeName().AsAscii(),"ObjectReference");
    if(!tail&&!enable)return {};
    auto* stack=*static_cast<DragonStackView**>(argument);
    auto* native=stack?stack->Top:nullptr;
    auto* lower=native?native->Previous:nullptr;
    auto* master=lower?lower->Previous:nullptr;
    auto* source=master?master->Previous:nullptr;
    if(!(tail?ExteriorFrame(lower,"BYOHHouseBuildingScript","UpdateLogCount",0):
        ExteriorFrame(lower,"BYOHHouseScript","BuildHouseInteriorPart",3))||
        !ExteriorFrame(master,"BYOHHouseBuildingScript","BuildHouseInteriorPart",4)||
        native->Parent!=lower->Parent||lower->Parent!=master->Parent)return {};
    auto* game=GameVM::Get();auto* policy=game&&game->virtualMachine&&!game->inactive?
        game->virtualMachine->GetObjectHandlePolicy():nullptr;
    auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if(!policy||!dlc||!dlc->IsLoaded()||dlc->IsLite())return {};
    auto* quest=static_cast<TESQuest*>(ExteriorObject(policy,&master->Self,questFormType));
    if(!quest||quest->formID!=dlc->GetFormId(0x305D))return {};
    auto integer=[](DragonFrameView* frame,uint32_t i,uint32_t max)->std::optional<uint32_t>{
        const auto* v=ExteriorArg(frame,i);
        if(!v||v->type!=BSScript::Variable::kInteger||v->data.i<0||uint32_t(v->data.i)>max)return {};
        return static_cast<uint32_t>(v->data.i);
    };
    const auto location=integer(master,0,2),part=integer(master,1,INT32_MAX),room=integer(master,3,12);
    if(!location||!part||!room||!*room)return {};
    InteriorObservation e{HomeCityPurchase::Plots[*location].EstateQuest,0,*part,*room,0,0,0,
        ScriptedTravelEpoch(),tail};
    const auto* formArg=ExteriorArg(master,2);
    if(!formArg)return {};
    if(formArg->GetObject())
    {
        if(!ExteriorFrame(source,"BYOHBuildingObjectInteriorScript","OnContainerChanged",2)||
            source->Parent!=master->Parent)return {};
        const auto* token=static_cast<TESForm*>(ExteriorObject(policy,formArg,32));
        const auto* old=ExteriorArg(source,1);
        if(!token||ExteriorObject(policy,&source->Self,32)!=token||!old||old->GetObject()||
            !PlayerCharacter::Get()||DragonFrameActor(ExteriorArg(source,0))!=PlayerCharacter::Get())return {};
        e.Token=token->formID&0xFFFFFFu;
        if(!e.Token||dlc->GetFormId(e.Token)!=token->formID)return {};
    }
    if(tail)
    {
        if(ExteriorObject(policy,&lower->Self,questFormType)!=quest)return {};
        return e;
    }
    auto* house=static_cast<TESQuest*>(ExteriorObject(policy,&lower->Self,questFormType));
    auto* marker=static_cast<TESObjectREFR*>(ExteriorObject(policy,&native->Self,61));
    const auto r=integer(lower,0,12),index=integer(lower,2,127);
    const auto* variant=ExteriorArg(lower,1);
    if(!house||house->formID!=dlc->GetFormId(e.Plot)||!marker||marker->IsTemporary()||
        marker->IsDeleted()||!marker->IsDisabled()||!r||*r!=e.Room||!index)return {};
    if(e.Room==1)
    {
        if(!variant||variant->type!=BSScript::Variable::kString||!variant->data.s)return {};
        if(!std::strcmp(variant->data.s,"A"))e.Variant=1;
        else if(!std::strcmp(variant->data.s,"B"))e.Variant=2;
        else return {};
    }
    e.Index=*index;e.Marker=marker->formID&0xFFFFFFu;
    if(!e.Marker||dlc->GetFormId(e.Marker)!=marker->formID)return {};
    return e;
}
// CommonLibSSE-NG Array.h: size 0x10, immutable VMAD element array at
// 0x20, Variable size 0x10. The retained property value owns the array.
// Only inspect the exact static ExteriorEnableList; no arbitrary array writes.
bool ResolveConstruction(HomeLumber::Exterior& e,ExteriorBinding& out,bool describe=false)
{
    if(!describe&&!HomeLumber::Valid(e))return false;
    if(describe&&(!(e.Structure||e.Remodel)||!HomeCityPurchase::PlotByQuest(e.Plot)||!e.Token||e.Token>0xFFFFFFu||
        e.PartId>INT32_MAX||e.Finish>12||e.Start>12))return false;
    auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* game=GameVM::Get();auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    if(!dlc||!dlc->IsLoaded()||dlc->IsLite()||!policy)return false;
    auto* quest=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(e.Plot)));
    auto* master=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(0x305D)));
    auto* form=TESForm::GetById(dlc->GetFormId(e.Token));
    if(!quest||quest->IsStopped()||!master||!form||static_cast<uint32_t>(form->formType)!=32)return false;
    auto* token=Cast<TESBoundObject>(form);
    const auto handle=HouseHandle(vm,quest);BoundScript house,recipe,trigger;
    if(!token||!handle||!vm->FindBoundObject(handle,"BYOHHouseScript",house.Value)||
        !house.Value||house.Value->GetHandle()!=handle)return false;
    const auto th=policy->GetHandleForObject(32,form);
    const auto* recipeScript=e.Remodel?"BYOHBuildingRemodelEntryScript":e.Structure?"BYOHBuildingObjectScript":
        e.Interior()?"BYOHBuildingObjectInteriorScript":"BYOHBuildingObjectExteriorScript";
    if(!th||!vm->FindBoundObject(th,recipeScript,recipe.Value)||
        !recipe.Value||recipe.Value->GetHandle()!=th||ScriptPropertyForm(vm,recipe,"myself",32)!=form||
        ScriptPropertyForm(vm,recipe,"BYOHHouseBuilding",questFormType)!=master)return false;
    uint64_t masterHandle{};uint32_t location{};
    bool interiorContext=false;
    TESBoundObject* otherToken=nullptr;
    TESObjectREFR* toggleMarker=nullptr;
    if(e.Structure||e.Interior())
    {
        BoundScript building;
        masterHandle=HouseHandle(vm,master);
        if(!masterHandle||!vm->FindBoundObject(masterHandle,"BYOHHouseBuildingScript",building.Value)||
            !building.Value||building.Value->GetHandle()!=masterHandle||
            (e.Structure?!StructureRecipe(vm,recipe,e,describe):!ExactInt(vm,recipe,"ID",e.PartId)))return false;
        while(location<HomeCityPurchase::Plots.size()&&HomeCityPurchase::Plots[location].EstateQuest!=e.Plot)++location;
        if(location>=HomeCityPurchase::Plots.size()||
            ConstructionArrayEntry(vm,building,"HouseQuests",location,questFormType)!=quest)return false;
        auto* list=static_cast<BGSListForm*>(e.Interior()?
            ConstructionArrayEntry(vm,building,"RoomMasterLists",e.RoomListIndex(),0x5B):
            ScriptPropertyForm(vm,building,"BuildingMasterList",0x5B));
        if(e.Interior())
        {
            interiorContext=ExactInt(vm,building,"activeHouseLocation",location)&&ExactInt(vm,building,"activeRoomID",e.Room);
            if(interiorContext&&e.Room==1)
            {
                BSScript::Variable variant;
                interiorContext=vm->GetPropertyValue(building.Value,"activeVariantID",variant)&&
                    variant.type==BSScript::Variable::kString&&variant.data.s&&
                    !std::strcmp(variant.data.s,e.Variant==1?"A":"B");
            }
        }
        if(!list||list->iScriptAddedFormCount||!list->ArrayOfForms.data||
            !list->ArrayOfForms.length||list->ArrayOfForms.length>1024)return false;
        uint32_t index=0;
        while(index<list->ArrayOfForms.length&&list->ArrayOfForms[index]!=form)++index;
        if(index==list->ArrayOfForms.length||(!describe&&e.Index!=index))return false;
        if(describe)e.Index=index;
        if(e.Structure&&!e.LayoutSequence&&
            (e.ToggleSequence||!EmptyProperty(vm,recipe,"RemoveItem")||!EmptyProperty(vm,recipe,"RemoveItem2")))
            if(!ResolveToggle(vm,house,recipe,list,master,form,e,describe,otherToken,toggleMarker))return false;
        if(e.LayoutSequence)
        {
            // The master replaces the selected plan, not the original
            // crafted form. Read its paired token from the actual lists.
            auto* choices=static_cast<BGSListForm*>(ScriptPropertyForm(vm,building,"BYOHHouseBuildingAdditionLayoutList",0x5B));
            auto* tokens=static_cast<BGSListForm*>(ScriptPropertyForm(vm,building,"BYOHHouseBuildingAdditionLayoutTOKENList",0x5B));
            if(!choices||!tokens||choices->iScriptAddedFormCount||tokens->iScriptAddedFormCount||
                !choices->ArrayOfForms.data||!tokens->ArrayOfForms.data||
                !choices->ArrayOfForms.length||choices->ArrayOfForms.length>128||
                choices->ArrayOfForms.length!=tokens->ArrayOfForms.length)return false;
            uint32_t i=0;
            while(i<choices->ArrayOfForms.length&&choices->ArrayOfForms[i]!=form)++i;
            if(i==choices->ArrayOfForms.length)return false;
            auto* selected=tokens->ArrayOfForms[i];
            if(!selected||selected==form||static_cast<uint32_t>(selected->formType)!=32||
                dlc->GetFormId(selected->formID&0xFFFFFFu)!=selected->formID)return false;
            // Any extra source-event removal must already be included in
            // the master's own list cleanup; otherwise don't claim replay.
            for(const auto* property:{"RemoveItem","RemoveItem2"})
            {
                if(EmptyProperty(vm,recipe,property))continue;
                auto* removed=ScriptPropertyForm(vm,recipe,property,32);
                if(!removed)return false;
                bool found=false;
                for(uint32_t j=0;j<choices->ArrayOfForms.length;++j)
                    if(choices->ArrayOfForms[j]==removed||tokens->ArrayOfForms[j]==removed){found=true;break;}
                if(!found)return false;
            }
            BSScript::Variable min,max;
            if(!vm->GetPropertyValue(house.Value,"AdditionLayoutIndexMin",min)||
                !vm->GetPropertyValue(house.Value,"AdditionLayoutIndexMax",max)||
                min.type!=BSScript::Variable::kInteger||max.type!=BSScript::Variable::kInteger||
                min.data.i<0||max.data.i<min.data.i||e.Index<uint32_t(min.data.i)||e.Index>uint32_t(max.data.i))return false;
            token=Cast<TESBoundObject>(selected);
            if(!token)return false;
        }
    }
    bool remodeled=false;
    if(e.Remodel)
    {
        BSScript::Variable last,done;
        if(!ExactInt(vm,recipe,"ID",e.PartId)||
            !vm->GetPropertyValue(house.Value,"Room1MaxIndex",last)||last.type!=BSScript::Variable::kInteger||
            last.data.i<0||last.data.i>=128||
            !vm->GetPropertyValue(house.Value,"bRoom1Remodeled",done)||done.type!=BSScript::Variable::kBoolean)return false;
        const auto index=static_cast<uint32_t>(last.data.i);
        if(!describe&&e.Index!=index)return false;
        if(describe)e.Index=index;
        remodeled=done.data.b;
    }
    const auto roomProperty=e.RoomEnableProperty();
    auto* marker=toggleMarker?toggleMarker:static_cast<TESObjectREFR*>(ConstructionArrayEntry(vm,house,
        (e.Structure||e.Remodel)?"EnableList":e.Interior()?roomProperty.c_str():"ExteriorEnableList",e.Index,61));
    if(describe)
    {
        if(!marker||marker->IsTemporary()||marker->IsDeleted())return false;
        const auto actual=marker->formID&0xFFFFFFu;
        // The remodel observation must be the final native disable, not
        // an arbitrary earlier operation in the same original script.
        if(e.Remodel&&e.Marker!=actual)return false;
        e.Marker=actual;
        if(!HomeLumber::Valid(e))return false;
    }
    if(e.Interior())
    {
        auto* holding=static_cast<TESObjectREFR*>(ConstructionArrayEntry(vm,house,"RoomHoldingChests",e.RoomListIndex(),61));
        if(!marker||marker->formID!=dlc->GetFormId(e.Marker)||marker->IsDeleted()||!holding||holding->IsDeleted())return false;
        // The real room holding chest is authoritative when the native
        // crafting trigger is inactive. The player's token is relevant
        // only for the actual active plot/room/variant.
        out={vm,handle,marker,holding,token,interiorContext,quest,masterHandle,location};return true;
    }
    auto* holding=static_cast<TESObjectREFR*>(ScriptPropertyForm(vm,house,"HouseHoldingChest",61));
    const auto gh=ScriptPropertyHandle(vm,house,"HouseCraftingTrigger");
    if(!marker||marker->formID!=dlc->GetFormId(e.Marker)||marker->IsDeleted()||!holding||holding->IsDeleted()||
        !gh||!vm->FindBoundObject(gh,"BYOHHouseCraftingTriggerScript",trigger.Value)||
        !trigger.Value||trigger.Value->GetHandle()!=gh)return false;
    BSScript::Variable active;active.type=BSScript::Variable::kEmpty;active.data.pObj=nullptr;
    if(!vm->GetPropertyValue(trigger.Value,"bPlayerInTrigger",active)||active.type!=BSScript::Variable::kBoolean)return false;
    out={vm,handle,marker,holding,token,active.data.b,quest,masterHandle,location,remodeled,otherToken};return true;
}
bool ResolveExterior(const HomeLumber::Exterior& e,ExteriorBinding& out)
{auto copy=e;return ResolveConstruction(copy,out);}
// The native layout master removes selection tokens from PlayerRef even
// when the target plot's trigger is inactive. Don't disturb a different
// plot's active native crafting context.
bool LayoutReplayAvailable(const HomeLumber::Exterior& e,const ExteriorBinding& b)
{
    auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if(!dlc||!b.Vm)return false;
    for(const auto& plot:HomeCityPurchase::Plots)
    {
        if(plot.EstateQuest==e.Plot)continue;
        auto* quest=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(plot.EstateQuest)));
        if(!quest)return false;
        if(quest->IsStopped())continue;
        const auto h=HouseHandle(b.Vm,quest);BoundScript house,trigger;
        if(!h||!b.Vm->FindBoundObject(h,"BYOHHouseScript",house.Value)||
            !house.Value||house.Value->GetHandle()!=h)return false;
        const auto gh=ScriptPropertyHandle(b.Vm,house,"HouseCraftingTrigger");
        if(!gh||!b.Vm->FindBoundObject(gh,"BYOHHouseCraftingTriggerScript",trigger.Value)||
            !trigger.Value||trigger.Value->GetHandle()!=gh)return false;
        BSScript::Variable active;
        if(!b.Vm->GetPropertyValue(trigger.Value,"bPlayerInTrigger",active)||
            active.type!=BSScript::Variable::kBoolean||active.data.b)return false;
    }
    return true;
}
bool StructureStages(const HomeLumber::Exterior& e,const ExteriorBinding& b)
{
    return b.Quest&&b.Quest->IsStageReached(120)&&(!e.Start||b.Quest->IsStageReached(130))&&
        (!e.Finish||b.Quest->IsStageReached(static_cast<uint16_t>(1000+10*e.Finish)));
}
struct StructureArguments final:BSScript::IFunctionArguments
{
    int32_t Location,Part,Finish,Start;
    bool Layout;
    StructureArguments(uint32_t location,const HomeLumber::Exterior& e):
        Location(static_cast<int32_t>(location)),Part(static_cast<int32_t>(e.PartId)),
        Finish(static_cast<int32_t>(e.Finish)),Start(static_cast<int32_t>(e.Start)),Layout(bool(e.LayoutSequence)){}
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out)const noexcept override
    {
        out.SetSize(6);if(!out.vars||out.size!=6||out.capacity<6)return false;
        out.vars[0].Set(Location);out.vars[1].Set(Part);
        // Original GetFormListIndex has an explicit ID lookup when form=None.
        out.vars[2].Clear();out.vars[3].Set(Finish);out.vars[4].Set(Start);out.vars[5].Set(Layout);
        return true;
    }
};
struct InteriorArguments final:BSScript::IFunctionArguments
{
    int32_t Location,Part,Room;
    InteriorArguments(uint32_t location,const HomeLumber::Exterior& e):
        Location(static_cast<int32_t>(location)),Part(static_cast<int32_t>(e.PartId)),Room(static_cast<int32_t>(e.Room)){}
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out)const noexcept override
    {
        out.SetSize(4);if(!out.vars||out.size!=4||out.capacity<4)return false;
        out.vars[0].Set(Location);out.vars[1].Set(Part);out.vars[2].Clear();out.vars[3].Set(Room);
        return true;
    }
};
// Only the native room-1 A/B master call reads ambient activeVariantID.
// Preserve and restore that property around a single admitted replay.
struct InteriorContext
{
    uint64_t Epoch{},Handle{};
    std::string Id,Previous,Expected;
};
InteriorContext interiorContext;
bool RestoreInteriorContext(const HomeLumber::Exterior& e)
{
    if(interiorContext.Id.empty())return true;
    if(interiorContext.Epoch!=ScriptedTravelEpoch()){interiorContext={};return true;}
    if(interiorContext.Id!=e.Id())return false;
    auto* game=GameVM::Get();auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    BoundScript building;
    if(!vm||!vm->FindBoundObject(interiorContext.Handle,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=interiorContext.Handle)return false;
    BSScript::Variable current;
    if(!vm->GetPropertyValue(building.Value,"activeVariantID",current)||
        current.type!=BSScript::Variable::kString)return false;
    if(std::string_view(current.data.s?current.data.s:"")==interiorContext.Expected)
    {
        BSScript::Variable previous;previous.Set(interiorContext.Previous.c_str());
        if(!vm->SetPropertyValue(building.Value,"activeVariantID",previous))return false;
    }
    interiorContext={};return true;
}
bool PrepareInteriorContext(const HomeLumber::Exterior& e,const ExteriorBinding& b)
{
    if(!RestoreInteriorContext(e))return false;
    if(e.Room!=1)return true;
    BoundScript building;
    if(!b.Vm->FindBoundObject(b.MasterHandle,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=b.MasterHandle)return false;
    BSScript::Variable current;
    if(!b.Vm->GetPropertyValue(building.Value,"activeVariantID",current)||
        current.type!=BSScript::Variable::kString)return false;
    const auto* expected=e.Variant==1?"A":"B";
    if(std::string_view(current.data.s?current.data.s:"")==expected)return true;
    InteriorContext saved{ScriptedTravelEpoch(),b.MasterHandle,e.Id(),current.data.s?current.data.s:"",expected};
    BSScript::Variable variant;variant.Set(expected);
    if(!b.Vm->SetPropertyValue(building.Value,"activeVariantID",variant))return false;
    interiorContext=std::move(saved);return true;
}
struct ExteriorArguments final:BSScript::IFunctionArguments
{
    int32_t Index;
    explicit ExteriorArguments(uint32_t index):Index(static_cast<int32_t>(index)){}
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out)const noexcept override
    {
        out.SetSize(1);if(!out.vars||out.size!=1||out.capacity<1)return false;
        out.vars[0].Set(Index);return true;
    }
};
}
namespace
{
std::optional<uint32_t> ReadStewardRevision(StewardMasterBinding& b)
{
    BSScript::Variable value;
    if(!b.Vm->GetPropertyValue(b.Script.Value,"STMCoopStewardRevision",value)||
        value.type!=BSScript::Variable::kInteger||value.data.i<0)return {};
    return static_cast<uint32_t>(value.data.i);
}
struct StewardArguments final:BSScript::IFunctionArguments
{
    int32_t Plot,Sequence,Rooms;
    float Days;
    StewardArguments(uint32_t plot,const HomeStewardArrival::Step& step):
        Plot(static_cast<int32_t>(plot)),Sequence(static_cast<int32_t>(step.Sequence)),
        Rooms(static_cast<int32_t>(step.Rooms)),Days(step.Days()){}
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out)const noexcept override
    {
        out.SetSize(4);if(!out.vars||out.size!=4||out.capacity<4)return false;
        out.vars[0].Set(Plot);out.vars[1].Set(Days);out.vars[2].Set(Sequence);out.vars[3].Set(Rooms);return true;
    }
};
}
std::optional<uint32_t> CityHomeClient::StewardRevision() noexcept
{
    try{StewardMasterBinding b;return StewardMaster(b)?ReadStewardRevision(b):std::nullopt;}
    catch(...){return {};}
}
CityHomeClient::TifDispatch CityHomeClient::DispatchSteward(const HomeStewardArrival::Step& step) noexcept
{
    try
    {
        if(!step.Valid())return TifDispatch::Unavailable;
        StewardMasterBinding master;if(!StewardMaster(master))return TifDispatch::Unavailable;
        const auto cursor=ReadStewardRevision(master);
        if(!cursor||*cursor+1!=step.Sequence)return TifDispatch::Unavailable;
        uint32_t location=0;
        while(location<HomeCityPurchase::Plots.size()&&HomeCityPurchase::Plots[location].EstateQuest!=step.Plot)++location;
        if(location>=HomeCityPurchase::Plots.size())return TifDispatch::Unavailable;
        const auto& plot=HomeCityPurchase::Plots[location];auto* q=PlotQuest(plot);BoundScript house;
        if(!q||ConstructionArrayEntry(master.Vm,master.Script,"HouseQuests",location,questFormType)!=q||
            !PlotBound(plot,master.Vm,q,house))return TifDispatch::Unavailable;
        auto native=step;
        BSScript::Variable remodeled;
        if(!master.Vm->GetPropertyValue(house.Value,"bRoom1Remodeled",remodeled)||remodeled.type!=BSScript::Variable::kBoolean)
            return TifDispatch::Unavailable;
        if(remodeled.data.b)native.Rooms&=~1u;
        auto* flags=static_cast<BGSListForm*>(ScriptPropertyForm(master.Vm,house,"RoomDoneFlags",0x5B));
        // Let existing purchase recovery set the original room flags first.
        for(uint32_t r=0;r<HomeCityPurchase::StewardRoomCount;++r)if(native.Rooms&(1u<<r))
        {
            const auto* flag=StewardGlobal(flags,r);
            if(!flag||(flag->f!=2.f&&flag->f!=3.f))return TifDispatch::Unavailable;
        }
        const auto handle=HouseHandle(master.Vm,master.Quest);
        auto* storage=Memory::Allocate(sizeof(StewardArguments));
        if(!handle||!storage){if(storage)Memory::Free(storage);return TifDispatch::Unavailable;}
        BSFixedString scope("BYOHHouseBuildingScript"),method("STMCoopEnableRoomFurniture");void* callback=nullptr;
        return master.Vm->DispatchMethodCall2(handle,scope,method,::new(storage) StewardArguments(location,native),callback)?
            TifDispatch::Dispatched:TifDispatch::Rejected;
    }
    catch(...){return TifDispatch::Rejected;}
}
namespace
{
// SKSE PapyrusVM.h IForEachScriptObjectFunctor: destructor then Visit
// (two opaque pointers, false stops enumeration). No script layout read.
struct StorageScriptProbe
{
    virtual ~StorageScriptProbe()=default;
    virtual bool Visit(void*,void*){Found=true;return false;}
    bool Found{};
};
bool UnscriptedStorage(BSScript::IVirtualMachine* vm,TESForm* form,uint32_t type)
{
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    const auto handle=policy&&form?policy->GetHandleForObject(type,form):0;
    if(!handle||!policy->HandleIsType(type,handle)||!policy->IsHandleObjectAvailable(handle)||
        policy->GetObjectForHandle(type,handle)!=form)return false;
    StorageScriptProbe probe;vm->ForEachBoundObject(handle,&probe);return !probe.Found;
}
bool NotStorageProperty(BSScript::IVirtualMachine* vm,BoundScript& house,const char* name,
                        const TESForm* target,uint32_t type,bool optional=false)
{
    BSScript::Variable value;
    if(!vm->GetPropertyValue(house.Value,name,value))return optional;
    auto* object=value.GetObject();
    if(!object)return true; // None
    const auto* ref=ExteriorObject(vm->GetObjectHandlePolicy(),&value,type);
    return ref&&ref!=target;
}
bool NotStorageArray(BSScript::IVirtualMachine* vm,BoundScript& house,const char* name,const TESObjectREFR* target)
{
    BSScript::Variable list;
    if(!vm->GetPropertyValue(house.Value,name,list)||list.type<=BSScript::Variable::kMax||!(list.type&1)||!list.data.pObj)return false;
    const auto* bytes=reinterpret_cast<const uint8_t*>(list.data.pObj);
    uint32_t size{};std::memcpy(&size,bytes+0x10,sizeof(size));
    if(!size||size>1024)return false;
    const auto* entries=reinterpret_cast<const BSScript::Variable*>(bytes+0x20);
    for(uint32_t i=0;i<size;++i)
    {
        if(!entries[i].GetObject())continue;
        const auto* ref=ExteriorObject(vm->GetObjectHandlePolicy(),entries+i,61);
        if(!ref||ref==target)return false;
    }
    return true;
}
}
bool CityHomeClient::EstateStorageCandidate(uint32_t plotId,TESObjectREFR* object) noexcept
{
    try
    {
        if(!object||!object->baseForm||object->baseForm->formType!=FormType::Container||
            object->IsDisabled()||object->IsDeleted()||object->IsTemporary()||!object->GetNiNode())return false;
        const auto* plot=HomeCityPurchase::PlotByQuest(plotId);
        auto* game=GameVM::Get();auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
        auto* quest=plot?PlotQuest(*plot):nullptr;BoundScript house;
        if(!plot||!vm||!PlotBound(*plot,vm,quest,house))return false;
        BSScript::Variable owns;
        if(!vm->GetPropertyValue(house.Value,"bOwnProperty",owns)||owns.type!=BSScript::Variable::kBoolean||!owns.data.b)return false;
        // These are actual BYOHHouseScript properties, not a catalog of
        // individual refs. Preserve native construction and remodel transfers.
        for(const auto* name:{"HouseHoldingChest","HoldingChestRoom1","StewardChest","ChildChestRoom2","ChildChestRoom2Replacement"})
            if(!NotStorageProperty(vm,house,name,object,61))return false;
        if(!NotStorageArray(vm,house,"RoomHoldingChests",object)||
            !NotStorageArray(vm,house,"Room01RemodelDisableList",object)||
            !NotStorageArray(vm,house,"Room01RemodelEnableList",object))return false;
        // USSEP adds EntrywayChest and EndTable to MoveEntryRoomFurniture.
        if(!NotStorageProperty(vm,house,"EntrywayChest",object,61,true)||
            !NotStorageProperty(vm,house,"EndTable",object->baseForm,28,true))return false;
        return UnscriptedStorage(vm,object,61)&&UnscriptedStorage(vm,object->baseForm,28);
    }
    catch(...){return false;}
}
std::optional<uint32_t> CityHomeClient::StewardLocation() noexcept
{
    try
    {
        auto* player=PlayerCharacter::Get();
        auto* cell=player?player->GetParentCellEx():nullptr;
        if(!cell||!cell->IsAttached()||cell->IsTemporary())return {};
        StewardMasterBinding master;
        const auto* current=stewardCurrentLocation.load(std::memory_order_acquire);
        const auto* child=stewardLocationChild.load(std::memory_order_acquire);
        if(!current||!child||!StewardMaster(master))return {};
        const auto* location=stewardCurrentLocationLong.load(std::memory_order_acquire)?
            reinterpret_cast<TESForm*(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,TESObjectREFR*)>(const_cast<void*>(current))(master.Vm,0,player):
            reinterpret_cast<TESForm*(__fastcall*)(TESObjectREFR*)>(const_cast<void*>(current))(player);
        if(player->GetParentCellEx()!=cell||!cell->IsAttached())return {};
        uint32_t found=0;
        for(uint32_t i=0;i<HomeCityPurchase::Plots.size();++i)
        {
            const auto& plot=HomeCityPurchase::Plots[i];
            if(ConstructionArrayEntry(master.Vm,master.Script,"HouseQuests",i,questFormType)!=PlotQuest(plot))return {};
            auto* root=static_cast<TESForm*>(ConstructionArrayEntry(master.Vm,master.Script,"HouseLocations",i,0x68));
            if(!root||static_cast<uint32_t>(root->formType)!=0x68)return {};
            if(!location)continue;
            if(static_cast<uint32_t>(location->formType)!=0x68)return {};
            const bool inside=location==root||(stewardLocationChildLong.load(std::memory_order_acquire)?
                reinterpret_cast<bool(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,TESForm*,const TESForm*)>(const_cast<void*>(child))(master.Vm,0,root,location):
                reinterpret_cast<bool(__fastcall*)(TESForm*,const TESForm*)>(const_cast<void*>(child))(root,location));
            if(inside){if(found)return {};found=plot.EstateQuest;}
        }
        // Already verified original interior identities also cover basement
        // cells. Conflicting evidence is unknown, never an exit.
        auto* mods=ModManager::Get();
        auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
        if(!dlc||!dlc->IsLoaded()||dlc->IsLite())return {};
        const auto local=cell->formID&0xFFFFFFu;
        const auto interior=dlc->GetFormId(local)==cell->formID?HomeCityPurchase::PlotByInteriorCell(local):0;
        if(interior){if(found&&found!=interior)return {};return interior;}
        if(!location&&!cell->worldspace)return {};
        return found;
    }
    catch (...) {return {};}
}
uint32_t CityHomeClient::StewardOperation(uint32_t target,uint32_t room) noexcept
{
    try
    {
        StewardMasterBinding b;
        if(!stewardSetValue.load(std::memory_order_acquire)||!StewardMaster(b))return 0;
        const auto* actor=Cast<Actor>(TESForm::GetById(target));
        const auto* order=StewardForActor(b,actor,room);
        return order?order->Cell:0;
    }
    catch (...) {return 0;}
}
uint32_t CityHomeClient::StewardPrice(uint32_t operation) noexcept
{
    try
    {
        const auto* order=HomeCityPurchase::Find(operation);
        StewardRoomBinding b;
        if(!order||!stewardSetValue.load(std::memory_order_acquire)||!ResolveStewardRoom(*order,b))return 0;
        return static_cast<uint32_t>(b.Cost->f);
    }
    catch (...) {return 0;}
}
bool Workbench::FinishInteriorContext(const HomeLumber::Exterior& e) noexcept
{
    try {return RestoreInteriorContext(e);}
    catch (...) {return false;}
}
bool Workbench::DescribeTrophy(HomeLumber::Exterior& e) noexcept
{
    try {TrophyBinding b;return ResolveTrophy(e,b,true);}
    catch (...) {return false;}
}
bool Workbench::DescribeRemodel(HomeLumber::Exterior& e) noexcept
{
    try {ExteriorBinding b;return e.Remodel&&ResolveConstruction(e,b,true);}
    catch (...) {return false;}
}
bool Workbench::DescribeStructure(HomeLumber::Exterior& e) noexcept
{
    try {ExteriorBinding b;return ResolveConstruction(e,b,true);}
    catch (...) {return false;}
}
Workbench::ExteriorState Workbench::ReadExterior(const HomeLumber::Exterior& e) noexcept
{
    try
    {
        if(e.Trophy)return ReadTrophy(e);
        ExteriorBinding b;auto* player=PlayerCharacter::Get();
        if(!player||!ResolveExterior(e,b))return ExteriorState::Unknown;
        const auto count=b.InTrigger?player->GetItemCountInInventory(b.Token):b.Holding->GetItemCountInInventory(b.Token);
        if(e.ToggleSequence)
        {
            if(!b.OtherToken)return ExteriorState::Unknown;
            const auto selected=b.Holding->GetItemCountInInventory(b.Token)+
                (b.InTrigger?player->GetItemCountInInventory(b.Token):0);
            const auto other=b.Holding->GetItemCountInInventory(b.OtherToken)+
                (b.InTrigger?player->GetItemCountInInventory(b.OtherToken):0);
            if(selected>1||other>1)return ExteriorState::Unknown;
            if(b.Marker->IsDisabled()!=e.Disabled||!StructureStages(e,b))return ExteriorState::Missing;
            return selected==1&&other==0?ExteriorState::Complete:ExteriorState::NeedsToken;
        }
        if(e.LayoutSequence)
        {
            // Layout tokens are created/removed by BuildHousePart itself.
            // Never fabricate a recipe token or re-enable an old plan.
            if(count>1)return ExteriorState::Unknown;
            if(count==1)return StructureStages(e,b)?ExteriorState::Complete:ExteriorState::Unknown;
            return ExteriorState::Missing;
        }
        if(e.Remodel)
        {
            if(!b.Remodeled)return count>0?ExteriorState::Unknown:ExteriorState::Missing;
            if(!b.Marker->IsDisabled())return ExteriorState::Unknown;
            return count>0?ExteriorState::Complete:ExteriorState::NeedsToken;
        }
        if(e.Interior())
        {
            const bool token=count>0||b.Holding->GetItemCountInInventory(b.Token)>0;
            if(b.Marker->IsDisabled())return token?ExteriorState::Unknown:ExteriorState::Missing;
            return token?ExteriorState::Complete:ExteriorState::NeedsToken;
        }
        if(e.Structure)
        {
            // A later original build can disable an earlier piece. The
            // original recipe token and required native stages persist.
            if(count>0)return StructureStages(e,b)?ExteriorState::Complete:ExteriorState::Unknown;
            if(!b.Marker->IsDisabled())return StructureStages(e,b)?ExteriorState::NeedsToken:ExteriorState::Unknown;
            // Do not increment a room completion counter twice.
            if(e.Finish&&b.Quest->IsStageReached(static_cast<uint16_t>(1000+10*e.Finish)))return ExteriorState::Unknown;
            return ExteriorState::Missing;
        }
        if(b.Marker->IsDisabled())return ExteriorState::Missing;
        return count>0?ExteriorState::Complete:ExteriorState::NeedsToken;
    }
    catch (...) {return ExteriorState::Unknown;}
}
bool Workbench::DispatchExterior(const HomeLumber::Exterior& e) noexcept
{
    try
    {
        if(e.Trophy)
        {
            auto copy=e;TrophyBinding b;
            if(ReadTrophy(e)!=ExteriorState::Missing||!ResolveTrophy(copy,b))return false;
            auto* storage=Memory::Allocate(sizeof(ExteriorArguments));if(!storage)return false;
            BoundScript building;std::array<BSScript::Variable,3> previous;
            if(!SetTrophyContext(b,building,previous)){Memory::Free(storage);return false;}
            BSFixedString scope("BYOHHouseBuildingScript"),method("BuildTrophy");void* callback=nullptr;
            const bool accepted=b.Vm->DispatchMethodCall2(b.Handle,scope,method,::new(storage) ExteriorArguments(e.PartId),callback);
            if(!accepted)
                for(size_t i=0;i<3;++i)b.Vm->SetPropertyValue(building.Value,TrophyProperties[i],previous[i]);
            // Accepted native replay keeps the latest context, just as
            // SetTrophyBase normally does until the next activation.
            return accepted;
        }
        ExteriorBinding b;
        if(!ResolveExterior(e,b))return false;
        if(e.Remodel)
        {
            if(ReadExterior(e)!=ExteriorState::Missing)return false;
            auto* storage=Memory::Allocate(sizeof(ExteriorArguments));if(!storage)return false;
            BSFixedString scope("BYOHHouseScript"),method("RemodelEntryRoom");void* callback=nullptr;
            return b.Vm->DispatchMethodCall2(b.Handle,scope,method,::new(storage) ExteriorArguments(e.PartId),callback);
        }
        if(!e.LayoutSequence&&!e.ToggleSequence&&!b.Marker->IsDisabled())return false;
        if(e.Interior())
        {
            if(ReadExterior(e)!=ExteriorState::Missing||!PrepareInteriorContext(e,b))return false;
            auto* storage=Memory::Allocate(sizeof(InteriorArguments));
            if(!storage){RestoreInteriorContext(e);return false;}
            BSFixedString scope("BYOHHouseBuildingScript"),method("BuildHouseInteriorPart");void* callback=nullptr;
            const bool accepted=b.Vm->DispatchMethodCall2(b.MasterHandle,scope,method,::new(storage) InteriorArguments(b.Location,e),callback);
            if(!accepted)RestoreInteriorContext(e);
            return accepted;
        }
        if(e.Structure)
        {
            if(ReadExterior(e)!=ExteriorState::Missing||
                ((e.LayoutSequence||e.ToggleSequence)&&!LayoutReplayAvailable(e,b)))return false;
            auto* storage=Memory::Allocate(sizeof(StructureArguments));if(!storage)return false;
            BSFixedString scope("BYOHHouseBuildingScript"),method("BuildHousePart");void* callback=nullptr;
            return b.Vm->DispatchMethodCall2(b.MasterHandle,scope,method,::new(storage) StructureArguments(b.Location,e),callback);
        }
        auto* storage=Memory::Allocate(sizeof(ExteriorArguments));if(!storage)return false;
        BSFixedString scope("BYOHHouseScript"),method("BuildHouseExteriorPart");void* callback=nullptr;
        return b.Vm->DispatchMethodCall2(b.Handle,scope,method,::new(storage) ExteriorArguments(e.Index),callback);
    }
    catch (...) {return false;}
}
bool Workbench::RestoreExteriorToken(const HomeLumber::Exterior& e) noexcept
{
    try
    {
        ExteriorBinding b;auto* player=PlayerCharacter::Get();
        if(e.Trophy)return false; // native base is destroyed; no recipe token persists
        if(e.LayoutSequence)return false; // original master creates the selection token
        if(e.ToggleSequence)
        {
            if(!player||!ResolveExterior(e,b)||!b.OtherToken||
                b.Marker->IsDisabled()!=e.Disabled||!StructureStages(e,b)||
                !LayoutReplayAvailable(e,b))return false;
            if(ReadExterior(e)==ExteriorState::Complete)return true;
            if(ReadExterior(e)!=ExteriorState::NeedsToken)return false;
            // The original source event removes only its opposite recipe
            // token. Replay master handles the physical change; finish
            // this same token transition in this plot's native storage.
            ScopedInventoryOverride suppress;
            if(b.Holding->GetItemCountInInventory(b.OtherToken)==1)
                b.Holding->RemoveItem(b.OtherToken,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
            if(b.InTrigger&&player->GetItemCountInInventory(b.OtherToken)==1)
                player->RemoveItem(b.OtherToken,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
            if(b.Holding->GetItemCountInInventory(b.Token)==0&&
                (!b.InTrigger||player->GetItemCountInInventory(b.Token)==0))
                b.Holding->AddObjectToContainer(b.Token,nullptr,1,nullptr);
            if(b.InTrigger&&b.Holding->GetItemCountInInventory(b.Token)==1&&
                player->GetItemCountInInventory(b.Token)==0)
                b.Holding->RemoveItem(b.Token,1,ITEM_REMOVE_REASON::kRemove,nullptr,player);
            return ReadExterior(e)==ExteriorState::Complete;
        }
        if(!player||!ResolveExterior(e,b)||
            (e.Remodel?(!b.Remodeled||!b.Marker->IsDisabled()):b.Marker->IsDisabled())||
            (e.Structure&&!StructureStages(e,b)))return false;
        // The native recipe is hidden by the original token. Insert it into
        // this plot's own holding chest first: its OnContainerChanged then
        // cannot initiate construction. A transfer to the player has a
        // non-None old container, also not a fresh craft.
        ScopedInventoryOverride suppress;
        if(b.InTrigger&&player->GetItemCountInInventory(b.Token)>0)return true;
        if(b.Holding->GetItemCountInInventory(b.Token)==0)
            b.Holding->AddObjectToContainer(b.Token,nullptr,1,nullptr);
        if(b.Holding->GetItemCountInInventory(b.Token)!=1)return false;
        // On the next native workbench activation StartCrafting moves
        // this room's tokens from its own chest; never fake a fresh craft.
        if(e.Interior())return ReadExterior(e)==ExteriorState::Complete;
        if(b.InTrigger)
            b.Holding->RemoveItem(b.Token,1,ITEM_REMOVE_REASON::kRemove,nullptr,player);
        return ReadExterior(e)==ExteriorState::Complete;
    }
    catch (...) {return false;}
}

BSScript::CallResult TP_MAKE_THISCALL(HookDragonNativeCall, BSScript::NativeFunctionBase,
    void* stackArgument, void* logger, BSScript::IVirtualMachine* vm, bool flag)
{
    uint32_t dragon{};
    float before{};
    BSScript::Variable* reward{};
    bool tracked=false,suppress=false;
    if (CampaignRewardPolicy::SupplementDragonSouls&&
        apThis==modActorValueNative.load(std::memory_order_acquire)&&World::Exists()&&
        !World::Get().IsLoadingSave())
    {
        dragon=NativeDragonSource(stackArgument,reward);
        if (dragon)
        {
            tracked=BeginNativeDragonAward(dragon,suppress);
            before=PlayerCharacter::Get()->GetActorValue(ActorValueInfo::kDragonSouls);
            // Only the copied float argument of the exact native award.
            if (suppress&&reward) reward->data.f=0.f;
        }
    }
    // Bind AddItem to the actual quest handle and completion fragment,
    // not merely a QF script name or the quest's maximum stage.
    struct RestoreScope
    {
        uint32_t Quest;uint16_t Stage;uint32_t Instance,RemovalQuest;
        ~RestoreScope(){nativeUniqueRewardQuest=Quest;nativeUniqueRewardStage=Stage;nativeUniqueRewardInstance=Instance;nativeQuestRemovalQuest=RemovalQuest;}
    } restore{nativeUniqueRewardQuest,nativeUniqueRewardStage,nativeUniqueRewardInstance,nativeQuestRemovalQuest};
    nativeUniqueRewardQuest=0;nativeUniqueRewardStage=0;nativeUniqueRewardInstance=0;nativeQuestRemovalQuest=0;
    const bool removing=apThis==removeItemNative.load(std::memory_order_acquire);
    struct CityScope
    {
        uint32_t Previous;
        ~CityScope(){cityChargeContext=Previous;}
    } cityScope{cityChargeContext};
    cityChargeContext=0;
    if(removing)
        try {cityChargeContext=CityCharge(stackArgument);} catch (...) {}
    if ((removing||apThis==addItemNative.load(std::memory_order_acquire))&&stackArgument)
    {
        auto* stack=*static_cast<DragonStackView**>(stackArgument);
        auto* frame=stack?stack->Top:nullptr;
        auto* caller=frame?frame->Previous:nullptr;
        if (frame&&frame->Parent&&caller&&caller->Parent&&caller->Function)
        {
            auto* gameVM=GameVM::Get();
            auto* policy=gameVM&&gameVM->virtualMachine?gameVM->virtualMachine->GetObjectHandlePolicy():nullptr;
            auto* object=caller->Self.GetObject();
            const auto handle=object?object->GetHandle():0;
            constexpr auto questType=static_cast<uint32_t>(FormType::QuestItem); // QUST (77)
            if (policy&&handle&&policy->HandleIsType(questType,handle)&&policy->IsHandleObjectAvailable(handle))
            {
                const auto* quest=static_cast<const TESQuest*>(policy->GetObjectForHandle(questType,handle));
                const auto* script=caller->Function->GetObjectTypeName().AsAscii();
                const auto* fragment=caller->Function->GetName().AsAscii();
                // The actual QUST handle and native QF fragment establish the
                // source, not a list of item or quest IDs. The grant remains native.
                if (quest&&quest->formType==FormType::QuestItem&&script&&fragment&&
                    !_strnicmp(script,"qf_",3)&&!_strnicmp(fragment,"fragment_",9)&&
                    (quest->flags&TESQuest::RunOnce)&&!(quest->flags&TESQuest::AllowRepeatStages)&&quest->currentStage)
                {
                    if (removing) nativeQuestRemovalQuest=quest->formID;
                    else
                    {
                        nativeUniqueRewardQuest=quest->formID;
                        nativeUniqueRewardStage=quest->currentStage;
                        nativeUniqueRewardInstance=quest->currentInstanceID;
                    }
                }
            }
        }
    }
    std::optional<ScriptedMoveObservation> move;
    if (apThis==moveToNative.load(std::memory_order_acquire))
        try {move=NativeScriptedMove(stackArgument);} catch (...) {}
    std::optional<PhysicalCall> physical;
    try {physical=ObservePhysicalCall(apThis,stackArgument);} catch (...) {}
    std::optional<ExteriorObservation> exterior;
    try {exterior=ObserveExteriorNative(apThis,stackArgument);} catch (...) {}
    std::optional<StructureObservation> structure;
    try {structure=ObserveStructureNative(apThis,stackArgument);} catch (...) {}
    std::optional<InteriorObservation> interior;
    try {interior=ObserveInteriorNative(apThis,stackArgument);} catch (...) {}
    std::optional<RemodelObservation> remodel;
    try {remodel=ObserveRemodelNative(apThis,stackArgument);} catch (...) {}
    std::optional<TrophyObservation> trophy;
    try {trophy=ObserveTrophyNative(apThis,stackArgument);} catch (...) {}
    // Each client executes the same original holding-chest AddItem. Keep
    // that exact native token write local, like RestoreExteriorToken.
    std::optional<ScopedInventoryOverride> stewardInventory;
    if(apThis==addItemNative.load(std::memory_order_acquire)&&stackArgument)
    {
        auto* stack=*static_cast<DragonStackView**>(stackArgument);
        auto* frame=stack?stack->Top:nullptr;
        auto* caller=frame?frame->Previous:nullptr;
        if(ExteriorFrame(caller,"BYOHHouseBuildingScript","STMCoopEnableRoomFurniture",4)&&frame->Parent==caller->Parent)
        {
            auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
            auto* quest=static_cast<TESQuest*>(ExteriorObject(policy,&caller->Self,questFormType));
            auto* mods=ModManager::Get();auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
            if(quest&&dlc&&dlc->IsLoaded()&&!dlc->IsLite()&&quest->formID==dlc->GetFormId(HomeCityPurchase::StewardMaster))
                stewardInventory.emplace();
        }
    }
    const auto result=TiltedPhoques::ThisCall(realDragonNativeCall,apThis,stackArgument,logger,vm,flag);
    stewardInventory.reset();
    if(physical&&(result==BSScript::CallResult::kCompleted||result==BSScript::CallResult::kInProgress))
        ObserveQuestPhysicalEffect(physical->Form,physical->Instance,physical->Stage,physical->Effect,physical->Epoch);
    if (move&&(result==BSScript::CallResult::kCompleted||result==BSScript::CallResult::kInProgress))
        ObserveScriptedTravel(std::move(*move));
    if(exterior&&(result==BSScript::CallResult::kCompleted||result==BSScript::CallResult::kInProgress))
        World::Get().GetRunner().Queue([e=*exterior]{Workbench::ObserveExterior(e.Plot,e.Token,e.Index,e.Marker,e.Epoch);});
    if(structure&&result==BSScript::CallResult::kCompleted)
        World::Get().GetRunner().Queue([e=*structure]{Workbench::ObserveStructure(e.Plot,e.Token,e.Part,e.Finish,e.Start,e.Epoch,e.Layout);});
    if(interior&&result==BSScript::CallResult::kCompleted)
        World::Get().GetRunner().Queue([e=*interior]{
            Workbench::ObserveInterior(e.Plot,e.Token,e.Part,e.Room,e.Variant,e.Index,e.Marker,e.Epoch,e.Completed);
        });
    if(remodel&&result==BSScript::CallResult::kCompleted)
        World::Get().GetRunner().Queue([e=*remodel]{
            Workbench::ObserveRemodel(e.Plot,e.Token,e.Part,e.Marker,e.Epoch);
        });
    if(trophy&&result==BSScript::CallResult::kCompleted)
        World::Get().GetRunner().Queue([e=*trophy]{
            Workbench::ObserveTrophy(e.Plot,e.Token,e.Part,e.Base,e.Build,e.Idle,e.Epoch);
        });
    bool paid=false;
    if (dragon&&!suppress&&result==BSScript::CallResult::kCompleted&&World::Exists()&&!World::Get().IsLoadingSave())
    {
        auto* player=PlayerCharacter::Get();
        paid=player&&std::isfinite(before)&&player->GetActorValue(ActorValueInfo::kDragonSouls)==before+1.f;
        if (paid) World::Get().GetRunner().Queue([dragon]{RecordNativeDragonAbsorption(dragon);});
    }
    if (tracked) FinishNativeDragonAward(dragon,paid);
    return result;
}
bool Workbench::RefreshLumberCount() noexcept
{
    try
    {
        auto* manager=ModManager::Get();
        auto* dlc=manager?manager->GetByName("HearthFires.esm"):nullptr;
        auto* quest=dlc&&dlc->IsLoaded()?Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(0x305D))):nullptr;
        auto* game=GameVM::Get();auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
        if(!quest||quest->IsStopped()||!vm)return false;
        const auto handle=HouseHandle(vm,quest);BoundScript bound;
        if(!handle||!vm->FindBoundObject(handle,"BYOHHouseBuildingScript",bound.Value)||
            !bound.Value||bound.Value->GetHandle()!=handle)return false;
        auto* storage=Memory::Allocate(sizeof(EmptyHouseArguments));
        if(!storage)return false;
        BSFixedString scope("BYOHHouseBuildingScript"),method("UpdateLogCount");void* callback=nullptr;
        return vm->DispatchMethodCall2(handle,scope,method,::new(storage) EmptyHouseArguments(),callback);
    }
    catch (...) {return false;}
}
bool Workbench::Construction(const TESObjectREFR* ref) noexcept
{
    try
    {
        if(!ref||!ref->baseForm||static_cast<uint32_t>(ref->baseForm->formType)!=40||
            ref->IsTemporary()||ref->IsDeleted()||ref->IsDisabled())return false;
        auto* mods=ModManager::Get();
        auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
        if(!dlc||!dlc->IsLoaded())return false;
        // Verified vanilla drafting-table base, including first activation
        // before a script object is available. The runtime plugin slot varies.
        if(ref->baseForm->formID==dlc->GetFormId(0x305B))return true;
        auto* game=GameVM::Get();
        auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
        auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
        constexpr uint32_t refrType=61,questType=static_cast<uint32_t>(FormType::QuestItem);
        const auto h=policy?policy->GetHandleForObject(refrType,ref):0;
        if(!h||!policy->HandleIsType(refrType,h)||!policy->IsHandleObjectAvailable(h)||
            policy->GetObjectForHandle(refrType,h)!=ref)return false;
        const auto* master=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(0x305D)));
        if(!master)return false;
        for(const auto* script:{"BYOHWorkbenchScript","BYOHHouseTrophyBaseScript"})
        {
            BoundScript bound;
            if(vm->FindBoundObject(h,script,bound.Value)&&bound.Value&&bound.Value->GetHandle()==h&&
                ScriptPropertyForm(vm,bound,"BYOHHouseBuilding",questType)==master)return true;
        }
        return false;
    }
    catch (...) {return false;}
}
#else
bool Workbench::DescribeTrophy(HomeLumber::Exterior&) noexcept {return false;}
bool Workbench::DescribeRemodel(HomeLumber::Exterior&) noexcept {return false;}
bool Workbench::FinishInteriorContext(const HomeLumber::Exterior&) noexcept {return false;}
bool Workbench::DescribeStructure(HomeLumber::Exterior&) noexcept {return false;}
Workbench::ExteriorState Workbench::ReadExterior(const HomeLumber::Exterior&) noexcept {return ExteriorState::Unknown;}
bool Workbench::DispatchExterior(const HomeLumber::Exterior&) noexcept {return false;}
bool Workbench::RestoreExteriorToken(const HomeLumber::Exterior&) noexcept {return false;}
bool Workbench::RefreshLumberCount() noexcept {return false;}
bool Workbench::Construction(const TESObjectREFR*) noexcept {return false;}
uint32_t CityHomeClient::ChargeContext() noexcept {return 0;}
bool CityHomeClient::NativeReady() noexcept {return false;}
uint32_t CityHomeClient::PlotPrice(uint32_t) noexcept {return 0;}
uint32_t CityHomeClient::StewardPrice(uint32_t) noexcept {return 0;}
uint32_t CityHomeClient::StewardOperation(uint32_t,uint32_t) noexcept {return 0;}
std::optional<uint32_t> CityHomeClient::StewardLocation() noexcept {return {};}
bool CityHomeClient::EstateStorageCandidate(uint32_t,TESObjectREFR*) noexcept {return false;}
std::optional<uint32_t> CityHomeClient::StewardRevision() noexcept {return {};}
CityHomeClient::TifDispatch CityHomeClient::DispatchSteward(const HomeStewardArrival::Step&) noexcept {return TifDispatch::Unavailable;}
CityHomeClient::Local CityHomeClient::ReadNative(uint32_t) noexcept {return Local::Unknown;}
bool CityHomeClient::DispatchNative(uint32_t) noexcept {return false;}
CityHomeClient::TifDispatch CityHomeClient::TryTif(uint32_t) noexcept {return TifDispatch::Unavailable;}
uint32_t NativeUniqueRewardQuest() noexcept {return 0;}
uint16_t NativeUniqueRewardStage() noexcept {return 0;}
uint32_t NativeUniqueRewardInstance() noexcept {return 0;}
uint32_t NativeQuestRemovalQuest() noexcept {return 0;}
bool DispatchScriptedSleep(uint32_t,const std::string&,float,float) noexcept {return false;}
PersonalSleepEffect PreparePersonalSleepBonus(uint8_t) noexcept {return {};}
bool DispatchPersonalSleepBonus(PersonalSleepEffect) noexcept {return false;}
bool DragonAwardHookReady() noexcept {return false;}
void ResetCampaignDragonAwards() noexcept {}
void RefreshCampaignDragonAwards() noexcept {}
void RememberCampaignDragonAward(uint32_t) noexcept {}
int ApplyCampaignDragonAward(uint32_t) noexcept {return 0;}
#endif

void TP_MAKE_THISCALL(HookRegisterPapyrusFunction, BSScript::IVirtualMachine, NativeFunction* apFunction)
{
#ifdef TP_SKYRIM_1_6_1170
    if(apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&apFunction->usesLongSignature<=1)
    {
        if(!_stricmp(apFunction->typeName.AsAscii(),"ObjectReference")&&!_stricmp(apFunction->functionName.AsAscii(),"GetCurrentLocation"))
        {
            stewardCurrentLocationLong.store(apFunction->usesLongSignature==1,std::memory_order_release);
            stewardCurrentLocation.store(apFunction->functionAddress,std::memory_order_release);
        }
        if(!_stricmp(apFunction->typeName.AsAscii(),"Location")&&!_stricmp(apFunction->functionName.AsAscii(),"IsChild"))
        {
            stewardLocationChildLong.store(apFunction->usesLongSignature==1,std::memory_order_release);
            stewardLocationChild.store(apFunction->functionAddress,std::memory_order_release);
        }
        if(!_stricmp(apFunction->typeName.AsAscii(),"ReferenceAlias")&&!_stricmp(apFunction->functionName.AsAscii(),"GetReference"))
        {
            stewardAliasRefLong.store(apFunction->usesLongSignature==1,std::memory_order_release);
            stewardAliasRef.store(apFunction->functionAddress,std::memory_order_release);
        }
        if(!_stricmp(apFunction->typeName.AsAscii(),"GlobalVariable")&&!_stricmp(apFunction->functionName.AsAscii(),"SetValue"))
        {
            stewardSetValueLong.store(apFunction->usesLongSignature==1,std::memory_order_release);
            stewardSetValue.store(apFunction->functionAddress,std::memory_order_release);
        }
    }
    if(apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"Cell")&&!_stricmp(apFunction->functionName.AsAscii(),"GetFactionOwner")&&
        apFunction->usesLongSignature<=1)
    {
        cityFactionOwnerLong.store(apFunction->usesLongSignature==1,std::memory_order_release);
        cityFactionOwner.store(apFunction->functionAddress,std::memory_order_release);
    }
    if(apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ObjectReference")&&!_stricmp(apFunction->functionName.AsAscii(),"GetLinkedRef")&&
        apFunction->usesLongSignature<=1)
    {
        trophyLinkedRefLong.store(apFunction->usesLongSignature==1,std::memory_order_release);
        trophyLinkedRef.store(apFunction->functionAddress,std::memory_order_release);
    }
    if (CampaignRewardPolicy::SupplementDragonSouls&&apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"Actor")&&
        !_stricmp(apFunction->functionName.AsAscii(),"ModActorValue"))
        modActorValueNative.store(apFunction,std::memory_order_release);
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ObjectReference")&&
        !_stricmp(apFunction->functionName.AsAscii(),"AddItem"))
        addItemNative.store(apFunction,std::memory_order_release);
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ObjectReference")&&
        !_stricmp(apFunction->functionName.AsAscii(),"RemoveItem"))
        removeItemNative.store(apFunction,std::memory_order_release);
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ObjectReference")&&
        !_stricmp(apFunction->functionName.AsAscii(),"MoveTo"))
        moveToNative.store(apFunction,std::memory_order_release);
    if(apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ObjectReference"))
        for(size_t i=0;i<std::size(physicalMethods);++i)
            if(!_stricmp(apFunction->functionName.AsAscii(),physicalMethods[i]))
                physicalNatives[i].store(apFunction,std::memory_order_release);
#endif
    if (CampaignRewardPolicy::SupplementWords&&apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !std::strcmp(apFunction->typeName.AsAscii(),"Game")&&
        !std::strcmp(apFunction->functionName.AsAscii(),"TeachWord"))
    {
        std::lock_guard lock(wordNativeMutex);
        teachWordAddress=apFunction->usesLongSignature<=1?apFunction->functionAddress:nullptr;
        teachWordLong=apFunction->usesLongSignature==1;
    }
    auto& runner = World::Get().GetRunner();

    PapyrusFunctionRegisterEvent event(apFunction->functionName.AsAscii(), apFunction->typeName.AsAscii(), apFunction->functionAddress);

    runner.Trigger(std::move(event));

    TiltedPhoques::ThisCall(RealRegisterPapyrusFunction, apThis, apFunction);
}

void TP_MAKE_THISCALL(HookBindEverythingToScript, BSScript::IVirtualMachine*)
{
    (*apThis)->BindNativeMethod(new BSScript::IsRemotePlayerFunc("IsRemotePlayer", "SkyrimTogetherUtils", PapyrusFunctions::IsRemotePlayer, BSScript::Variable::kBoolean));
    (*apThis)->BindNativeMethod(new BSScript::IsPlayerFunc("IsPlayer", "SkyrimTogetherUtils", PapyrusFunctions::IsPlayer, BSScript::Variable::kBoolean));
    (*apThis)->BindNativeMethod(new BSScript::DidLaunchSkyrimTogetherFunc("DidLaunchSkyrimTogether", "SkyrimTogetherVerifyLaunchScript", PapyrusFunctions::DidLaunchSkyrimTogether, BSScript::Variable::kBoolean));

    TiltedPhoques::ThisCall(RealBindEverythingToScript, apThis);
}

bool TP_MAKE_THISCALL(HookSignaturesMatch, BSScript::NativeFunction, BSScript::NativeFunction* apOther)
{
    /*
    if (!strcmp(apThis->GetName().AsAscii(), "IsRemotePlayer"))
        DebugBreak();
    */

    return TiltedPhoques::ThisCall(RealSignaturesMatch, apThis, apOther);
}

// This is a neat hack, but it has been disabled since it messes up other things like beastform.
// These kinds of issues should be solved with custom scripts now that we have SkyrimTogether.esp anyway.
int64_t TP_MAKE_THISCALL(HookCompareVariables, void, BSScript::Variable* apVar1, BSScript::Variable* apVar2)
{
    BSScript::Object* pObject1 = apVar1->GetObject();
    BSScript::Object* pObject2 = apVar2->GetObject();

    if (!pObject1 || !pObject2)
        return TiltedPhoques::ThisCall(RealCompareVariables, apThis, apVar1, apVar2);

    uint64_t handle1 = pObject1->GetHandle();
    uint64_t handle2 = pObject2->GetHandle();

    auto* pPolicy = GameVM::Get()->virtualMachine->GetObjectHandlePolicy();

    if (!pPolicy || !handle1 || !handle2 || !pPolicy->HandleIsType((uint32_t)Actor::Type, handle1) || !pPolicy->HandleIsType((uint32_t)Actor::Type, handle2) || !pPolicy->IsHandleObjectAvailable(handle1) || !pPolicy->IsHandleObjectAvailable(handle2))
    {
        return TiltedPhoques::ThisCall(RealCompareVariables, apThis, apVar1, apVar2);
    }

    Actor* pActor1 = pPolicy->GetObjectForHandle<Actor>(handle1);
    Actor* pActor2 = pPolicy->GetObjectForHandle<Actor>(handle2);

    if (!pActor1 || !pActor2)
        return TiltedPhoques::ThisCall(RealCompareVariables, apThis, apVar1, apVar2);

    if (pActor1 == PlayerCharacter::Get())
    {
        auto* pExtension = pActor2->GetExtension();
        if (pExtension && pExtension->IsPlayer())
            return 0;
    }
    else if (pActor2 == PlayerCharacter::Get())
    {
        auto* pExtension = pActor1->GetExtension();
        if (pExtension && pExtension->IsPlayer())
            return 0;
    }

    return TiltedPhoques::ThisCall(RealCompareVariables, apThis, apVar1, apVar2);
}

static TiltedPhoques::Initializer s_vmHooks(
    []()
    {
        POINTER_SKYRIMSE(TRegisterPapyrusFunction, s_registerPapyrusFunction, 104788);
        POINTER_SKYRIMSE(TBindEverythingToScript, s_bindEverythingToScript, 55739);
        POINTER_SKYRIMSE(TSignaturesMatch, s_signaturesMatch, 104359);

        // POINTER_SKYRIMSE(TCompareVariables, s_compareVariables, 105220);

        RealRegisterPapyrusFunction = s_registerPapyrusFunction.Get();
        RealBindEverythingToScript = s_bindEverythingToScript.Get();
        RealSignaturesMatch = s_signaturesMatch.Get();
        // RealCompareVariables = s_compareVariables.Get();

        TP_HOOK(&RealRegisterPapyrusFunction, HookRegisterPapyrusFunction);
        TP_HOOK(&RealBindEverythingToScript, HookBindEverythingToScript);
        TP_HOOK(&RealSignaturesMatch, HookSignaturesMatch);
#ifdef TP_SKYRIM_1_6_1170
        POINTER_SKYRIMSE(TDragonNativeCall, s_dragonNativeCall, 104651);
        realDragonNativeCall=s_dragonNativeCall.Get();
        TP_HOOK(&realDragonNativeCall, HookDragonNativeCall);
#endif
        // TP_HOOK(&RealCompareVariables, HookCompareVariables);
    });
