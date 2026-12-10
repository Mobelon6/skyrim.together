#include <Misc/BSScript.h>
#include <Misc/NativeFunction.h>

#include <World.h>
#include <Events/PapyrusFunctionRegisterEvent.h>
#include <Services/PapyrusService.h>
#include <Forms/TESForm.h>
#include <Misc/GameVM.h>
#include <Actor.h>
#include <PlayerCharacter.h>
#include <Games/ActorExtension.h>
#include <Games/PapyrusFunctions.h>
#include <Forms/TESQuest.h>
#include <Services/QuestRewardClient.h>
#include <Services/QuestService.h>
#include <Services/CharacterService.h>
#include <StoryTravel.h>
#include <QuestRecovery.h>
#include <Services/NativeHomePurchase.h>
#include <Services/McmGameplaySettings.h>
#include <CityHouseBinding.h>
#include <LumberSync.h>
#include <Games/Memory.h>
#include <Games/Overrides.h>
#include <ExtraData/ExtraContainerChanges.h>
#include <Forms/TESBoundObject.h>
#include <Forms/TESFaction.h>
#include <Forms/TESGlobal.h>
#include <Forms/TESObjectCELL.h>
#include <cmath>
#include <Forms/BGSListForm.h>
#include <Games/TES.h>
#include <atomic>
#include <cstring>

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
thread_local NativeRewardContext s_rewardContext{};
thread_local uint32_t s_cityCharge{},s_plotStarter{};
thread_local NativeHomePurchase::ResidentPurchase s_residentCharge{};
#ifdef TP_SKYRIM_1_6_1170
TP_THIS_FUNCTION(TRewardNativeCall, BSScript::CallResult, BSScript::NativeFunctionBase,
                 void*, void*, BSScript::IVirtualMachine*, bool);
TRewardNativeCall* s_nativeCall{};
std::atomic<const void*> s_addItemNative{},s_removeItemNative{},s_cityFactionOwner{};
std::array<std::atomic<const void*>,static_cast<size_t>(StoryTravel::Move::Count)> s_storyMoves{};
std::atomic<const void*> s_roomEnable{},s_roomDisable{},s_stewardSetValueNative{},s_stewardSetValueAddress{};
std::atomic_bool s_stewardSetValueLong{};
std::atomic<const void*> s_stewardEnableAddress{};
std::atomic_bool s_stewardEnableLong{};
std::atomic<const void*> s_buildEnableNative{},s_buildDisableNative{};
std::atomic<const void*> s_trophyLinked{},s_trophyPlace{},s_trophyDestroy{};
std::atomic_bool s_trophyLinkedLong{},s_trophyPlaceLong{},s_trophyDestroyLong{};
std::atomic<const void*> s_aliasGet{},s_aliasForce{},s_aliasClear{},s_aliasForceNative{},s_aliasClearNative{};
std::atomic_bool s_aliasGetLong{},s_aliasForceLong{},s_aliasClearLong{};
std::atomic<const void*> s_bardEvaluateNative{},s_bardEvaluateAddress{};
std::atomic_bool s_bardEvaluateLong{};
std::atomic_bool s_cityFactionOwnerLong{};
// Accepted QF dispatches keep their exact payment waiver in the loaded
// world; network queue invalidation is not an ESS boundary.
// The donor's read-only native SE 1.6.1170 stack layout.
struct RewardFrame
{
    BSScript::Stack* Parent;
    RewardFrame* Previous;
    BSScript::IFunction* Function;
    void* ObjectType;
    uint32_t Ip,Pad24;
    BSScript::Variable Self;
    uint32_t Size;
    uint8_t Pad3C[4];
};
static_assert(offsetof(RewardFrame,Previous)==0x08);
static_assert(offsetof(RewardFrame,Self)==0x28);
static_assert(sizeof(RewardFrame)==0x40);
struct RewardStack {uint8_t Pad[0x60]; RewardFrame* Top;};
static_assert(offsetof(RewardStack,Top)==0x60);

constexpr auto kQuestType=static_cast<uint32_t>(FormType::QuestItem);
constexpr uint32_t kCellType=60,kInfoType=0x4C;
const CityHouseBinding::Decoration* RuntimeDecoration(uint32_t info)
{
    if (const auto* d=CityHouseBinding::FindDecoration(info,false)) return d;
    auto* manager=ModManager::Get();
    auto* hearthfire=manager?manager->GetByName("HearthFires.esm"):nullptr;
    if (hearthfire&&hearthfire->IsLoaded())
        for (const auto& d:CityHouseBinding::Furniture)
            if (d.Hearthfire&&hearthfire->GetFormId(d.Info)==info) return &d;
    return nullptr;
}
const CityHouseBinding::Plot* RuntimePlot(uint32_t quest)
{
    auto* manager=ModManager::Get();
    auto* hearthfire=manager?manager->GetByName("HearthFires.esm"):nullptr;
    if (hearthfire&&hearthfire->IsLoaded())
        for (const auto& plot:CityHouseBinding::Plots)
            if (hearthfire->GetFormId(plot.Quest)==quest) return &plot;
    return nullptr;
}
uint64_t OperationBit(uint32_t id)
{
    if (const auto bit=CityHouseBinding::Bit(id)) return bit;
    if (const auto bit=CityHouseBinding::DecorationBit(RuntimeDecoration(id))) return bit;
    return CityHouseBinding::PlotBit(RuntimePlot(id));
}
struct DecorRefs {TESObjectREFR* Marker{}; TESObjectREFR* Old{};};
DecorRefs GetDecorRefs(const CityHouseBinding::Decoration& d)
{
    auto get=[](uint32_t id)->TESObjectREFR*{
        auto* ref=Cast<TESObjectREFR>(TESForm::GetById(id));
        return ref&&ref->baseForm&&ref->baseForm->formID==0x3B&&
            !ref->IsDeleted()&&!ref->IsTemporary()?ref:nullptr;
    };
    return {get(d.Marker),d.OldMarker?get(d.OldMarker):nullptr};
}
NativeHomePurchase::State ReadDecor(const CityHouseBinding::Decoration& d)
{
    using S=NativeHomePurchase::State;
    if (NativeHomePurchase::Read(d.Parent)!=S::Owned) return S::Unknown;
    const auto refs=GetDecorRefs(d);
    if (!refs.Marker||(d.OldMarker&&!refs.Old)) return S::Unknown;
    if (refs.Marker->IsDisabled()!=d.Hide) return S::Unowned;
    if (refs.Old&&!refs.Old->IsDisabled()) return S::Unknown;
    return S::Owned;
}
bool ApplyKnownDecoration(const CityHouseBinding::Decoration& d)
{
    if (ReadDecor(d)!=NativeHomePurchase::State::Unowned) return false;
    const auto refs=GetDecorRefs(d);
    if (!refs.Marker||(d.OldMarker&&!refs.Old)) return false;
    if (d.Hide) refs.Marker->Disable(); else refs.Marker->Enable();
    if (refs.Old&&!refs.Old->IsDisabled()) refs.Old->Disable();
    return true;
}
TESQuest* HouseQuest()
{return Cast<TESQuest>(TESForm::GetById(CityHouseBinding::Quest));}
bool ExactHandle(BSScript::IObjectHandlePolicy* policy,uint32_t type,uint64_t handle,const void* expected)
{
    return policy&&expected&&handle&&policy->HandleIsType(type,handle)&&
        policy->IsHandleObjectAvailable(handle)&&policy->GetObjectForHandle(type,handle)==expected;
}
bool FrameIsHouseQuest(const RewardFrame* frame,BSScript::IObjectHandlePolicy* policy)
{
    auto* self=frame?frame->Self.GetObject():nullptr;
    return frame&&frame->Function&&self&&ExactHandle(policy,kQuestType,self->GetHandle(),HouseQuest());
}
uint32_t CityCharge(void* stackArgument)
{
    if (!stackArgument||!World::Exists()||World::Get().IsLoadingSave()) return 0;
    auto* stack=*static_cast<RewardStack**>(stackArgument);
    auto* frame=stack?stack->Top:nullptr;
    auto* caller=frame?frame->Previous:nullptr;
    auto* game=GameVM::Get();
    auto* policy=game&&game->virtualMachine&&!game->inactive?game->virtualMachine->GetObjectHandlePolicy():nullptr;
    auto* self=frame?frame->Self.GetObject():nullptr;
    if (!frame||!frame->Parent||!caller||caller->Parent!=frame->Parent||
        !self||!ExactHandle(policy,static_cast<uint32_t>(Actor::Type),self->GetHandle(),PlayerCharacter::Get())||
        !caller->Function) return 0;
    const auto* script=caller->Function->GetObjectTypeName().AsAscii();
    const auto* method=caller->Function->GetName().AsAscii();
    if (!script||!method) return 0;
    // Only the exact native paid plot QF calling BuyProperty can be a
    // Hearthfire acquisition, not every stage of a land quest.
    if (!_stricmp(script,"BYOHHouseScript")&&!_stricmp(method,"BuyProperty")&&
        caller->Function->GetParamCount()==0)
    {
        const auto* prior=caller->Previous;
        auto* object=caller->Self.GetObject();
        auto* fragment=prior?prior->Self.GetObject():nullptr;
        const auto h=object?object->GetHandle():0;
        if (!prior||prior->Parent!=caller->Parent||!prior->Function||!fragment||!h||
            fragment->GetHandle()!=h||!policy->HandleIsType(kQuestType,h)||
            !policy->IsHandleObjectAvailable(h)) return 0;
        const auto* quest=static_cast<const TESQuest*>(policy->GetObjectForHandle(kQuestType,h));
        const auto* plot=quest&&quest->formType==FormType::QuestItem?RuntimePlot(quest->formID):nullptr;
        const auto* f=prior->Function->GetObjectTypeName().AsAscii();
        const auto* m=prior->Function->GetName().AsAscii();
        return plot&&f&&m&&!_stricmp(f,plot->Script)&&!_stricmp(m,plot->Fragment)?quest->formID:0;
    }
    // The donor's simple TIFs have one speaker argument and a direct gold
    // debit. Match the actual bound INFO and script, not dialogue text.
    if (auto* object=caller->Self.GetObject();object&&caller->Function->GetParamCount()==1&&
        !_stricmp(method,"Fragment_1"))
    {
        const auto h=object->GetHandle();
        if (h&&policy->HandleIsType(kInfoType,h)&&policy->IsHandleObjectAvailable(h))
        {
            auto* form=static_cast<const TESForm*>(policy->GetObjectForHandle(kInfoType,h));
            if (form&&static_cast<uint32_t>(form->formType)==kInfoType)
                if (const auto* d=RuntimeDecoration(form->formID);d&&!_stricmp(script,d->Script))
                    return form->formID;
        }
    }
    if (!FrameIsHouseQuest(caller,policy)||caller->Size<4||_stricmp(script,CityHouseBinding::Script)||
        _stricmp(method,"PurchaseHouse")||caller->Function->GetParamCount()!=4) return 0;
    auto* args=reinterpret_cast<BSScript::StackFrame*>(caller);
    auto* arg=args->GetStackFrameVariable(0,args->GetPageForFrame());
    auto* object=arg?arg->GetObject():nullptr;
    const auto handle=object?object->GetHandle():0;
    if (!handle||!policy->HandleIsType(kCellType,handle)||!policy->IsHandleObjectAvailable(handle)) return 0;
    auto* cell=static_cast<const TESForm*>(policy->GetObjectForHandle(kCellType,handle));
    const auto* house=cell?CityHouseBinding::Find(cell->formID):nullptr;
    auto* fragment=caller->Previous;
    if (!house||static_cast<uint32_t>(cell->formType)!=kCellType||
        !fragment||fragment->Parent!=frame->Parent||!FrameIsHouseQuest(fragment,policy)) return 0;
    const auto* f=fragment->Function->GetObjectTypeName().AsAscii();
    const auto* m=fragment->Function->GetName().AsAscii();
    return f&&m&&!_stricmp(f,CityHouseBinding::Fragments)&&!_stricmp(m,house->Fragment)?house->Cell:0;
}
// CommonLibSSE-NG Object::DecRef AE 104253, Object::Dtor AE 104246.
// The existing donor's native FindBoundObject returns an owning pointer.
struct HomeBoundScript
{
    BSScript::Object* Value{};
    ~HomeBoundScript()
    {
        if (!Value) return;
        TP_THIS_FUNCTION(TDecRef,uint32_t,BSScript::Object);
        POINTER_SKYRIMSE(TDecRef,dec,104253);
        if (!TiltedPhoques::ThisCall(dec,Value))
        {
            TP_THIS_FUNCTION(TObjectDtor,void,BSScript::Object);
            POINTER_SKYRIMSE(TObjectDtor,dtor,104246);
            TiltedPhoques::ThisCall(dtor,Value);
            Memory::Free(Value);
        }
    }
};
struct EmptyHomeArguments final:BSScript::IFunctionArguments
{
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override
    {
        static_assert(offsetof(Statement,vars)==8&&offsetof(Statement,size)==0x18);
        out.SetSize(0);
        return out.size==0;
    }
};
// The verified simple decoration TIFs don't use the speaker after its
// initial cast. Pack Papyrus None only for these exact known fragments.
struct FurnitureArguments final:BSScript::IFunctionArguments
{
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override
    {
        out.SetSize(1);
        if (!out.vars||out.size!=1||out.capacity<1) return false;
        out.vars[0].Clear();
        return true;
    }
};
uint64_t HouseHandle(BSScript::IVirtualMachine* vm,TESQuest* quest)
{
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    const auto handle=policy&&quest?policy->GetHandleForObject(kQuestType,quest):0;
    return ExactHandle(policy,kQuestType,handle,quest)?handle:0;
}
NativeHomePurchase::State ReadPlot(uint32_t id)
{
    using S=NativeHomePurchase::State;
    auto* quest=Cast<TESQuest>(TESForm::GetById(id));
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    if (!RuntimePlot(id)||!quest||quest->IsStopped()||!vm||
        !s_nativeCall||!s_removeItemNative.load(std::memory_order_acquire)||
        quest->GetStageItemCount(CityHouseBinding::PlotPurchaseStage)!=1) return S::Unknown;
    const auto handle=HouseHandle(vm,quest);
    HomeBoundScript object;
    if (!handle||!vm->FindBoundObject(handle,"BYOHHouseScript",object.Value)||
        !object.Value||object.Value->GetHandle()!=handle) return S::Unknown;
    BSScript::Variable value;
    if (!vm->GetPropertyValue(object.Value,"bOwnProperty",value)||
        value.type!=BSScript::Variable::kBoolean) return S::Unknown;
    const bool stage=quest->IsStageReached(CityHouseBinding::PlotPurchaseStage);
    if (value.data.b&&stage) return S::Owned;
    if (!value.data.b&&!stage) return S::Unowned;
    return S::Unknown;
}

// Resolve the room flag from the actual installed house script. A
// canonical plot/room number identifies only a native list entry.
TESGlobal* StewardFlag(uint32_t plot,uint16_t room)
{
    const auto* binding=RuntimePlot(plot);
    if (!binding||!CityHouseBinding::ValidStewardOrder(binding->Quest,room)||
        ReadPlot(plot)!=NativeHomePurchase::State::Owned) return nullptr;
    auto* quest=Cast<TESQuest>(TESForm::GetById(plot));
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    const auto handle=HouseHandle(vm,quest);
    HomeBoundScript house;
    if (!handle||!vm->FindBoundObject(handle,"BYOHHouseScript",house.Value)||
        !house.Value||house.Value->GetHandle()!=handle) return nullptr;
    if (room==1||room==2)
    {
        BSScript::Variable remodeled;
        if (!vm->GetPropertyValue(house.Value,"bRoom1Remodeled",remodeled)||
            remodeled.type!=BSScript::Variable::kBoolean||remodeled.data.b!=(room==2)) return nullptr;
    }
    BSScript::Variable flags;
    if (!vm->GetPropertyValue(house.Value,"RoomDoneFlags",flags)) return nullptr;
    auto* policy=vm->GetObjectHandlePolicy();
    auto* object=flags.GetObject();
    const auto h=object?object->GetHandle():0;
    constexpr uint32_t listType=0x5B;
    if (!policy||!h||!policy->HandleIsType(listType,h)||!policy->IsHandleObjectAvailable(h)) return nullptr;
    auto* list=static_cast<BGSListForm*>(policy->GetObjectForHandle(listType,h));
    if (!list||static_cast<uint32_t>(list->formType)!=listType||list->iScriptAddedFormCount||
        !list->ArrayOfForms.data||room>list->ArrayOfForms.length||list->ArrayOfForms.length>1024) return nullptr;
    auto* form=list->ArrayOfForms[room-1];
    if (!form||static_cast<uint32_t>(form->formType)!=9||form->IsDeleted()||form->IsTemporary()) return nullptr;
    return static_cast<TESGlobal*>(form);
}
// Recognize only the actual native master BuyRoomFurniture call changing
// an existing flag from 1. Its identity is verified on the game thread
// against the real RoomDoneFlags after native completion.
uint32_t ObserveStewardFlag(const void* function,void* argument,bool& completed)
{
    if (!argument||function!=s_stewardSetValueNative.load(std::memory_order_acquire)||
        !World::Exists()||World::Get().IsLoadingSave()) return 0;
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* frame=stack?stack->Top:nullptr;
    auto* caller=frame?frame->Previous:nullptr;
    if (!frame||!frame->Parent||!caller||caller->Parent!=frame->Parent||!caller->Function) return 0;
    const auto* script=caller->Function->GetObjectTypeName().AsAscii();
    const auto* method=caller->Function->GetName().AsAscii();
    if (!script||!method||_stricmp(script,"BYOHHouseBuildingScript")) return 0;
    completed=!_stricmp(method,"EnableRoomFurniture")&&caller->Function->GetParamCount()==1;
    if (!completed&&(_stricmp(method,"BuyRoomFurniture")||caller->Function->GetParamCount()!=2)) return 0;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* game=GameVM::Get();
    auto* policy=game&&game->virtualMachine&&!game->inactive?game->virtualMachine->GetObjectHandlePolicy():nullptr;
    auto* self=caller->Self.GetObject();
    if (!dlc||!dlc->IsLoaded()||!self||
        !ExactHandle(policy,kQuestType,self->GetHandle(),
            TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster)))) return 0;
    auto* object=frame->Self.GetObject();
    const auto h=object?object->GetHandle():0;
    if (!h||!policy->HandleIsType(9,h)||!policy->IsHandleObjectAvailable(h)) return 0;
    const auto* global=static_cast<const TESGlobal*>(policy->GetObjectForHandle(9,h));
    return global&&static_cast<uint32_t>(global->formType)==9&&global->f==(completed?2.f:1.f)?global->formID:0;
}

// CommonLibSSE-NG Array.h / donor ConstructionArrayEntry: size at
// 0x10, elements at 0x20, Variable size 0x10. The retained property
// owns the array for the duration of this read. No array mutation.
void* HomeForm(BSScript::IVirtualMachine* vm,const BSScript::Variable& value,uint32_t type)
{
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    auto* object=value.GetObject();
    const auto h=object?object->GetHandle():0;
    return policy&&h&&policy->HandleIsType(type,h)&&policy->IsHandleObjectAvailable(h)?
        policy->GetObjectForHandle(type,h):nullptr;
}
void* HomeArrayEntry(BSScript::IVirtualMachine* vm,HomeBoundScript& bound,const char* name,uint32_t index,uint32_t type)
{
    BSScript::Variable value;
    if (!vm->GetPropertyValue(bound.Value,name,value)||value.type<=BSScript::Variable::kMax||
        !(value.type&1)||!value.data.pObj) return nullptr;
    const auto* bytes=reinterpret_cast<const uint8_t*>(value.data.pObj);
    uint32_t size{};
    std::memcpy(&size,bytes+0x10,sizeof(size));
    if (!size||size>1024||index>=size) return nullptr;
    static_assert(sizeof(BSScript::Variable)==0x10);
    return HomeForm(vm,reinterpret_cast<const BSScript::Variable*>(bytes+0x20)[index],type);
}
const char* StewardEnableList(uint16_t room)
{
    // Names of the original script's properties, not furniture identities.
    constexpr const char* names[]={"Room01AEnableList","Room01BEnableList","Room02EnableList",
        "Room03EnableList","Room04EnableList","Room05EnableList","Room06EnableList",
        "Room07EnableList","Room08EnableList","Room09EnableList","Room10EnableList","Room11EnableList","Room12EnableList"};
    static_assert(std::size(names)==CityHouseBinding::StewardRoomCount);
    return room&&room<=std::size(names)?names[room-1]:nullptr;
}
// The original EnableRoomFurniture marks a room done only when the
// actual room enable array has no disabled entries. Mirror that condition
// rather than blindly copying a global or guessing how many items arrived.
bool StewardMarkersComplete(uint32_t plot,uint16_t room)
{
    const auto* name=StewardEnableList(room);
    auto* house=Cast<TESQuest>(TESForm::GetById(plot));
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    const auto h=HouseHandle(vm,house);
    HomeBoundScript bound;
    if (!name||!h||!vm->FindBoundObject(h,"BYOHHouseScript",bound.Value)||
        !bound.Value||bound.Value->GetHandle()!=h) return false;
    BSScript::Variable value;
    if (!vm->GetPropertyValue(bound.Value,name,value)||value.type<=BSScript::Variable::kMax||
        !(value.type&1)||!value.data.pObj) return false;
    const auto* bytes=reinterpret_cast<const uint8_t*>(value.data.pObj);
    uint32_t size{};
    std::memcpy(&size,bytes+0x10,sizeof(size));
    if (!size||size>CityHouseBinding::StewardPartLimit) return false;
    const auto* entries=reinterpret_cast<const BSScript::Variable*>(bytes+0x20);
    for (uint32_t i=0;i<size;++i)
    {
        const auto* ref=static_cast<TESObjectREFR*>(HomeForm(vm,entries[i],61));
        if (!ref||ref->IsDeleted()||ref->IsTemporary()||ref->IsDisabled()) return false;
    }
    return true;
}
bool SetStewardFlag(TESGlobal* flag,float expected,float value)
{
    const auto* address=s_stewardSetValueAddress.load(std::memory_order_acquire);
    auto* game=GameVM::Get();
    if (!flag||flag->f!=expected||!address||!game||game->inactive||!game->virtualMachine) return false;
    if (s_stewardSetValueLong.load(std::memory_order_acquire))
        reinterpret_cast<void(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,TESGlobal*,float)>(const_cast<void*>(address))(game->virtualMachine,0,flag,value);
    else reinterpret_cast<void(__fastcall*)(TESGlobal*,float)>(const_cast<void*>(address))(flag,value);
    return flag->f==value;
}
struct StewardPieceBinding
{
    BSScript::IVirtualMachine* Vm{};
    uint64_t MasterHandle{},HouseHandle{};
    TESObjectREFR *Chest{},*Marker{};
    TESBoundObject* Token{};
    TESGlobal* Flag{};
    uint32_t Part{};
};
bool ResolveStewardPiece(const NativeHomePurchase::StewardPiece& e,StewardPieceBinding& out)
{
    const auto* plot=RuntimePlot(e.Plot);
    if (!plot||!CityHouseBinding::ValidStewardPart(plot->Quest,e.Room,e.Index)||!e.Token) return false;
    auto* flag=StewardFlag(e.Plot,e.Room);
    if (!flag||(flag->f!=2.f&&flag->f!=3.f)) return false;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if (!vm||!dlc||!dlc->IsLoaded()) return false;
    auto* master=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster)));
    auto* house=Cast<TESQuest>(TESForm::GetById(e.Plot));
    const auto mh=HouseHandle(vm,master),hh=HouseHandle(vm,house);
    HomeBoundScript building,estate;
    if (!master||master->IsStopped()||!mh||!hh||
        !vm->FindBoundObject(mh,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=mh||
        !vm->FindBoundObject(hh,"BYOHHouseScript",estate.Value)||
        !estate.Value||estate.Value->GetHandle()!=hh) return false;
    bool bound=false;
    for (uint32_t i=0;i<CityHouseBinding::Plots.size();++i)
        if (HomeArrayEntry(vm,building,"HouseQuests",i,kQuestType)==house)
        {if (bound) return false;bound=true;}
    if (!bound) return false;
    const auto room=e.Room-1;
    auto* list=static_cast<BGSListForm*>(HomeArrayEntry(vm,building,"RoomMasterLists",room,0x5B));
    auto* chest=static_cast<TESObjectREFR*>(HomeArrayEntry(vm,estate,"RoomHoldingChests",room,61));
    auto* marker=static_cast<TESObjectREFR*>(HomeArrayEntry(vm,estate,StewardEnableList(e.Room),e.Index,61));
    auto* token=Cast<TESBoundObject>(TESForm::GetById(e.Token));
    if (!list||list->iScriptAddedFormCount||!list->ArrayOfForms.data||
        list->ArrayOfForms.length>1024||e.Index>=list->ArrayOfForms.length||
        list->ArrayOfForms[e.Index]!=token||!token||static_cast<uint32_t>(token->formType)!=32||
        !chest||!marker||chest==marker||chest->IsTemporary()||marker->IsTemporary()||
        chest->IsDeleted()||marker->IsDeleted()||!chest->baseForm||
        chest->baseForm->formType!=FormType::Container) return false;
    // The part ID is an original bound recipe property. Only this
    // original master and recipe binding may supply it.
    auto* policy=vm->GetObjectHandlePolicy();
    const auto th=policy?policy->GetHandleForObject(32,token):0;
    HomeBoundScript recipe;
    if (!ExactHandle(policy,32,th,token)||
        !vm->FindBoundObject(th,"BYOHBuildingObjectScript",recipe.Value)||
        !recipe.Value||recipe.Value->GetHandle()!=th) return false;
    BSScript::Variable part,owner;
    if (!vm->GetPropertyValue(recipe.Value,"ID",part)||part.type!=BSScript::Variable::kInteger||
        part.data.i<0||!vm->GetPropertyValue(recipe.Value,"BYOHHouseBuilding",owner)||
        HomeForm(vm,owner,kQuestType)!=master) return false;
    out={vm,mh,hh,chest,marker,token,flag,static_cast<uint32_t>(part.data.i)};
    return true;
}
std::optional<int64_t> StewardTokenCount(const StewardPieceBinding& b)
{
    // GetItemCountInInventory dereferences the native changes list.
    // Unknown/uninitialized inventory is not evidence of an empty chest.
    if (!b.Chest||!b.Token||!b.Chest->GetContainer()) return {};
    const auto* changes=b.Chest->GetContainerChanges();
    if (!changes||!changes->entries) return {};
    const auto count=b.Chest->GetItemCountInInventory(b.Token);
    return count>=0?std::optional<int64_t>{count}:std::nullopt;
}
const BSScript::Variable* HomeFrameArg(RewardFrame* frame,uint32_t index)
{
    if (!frame||!frame->Parent||!frame->Function||index>=frame->Size||
        index>=frame->Function->GetParamCount()) return nullptr;
    auto* args=reinterpret_cast<BSScript::StackFrame*>(frame);
    return args->GetStackFrameVariable(index,args->GetPageForFrame());
}
// Observe the actual native call stack, never execute a second MoveTo.
// Only a bound generated quest fragment can enter the stage-order guard.
// A standalone sleep event (Astrid or a mod) is not a QF.
struct StoryMoveObservation {uint32_t Quest{},Instance{};uint16_t Stage{};};
StoryMoveObservation ObserveStoryMove(const void* function,void* argument,BSScript::IVirtualMachine* vm)
{
    using namespace StoryTravel;
    Move move=Move::None;
    for (size_t i=1;i<s_storyMoves.size();++i)
        if (function&&function==s_storyMoves[i].load(std::memory_order_acquire))
        {move=static_cast<Move>(i);break;}
    if (move==Move::None||!argument||!vm||!World::Exists()||World::Get().IsLoadingSave()) return {};
    auto* player=PlayerCharacter::Get();
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* frame=stack?stack->Top:nullptr;
    if (!player||!frame||!frame->Parent||!frame->Function) return {};
    const bool local=move==Move::FastTravel||
        HomeForm(vm,frame->Self,static_cast<uint32_t>(Actor::Type))==player||
        HomeForm(vm,frame->Self,61)==player;
    bool validTarget=true;
    if (NeedsTarget(move))
    {
        const auto* arg=HomeFrameArg(frame,0);
        auto* target=arg?static_cast<TESObjectREFR*>(HomeForm(vm,*arg,61)):nullptr;
        validTarget=target&&!target->IsDeleted();
    }
    if (!local||!validTarget) return {};
    // The nearest QF belongs to the actual bound quest; intermediate
    // helper functions may be from any mod. Do not retain VM pointers.
    for (auto* caller=frame->Previous;caller&&caller->Parent==frame->Parent;caller=caller->Previous)
    {
        if (!caller->Function) break;
        const auto* script=caller->Function->GetObjectTypeName().AsAscii();
        const auto* name=caller->Function->GetName().AsAscii();
        if (!script||!name||!GeneratedQuestFragment(script,name,caller->Function->GetParamCount())) continue;
        auto* quest=static_cast<TESQuest*>(HomeForm(vm,caller->Self,kQuestType));
        if (!quest||quest->formType!=FormType::QuestItem||!quest->currentStage||
            (quest->flags&TESQuest::AllowRepeatStages)||quest->GetStageItemCount(quest->currentStage)!=1||
            !CanObserve(move,local,validTarget,true)) return {};
        return {quest->formID,quest->currentInstanceID,quest->currentStage};
    }
    return {};
}
struct StewardPieceObservation {NativeHomePurchase::StewardPiece Piece{};uint32_t Chest{};};
StewardPieceObservation ObserveStewardPiece(const void* function,void* argument)
{
    if (!argument||function!=s_addItemNative.load(std::memory_order_acquire)||
        !NativeHomePurchase::ShareEnabled()||!World::Exists()||World::Get().IsLoadingSave()) return {};
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* frame=stack?stack->Top:nullptr;
    auto* caller=frame?frame->Previous:nullptr;
    if (!frame||!frame->Parent||!caller||caller->Parent!=frame->Parent||!caller->Function||
        caller->Function->GetParamCount()!=1) return {};
    const auto* script=caller->Function->GetObjectTypeName().AsAscii();
    const auto* method=caller->Function->GetName().AsAscii();
    if (!script||!method||_stricmp(script,"BYOHHouseBuildingScript")||_stricmp(method,"EnableRoomFurniture")) return {};
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if (!vm||!dlc||!dlc->IsLoaded()) return {};
    auto* master=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster)));
    if (!master||HomeForm(vm,caller->Self,kQuestType)!=master) return {};
    const auto* location=HomeFrameArg(caller,0);
    const auto* arg=HomeFrameArg(frame,0);
    const auto* count=HomeFrameArg(frame,1);
    auto* chest=static_cast<TESObjectREFR*>(HomeForm(vm,frame->Self,61));
    auto* token=arg?static_cast<TESForm*>(HomeForm(vm,*arg,32)):nullptr;
    if (!location||location->type!=BSScript::Variable::kInteger||location->data.i<0||
        location->data.i>=static_cast<int32_t>(CityHouseBinding::Plots.size())||
        !chest||!token||!count||count->type!=BSScript::Variable::kInteger||count->data.i!=1) return {};
    const auto mh=HouseHandle(vm,master);
    HomeBoundScript building;
    if (!mh||!vm->FindBoundObject(mh,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=mh) return {};
    auto* house=static_cast<TESQuest*>(HomeArrayEntry(vm,building,"HouseQuests",location->data.i,kQuestType));
    const auto hh=HouseHandle(vm,house);
    HomeBoundScript estate;
    if (!house||!RuntimePlot(house->formID)||!hh||!vm->FindBoundObject(hh,"BYOHHouseScript",estate.Value)||
        !estate.Value||estate.Value->GetHandle()!=hh) return {};
    StewardPieceObservation found{};
    for (uint16_t room=1;room<=CityHouseBinding::StewardRoomCount;++room)
    {
        if (HomeArrayEntry(vm,estate,"RoomHoldingChests",room-1,61)!=chest) continue;
        auto* list=static_cast<BGSListForm*>(HomeArrayEntry(vm,building,"RoomMasterLists",room-1,0x5B));
        if (!list||list->iScriptAddedFormCount||!list->ArrayOfForms.data||
            list->ArrayOfForms.length>CityHouseBinding::StewardPartLimit) continue;
        for (uint16_t index=0;index<list->ArrayOfForms.length;++index)
        {
            if (list->ArrayOfForms[index]!=token) continue;
            NativeHomePurchase::StewardPiece e{house->formID,token->formID,room,index};
            StewardPieceBinding b;
            if (!ResolveStewardPiece(e,b)||b.Chest!=chest||b.Flag->f!=2.f||
                b.Marker->IsDisabled()||StewardTokenCount(b)!=0) continue;
            if (found.Piece.Plot) return {}; // ambiguous actual token binding
            found={e,chest->formID};
        }
    }
    return found;
}
// Pack only an existing bound original BYOHHouseScript, transferring the
// owning native smart-pointer reference just as the donor PackTrophyRef.
// No newly constructed script object or guessed form handle.
struct StewardCompletionArguments final:BSScript::IFunctionArguments
{
    BSScript::IVirtualMachine* Vm;
    uint64_t Handle;
    int32_t Room,Part;
    StewardCompletionArguments(BSScript::IVirtualMachine* vm,uint64_t handle,uint16_t room,uint32_t part):
        Vm(vm),Handle(handle),Room(room<=2?1:room-1),Part(static_cast<int32_t>(part)){}
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override
    {
        out.SetSize(3);
        if (!out.vars||out.size!=3||out.capacity<3) return false;
        HomeBoundScript object;
        if (!Vm->FindBoundObject(Handle,"BYOHHouseScript",object.Value)||
            !object.Value||object.Value->GetHandle()!=Handle) return false;
        uint64_t type{};
        std::memcpy(&type,reinterpret_cast<const uint8_t*>(object.Value)+0x08,sizeof(type));
        if (type<=BSScript::Variable::kMax||(type&1)) return false;
        out.vars[0].Clear();
        out.vars[0].type=static_cast<BSScript::Variable::Type>(type);
        out.vars[0].data.pObj=object.Value;object.Value=nullptr;
        out.vars[1].Set(Room);out.vars[2].Set(Part);
        return true;
    }
};

// Original trophy script binding. Resolve the real base's linked markers
// and the installed master's paired form lists, not a trophy object catalog.
void* HomePropertyForm(BSScript::IVirtualMachine* vm,HomeBoundScript& bound,const char* name,uint32_t type)
{
    BSScript::Variable value;
    return vm->GetPropertyValue(bound.Value,name,value)?HomeForm(vm,value,type):nullptr;
}
TESObjectREFR* TrophyLink(BSScript::IVirtualMachine* vm,TESObjectREFR* base,TESForm* keyword)
{
    const auto* address=s_trophyLinked.load(std::memory_order_acquire);
    if (!address||!base) return nullptr;
    return s_trophyLinkedLong.load(std::memory_order_acquire)?
        reinterpret_cast<TESObjectREFR*(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,TESObjectREFR*,TESForm*)>(const_cast<void*>(address))(vm,0,base,keyword):
        reinterpret_cast<TESObjectREFR*(__fastcall*)(TESObjectREFR*,TESForm*)>(const_cast<void*>(address))(base,keyword);
}
struct TrophyBinding
{
    BSScript::IVirtualMachine* Vm{};
    TESObjectREFR *Base{},*Build{},*Idle{};
    TESQuest* Master{};
    BGSListForm *RecipeList{},*PlaceList{};
    TESForm* Placed{};
    uint32_t Part{};
};
bool BindTrophyBase(uint32_t baseId,TrophyBinding& out)
{
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    if (!dlc||!dlc->IsLoaded()||dlc->IsLite()||!policy||
        !s_trophyLinked.load(std::memory_order_acquire)) return false;
    auto* base=Cast<TESObjectREFR>(TESForm::GetById(baseId));
    auto* cell=base?base->GetParentCellEx():nullptr;
    if (!base||base->IsDeleted()||base->IsTemporary()||!base->baseForm||
        static_cast<uint32_t>(base->baseForm->formType)!=40||!cell) return false;
    const auto local=cell->formID&0xFFFFFFu;
    const auto plot=CityHouseBinding::PlotByInteriorCell(local);
    if (!plot||dlc->GetFormId(local)!=cell->formID||
        ReadPlot(dlc->GetFormId(plot))!=NativeHomePurchase::State::Owned) return false;
    auto* master=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster)));
    const auto bh=policy->GetHandleForObject(61,base),mh=HouseHandle(vm,master);
    HomeBoundScript bench,building;
    if (!master||master->IsStopped()||!ExactHandle(policy,61,bh,base)||!mh||
        !vm->FindBoundObject(bh,"BYOHHouseTrophyBaseScript",bench.Value)||
        !bench.Value||bench.Value->GetHandle()!=bh||
        HomePropertyForm(vm,bench,"BYOHHouseBuilding",kQuestType)!=master||
        !vm->FindBoundObject(mh,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=mh) return false;
    auto* keyword=static_cast<TESForm*>(HomePropertyForm(vm,bench,"BYOHBuildingTrophyLink",4));
    if (!keyword) return false;
    auto* build=TrophyLink(vm,base,nullptr);
    auto* idle=TrophyLink(vm,base,keyword);
    if (!build||build==base||build->IsTemporary()||build->IsDeleted()||
        build->GetParentCellEx()!=cell||(idle&&(idle==base||idle==build||
        idle->IsTemporary()||idle->IsDeleted()||idle->GetParentCellEx()!=cell))) return false;
    auto* list=static_cast<BGSListForm*>(HomePropertyForm(vm,building,"BYOHHouseBuildingTrophyMasterList",0x5B));
    auto* placed=static_cast<BGSListForm*>(HomePropertyForm(vm,building,"BYOHHouseBuildingTrophyPlaceList",0x5B));
    if (!list||!placed||HomePropertyForm(vm,bench,"BYOHHouseBuildingTrophyMasterList",0x5B)!=list||
        list->iScriptAddedFormCount||placed->iScriptAddedFormCount||!list->ArrayOfForms.data||
        !placed->ArrayOfForms.data||!list->ArrayOfForms.length||list->ArrayOfForms.length>1024||
        list->ArrayOfForms.length!=placed->ArrayOfForms.length) return false;
    out={vm,base,build,idle,master,list,placed,nullptr,0};
    return true;
}
bool ResolveTrophy(const NativeHomePurchase::Trophy& e,TrophyBinding& out)
{
    TrophyBinding b;
    auto* token=TESForm::GetById(e.Token);
    if (!token||token->IsDeleted()||token->IsTemporary()||static_cast<uint32_t>(token->formType)!=32||
        !BindTrophyBase(e.Base,b)) return false;
    auto* vm=b.Vm;
    auto* master=b.Master;
    auto* list=b.RecipeList;
    auto* placed=b.PlaceList;
    auto* policy=vm->GetObjectHandlePolicy();
    if (!policy) return false;
    auto part=[&](TESForm* form)->std::optional<uint32_t>{
        if (!form||static_cast<uint32_t>(form->formType)!=32) return {};
        const auto h=policy->GetHandleForObject(32,form);
        HomeBoundScript recipe;
        if (!ExactHandle(policy,32,h,form)||
            !vm->FindBoundObject(h,"BYOHBuildingObjectTrophyScript",recipe.Value)||
            !recipe.Value||recipe.Value->GetHandle()!=h||
            HomePropertyForm(vm,recipe,"BYOHHouseBuilding",kQuestType)!=master) return {};
        BSScript::Variable value;
        if (!vm->GetPropertyValue(recipe.Value,"ID",value)||
            value.type!=BSScript::Variable::kInteger||value.data.i<0) return {};
        return static_cast<uint32_t>(value.data.i);
    };
    const auto wanted=part(token);
    if (!wanted) return false;
    // Original BuildTrophy selects the FIRST matching part ID, so a
    // different installed recipe with the same ID is not equivalent.
    for (uint32_t i=0;i<list->ArrayOfForms.length;++i)
    {
        auto* form=list->ArrayOfForms[i];
        const auto id=part(form);
        if (!id) return false;
        if (*id!=*wanted) continue;
        auto* placedForm=placed->ArrayOfForms[i];
        if (form!=token||!placedForm||placedForm->IsDeleted()||placedForm->IsTemporary()) return false;
        b.Placed=placedForm;b.Part=*wanted;out=b;
        return true;
    }
    return false;
}
bool TrophyAtMarker(TESObjectREFR* ref,TESObjectCELL* cell,const TrophyBinding& b)
{
    if (!ref||!ref->IsTemporary()||ref->IsDeleted()||!ref->baseForm||
        ref->GetParentCellEx()!=cell) return false;
    const float dx=ref->position.x-b.Build->position.x,dy=ref->position.y-b.Build->position.y,
        dz=ref->position.z-b.Build->position.z;
    return std::isfinite(dx)&&std::isfinite(dy)&&std::isfinite(dz)&&dx*dx+dy*dy+dz*dz<=256.f;
}
CityHouseBinding::TrophyState TrophyReadback(const TrophyBinding& b)
{
    using T=CityHouseBinding::TrophyState;
    auto* cell=b.Build->GetParentCellEx();
    if (!cell) return T::Unknown;
    if (!cell->IsAttached()) return T::Deferred;
    if (!cell->refData.refArray) return T::Unknown;
    uint32_t matching=0,other=0;
    // The dynamic placed trophy belongs to this ESS. Use the same
    // placement-marker readback as the inspected donor, never its FF ID.
    for (uint32_t i=0;i<cell->refData.capacity;++i)
    {
        auto* ref=cell->refData.refArray[i].Get();
        if (!TrophyAtMarker(ref,cell,b)) continue;
        for (uint32_t k=0;k<b.PlaceList->ArrayOfForms.length;++k)
            if (b.PlaceList->ArrayOfForms[k]==ref->baseForm)
            {
                if (ref->baseForm==b.Placed&&!ref->IsDisabled()) ++matching;
                else ++other;
                break;
            }
    }
    return CityHouseBinding::ClassifyTrophy(true,(b.Base->flags&(1u<<23))!=0,
        !b.Idle||!b.Idle->IsDisabled(),!b.Base->IsDisabled()&&(!b.Idle||b.Idle->IsDisabled()),matching,other);
}
bool HomeFrameIs(RewardFrame* frame,const char* script,const char* method,uint32_t argc)
{
    if (!frame||!frame->Parent||!frame->Function||frame->Function->GetParamCount()!=argc) return false;
    const auto* actualScript=frame->Function->GetObjectTypeName().AsAscii();
    const auto* actualMethod=frame->Function->GetName().AsAscii();
    return actualScript&&actualMethod&&!_stricmp(actualScript,script)&&!_stricmp(actualMethod,method);
}
// Resolve the actual installed original native recipe/list/holding
// container. No new FormID catalog, ambient master rewrite or ingredients.
struct BuildPieceBinding
{
    BSScript::IVirtualMachine* Vm{};
    uint64_t HouseHandle{},MasterHandle{};
    TESQuest *House{},*Master{};
    TESBoundObject* Token{};
    TESObjectREFR *Marker{},*Holding{};
    uint32_t Location{},Part{};
    bool InTrigger{};
    uint32_t Finish{},Start{};
    bool Structure{},Effects{},CanBuild{};
    uint64_t TokenHandle{};
    bool Remodel{},Remodeled{};
    bool Layout{};
    TESBoundObject* LayoutToken{};
    BGSListForm *LayoutRecipes{},*LayoutTokens{};
    TESBoundObject* OppositeBenchToken{};
    bool SavedCabinAddition{};
    bool StartRecorded{},FinishRecorded{}; // actual native per-room globals
};
std::optional<uint32_t> HomeInteger(BSScript::IVirtualMachine* vm,HomeBoundScript& bound,const char* name)
{
    BSScript::Variable value;
    if (!vm->GetPropertyValue(bound.Value,name,value)||value.type!=BSScript::Variable::kInteger||value.data.i<0) return {};
    return static_cast<uint32_t>(value.data.i);
}
std::optional<bool> HomeBoolean(BSScript::IVirtualMachine* vm,HomeBoundScript& bound,const char* name)
{
    BSScript::Variable value;
    if (!vm->GetPropertyValue(bound.Value,name,value)||value.type!=BSScript::Variable::kBoolean) return {};
    return value.data.b;
}
std::optional<float> ReadHomeRoomFlag(BSScript::IVirtualMachine* vm,HomeBoundScript& estate,
    const char* property,uint32_t index)
{
    auto* list=static_cast<BGSListForm*>(HomePropertyForm(vm,estate,property,0x5B));
    if (!list||list->iScriptAddedFormCount||!list->ArrayOfForms.data||
        list->ArrayOfForms.length>1024||index>=list->ArrayOfForms.length) return {};
    auto* form=list->ArrayOfForms[index];
    if (!form||static_cast<uint32_t>(form->formType)!=9||form->IsDeleted()||form->IsTemporary()) return {};
    return static_cast<TESGlobal*>(form)->f;
}
bool ResolveBuildPiece(const NativeHomePurchase::BuildPiece& e,BuildPieceBinding& out,bool storage)
{
    const auto* plot=RuntimePlot(e.Plot);
    if (!plot||!CityHouseBinding::ValidBuildPiece(plot->Quest,e.Slot,e.Index)||
        ReadPlot(e.Plot)!=NativeHomePurchase::State::Owned) return false;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    if (!dlc||!dlc->IsLoaded()||!policy) return false;
    auto* master=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster)));
    auto* house=Cast<TESQuest>(TESForm::GetById(e.Plot));
    auto* token=Cast<TESBoundObject>(TESForm::GetById(e.Token));
    const auto hh=HouseHandle(vm,house),mh=HouseHandle(vm,master);
    const auto th=token?policy->GetHandleForObject(32,token):0;
    HomeBoundScript estate,building,recipe;
    const bool structure=CityHouseBinding::UsesBuildMaster(e.Slot);
    const bool layoutChoice=e.Slot==CityHouseBinding::LayoutSlot;
    const bool benchChoice=e.Slot==CityHouseBinding::BenchSlot;
    const bool remodel=e.Slot==CityHouseBinding::RemodelSlot;
    const bool interior=e.Slot&&!structure&&!remodel;
    const auto* recipeScript=remodel?"BYOHBuildingRemodelEntryScript":structure?"BYOHBuildingObjectScript":
        interior?"BYOHBuildingObjectInteriorScript":"BYOHBuildingObjectExteriorScript";
    if (!master||master->IsStopped()||!hh||!mh||!token||static_cast<uint32_t>(token->formType)!=32||
        !ExactHandle(policy,32,th,token)||
        !vm->FindBoundObject(hh,"BYOHHouseScript",estate.Value)||!estate.Value||estate.Value->GetHandle()!=hh||
        !vm->FindBoundObject(mh,"BYOHHouseBuildingScript",building.Value)||!building.Value||building.Value->GetHandle()!=mh||
        !vm->FindBoundObject(th,recipeScript,recipe.Value)||!recipe.Value||recipe.Value->GetHandle()!=th||
        HomePropertyForm(vm,recipe,"myself",32)!=token||
        HomePropertyForm(vm,recipe,"BYOHHouseBuilding",kQuestType)!=master) return false;
    uint32_t location=UINT32_MAX;
    for (uint32_t i=0;i<CityHouseBinding::Plots.size();++i)
        if (HomeArrayEntry(vm,building,"HouseQuests",i,kQuestType)==house)
        {if (location!=UINT32_MAX) return false;location=i;}
    const auto part=HomeInteger(vm,recipe,"ID");
    if (location==UINT32_MAX||!part) return false;
    auto* list=static_cast<BGSListForm*>(interior?
        HomeArrayEntry(vm,building,"RoomMasterLists",e.Slot-1,0x5B):
        HomePropertyForm(vm,building,structure?"BuildingMasterList":"ExteriorMasterList",0x5B));
    if (!remodel&&(!list||list->iScriptAddedFormCount||!list->ArrayOfForms.data||
        list->ArrayOfForms.length>1024||e.Index>=list->ArrayOfForms.length||
        list->ArrayOfForms[e.Index]!=token)) return false;
    TESObjectREFR* marker=nullptr;
    uint32_t finish=0,start=0;
    bool effects=false,canBuild=false,remodeled=false,savedCabinAddition=false;
    bool startRecorded=false,finishRecorded=false;
    TESBoundObject* layoutToken=nullptr;
    BGSListForm *layoutRecipes=nullptr,*layoutTokens=nullptr;
    TESBoundObject* oppositeBenchToken=nullptr;
    if (remodel)
    {
        const auto last=HomeInteger(vm,estate,"Room1MaxIndex");
        const auto done=HomeBoolean(vm,estate,"bRoom1Remodeled");
        const auto oldBench=HomeInteger(vm,estate,"Room1WorkbenchIndex");
        const auto newBench=HomeInteger(vm,estate,"Room1BWorkbenchIndex");
        if (!last||*last!=e.Index||!done||!oldBench||!newBench||*oldBench==*newBench||
            *part<1||*part>3) return false;
        marker=static_cast<TESObjectREFR*>(HomeArrayEntry(vm,estate,"EnableList",*last,61));
        auto* benchA=static_cast<TESObjectREFR*>(HomeArrayEntry(vm,estate,"EnableList",*oldBench,61));
        auto* benchB=static_cast<TESObjectREFR*>(HomeArrayEntry(vm,estate,"EnableList",*newBench,61));
        if (!marker||!benchA||!benchB||marker->IsDeleted()||marker->IsTemporary()||
            benchA->IsDeleted()||benchA->IsTemporary()||benchB->IsDeleted()||benchB->IsTemporary()) return false;
        remodeled=*done;
        effects=marker->IsDisabled()&&benchA->IsDisabled();
        canBuild=house->IsStageReached(CityHouseBinding::FinishStage(1))&&!marker->IsDisabled();
        // The last original exterior disable is the terminal observed
        // operation. A later legitimate toggle of bench B is not undone.
    }
    else if (structure)
    {
        const auto f=HomeInteger(vm,recipe,"finishRoomID"),s=HomeInteger(vm,recipe,"startRoomID");
        const auto layout=HomeBoolean(vm,recipe,"bDisableAdditionLayouts");
        if (!f||!s||*f>12||*s>12||!layout||*layout!=layoutChoice) return false;
        if (layoutChoice)
        {
            // The original master replaces a layout recipe with its paired
            // saved TOKEN. Never add the crafted recipe again on this path.
            if (*f||*s) return false;
            layoutRecipes=static_cast<BGSListForm*>(HomePropertyForm(vm,building,"BYOHHouseBuildingAdditionLayoutList",0x5B));
            layoutTokens=static_cast<BGSListForm*>(HomePropertyForm(vm,building,"BYOHHouseBuildingAdditionLayoutTOKENList",0x5B));
            if (!layoutRecipes||!layoutTokens||layoutRecipes->iScriptAddedFormCount||layoutTokens->iScriptAddedFormCount||
                !layoutRecipes->ArrayOfForms.data||!layoutTokens->ArrayOfForms.data||
                !layoutRecipes->ArrayOfForms.length||layoutRecipes->ArrayOfForms.length>1024||
                layoutRecipes->ArrayOfForms.length!=layoutTokens->ArrayOfForms.length) return false;
            for (uint32_t i=0;i<layoutRecipes->ArrayOfForms.length;++i)
                if (layoutRecipes->ArrayOfForms[i]==token)
                {
                    if (layoutToken) return false;
                    layoutToken=Cast<TESBoundObject>(layoutTokens->ArrayOfForms[i]);
                }
            if (!layoutToken||static_cast<uint32_t>(layoutToken->formType)!=32) return false;
        }
        // A reciprocal bench recipe must identify exactly one opposite
        // native recipe; do not generalize arbitrary RemoveItem effects.
        for (const auto* name:{"RemoveItem","RemoveItem2"})
        {
            BSScript::Variable value;
            if (!vm->GetPropertyValue(recipe.Value,name,value)) return false;
            if (!value.GetObject()) continue;
            const auto* removed=static_cast<TESForm*>(HomeForm(vm,value,32));
            if (!removed||removed==token) return false;
            if (benchChoice)
            {
                if (oppositeBenchToken) return false;
                oppositeBenchToken=Cast<TESBoundObject>(const_cast<TESForm*>(removed));
                if (!oppositeBenchToken) return false;
            }
            else
            {
                if (!layoutChoice) return false;
                bool listed=false;
                for (uint32_t i=0;i<layoutRecipes->ArrayOfForms.length;++i)
                    if (layoutRecipes->ArrayOfForms[i]==removed||layoutTokens->ArrayOfForms[i]==removed) listed=true;
                if (!listed) return false;
            }
        }
        uint32_t oppositeIndex=UINT32_MAX;
        if (benchChoice)
        {
            if (*f||*s||!oppositeBenchToken) return false;
            for (uint32_t i=0;i<list->ArrayOfForms.length;++i)
                if (list->ArrayOfForms[i]==oppositeBenchToken)
                {if (oppositeIndex!=UINT32_MAX) return false;oppositeIndex=i;}
            const auto oh=policy->GetHandleForObject(32,oppositeBenchToken);
            HomeBoundScript other;
            if (oppositeIndex==UINT32_MAX||!ExactHandle(policy,32,oh,oppositeBenchToken)||
                !vm->FindBoundObject(oh,"BYOHBuildingObjectScript",other.Value)||!other.Value||
                other.Value->GetHandle()!=oh||HomePropertyForm(vm,other,"myself",32)!=oppositeBenchToken||
                HomePropertyForm(vm,other,"BYOHHouseBuilding",kQuestType)!=master||
                HomeInteger(vm,other,"finishRoomID")!=0u||HomeInteger(vm,other,"startRoomID")!=0u||
                HomeBoolean(vm,other,"bDisableAdditionLayouts")!=false) return false;
            BSScript::Variable first,second;
            if (!vm->GetPropertyValue(other.Value,"RemoveItem",first)||
                !vm->GetPropertyValue(other.Value,"RemoveItem2",second)||
                !((HomeForm(vm,first,32)==token&&!second.GetObject())||
                  (HomeForm(vm,second,32)==token&&!first.GetObject()))) return false;
        }
        finish=*f;start=*s;
        // Stage 130 only means that SOME room was started. Read the
        // original room-specific globals, including the small-house A
        // index, instead of treating a different room as confirmation.
        if(start)
        {
            const auto flag=ReadHomeRoomFlag(vm,estate,"RoomStartedFlags",CityHouseBinding::StructureRoomFlagIndex(start));
            if(!flag||(*flag!=0.f&&!CityHouseBinding::RoomStarted(*flag)))return false;
            startRecorded=CityHouseBinding::RoomStarted(*flag);
        }
        if(finish)
        {
            const auto flag=ReadHomeRoomFlag(vm,estate,"RoomDoneFlags",CityHouseBinding::StructureRoomFlagIndex(finish));
            if(!flag||(*flag!=0.f&&!CityHouseBinding::RoomFinished(*flag)))return false;
            finishRecorded=CityHouseBinding::RoomFinished(*flag);
        }
        bool all=true,missingEnable=false,hasDisable=false;
        TESObjectREFR *benchEnable=nullptr,*benchDisable=nullptr,*otherEnable=nullptr,*otherDisable=nullptr;
        for (const auto* name:{"EnableList","EnableList2","EnableList3","EnableList4","DisableList","DisableList2"})
        {
            // Validate the actual array and index; None is a legitimate
            // optional entry, unlike an unresolved non-null native ref.
            BSScript::Variable array;
            if (!vm->GetPropertyValue(estate.Value,name,array)||array.type<=BSScript::Variable::kMax||
                !(array.type&1)||!array.data.pObj) return false;
            const auto* bytes=reinterpret_cast<const uint8_t*>(array.data.pObj);
            uint32_t size{};std::memcpy(&size,bytes+0x10,sizeof(size));
            if (size>1024||e.Index>=size) return false;
            const auto* entries=reinterpret_cast<const BSScript::Variable*>(bytes+0x20);
            if (benchChoice)
            {
                if (oppositeIndex>=size) return false;
                const auto& other=entries[oppositeIndex];
                if (other.GetObject())
                {
                    auto* ref=static_cast<TESObjectREFR*>(HomeForm(vm,other,61));
                    auto*& dest=name[0]=='D'?otherDisable:otherEnable;
                    if (!ref||dest) return false;
                    dest=ref;
                }
            }
            const auto& value=entries[e.Index];
            if (!value.GetObject()) continue;
            auto* ref=static_cast<TESObjectREFR*>(HomeForm(vm,value,61));
            if (!ref||ref->IsDeleted()||ref->IsTemporary()) return false;
            const bool disable=name[0]=='D';
            hasDisable|=disable;
            if (benchChoice)
            {
                auto*& dest=disable?benchDisable:benchEnable;
                if (dest) return false;
                dest=ref;
            }
            if (!disable&&!marker) marker=ref;
            if (ref->IsDisabled()!=disable) all=false;
            if (!disable&&ref->IsDisabled()) missingEnable=true;
        }
        if (benchChoice)
        {
            // Exact inverse enable/disable of one real interior workbench.
            // No inference from unrelated geometry or recipe display names.
            if (benchEnable==benchDisable||benchEnable!=otherDisable||benchDisable!=otherEnable||
                (benchEnable&&benchDisable)) return false;
            marker=benchEnable?benchEnable:benchDisable;
            if (!marker->baseForm||static_cast<uint32_t>(marker->baseForm->formType)!=40) return false;
            const auto bh=policy->GetHandleForObject(61,marker);
            HomeBoundScript bench;
            if (!ExactHandle(policy,61,bh,marker)||!vm->FindBoundObject(bh,"BYOHWorkbenchScript",bench.Value)||
                !bench.Value||bench.Value->GetHandle()!=bh||
                HomePropertyForm(vm,bench,"BYOHHouseBuilding",kQuestType)!=master) return false;
            const auto room=HomeInteger(vm,bench,"roomID");
            if (!room||!*room||*room>12||!house->IsStageReached(CityHouseBinding::FinishStage(*room))) return false;
        }
        if (!marker) return false;
        effects=all;
        canBuild=missingEnable;
        // The original house script has one initial cabin exterior up
        // through Room1MaxIndex; RemodelEntryRoom disables that range.
        // Only a purely additive non-start/non-finish part in a known
        // already-started, unremodeled cabin can be added from saved
        // facts without inventing a recipe order or changing a wing.
        if (!layoutChoice&&!benchChoice&&!hasDisable&&!finish&&!start)
        {
            const auto last=HomeInteger(vm,estate,"Room1MaxIndex");
            const auto changed=HomeBoolean(vm,estate,"bRoom1Remodeled");
            const auto started=ReadHomeRoomFlag(vm,estate,"RoomStartedFlags",0);
            savedCabinAddition=last&&e.Index<=*last&&changed&&!*changed&&
                started&&*started==1.f&&house->IsStageReached(130);
        }
    }
    else
    {
        marker=static_cast<TESObjectREFR*>(HomeArrayEntry(vm,estate,
            interior?StewardEnableList(e.Slot):"ExteriorEnableList",e.Index,61));
        if (!marker||marker->IsDeleted()||marker->IsTemporary()) return false;
    }
    if (e.Slot==1||e.Slot==2)
    {
        const auto remodeled=HomeBoolean(vm,estate,"bRoom1Remodeled");
        if (!remodeled||*remodeled!=(e.Slot==2)) return false;
    }
    out={vm,hh,mh,house,master,token,marker,nullptr,location,*part,false,
        finish,start,structure,effects,canBuild,th,remodel,remodeled,layoutChoice,layoutToken,layoutRecipes,layoutTokens,oppositeBenchToken,savedCabinAddition,startRecorded,finishRecorded};
    if (!storage) return true;
    if (structure)
    {
        const auto busy=HomeBoolean(vm,building,"bBuildHousePart");
        // This is an original script variable, not an automatic property.
        // It need not be exposed by GetPropertyValue; if readable, respect it.
        if (busy&&*busy) return false;
    }
    // The target interior must actually exist in this ESS before its
    // furniture is replayed. Native room flags, not a synthetic stage.
    if (interior)
    {
        auto* done=StewardFlag(e.Plot,e.Slot);
        if (!done||done->f<1.f||done->f>3.f) return false;
    }
    auto* holding=static_cast<TESObjectREFR*>(interior?
        HomeArrayEntry(vm,estate,"RoomHoldingChests",e.Slot-1,61):
        HomePropertyForm(vm,estate,"HouseHoldingChest",61));
    if (!holding||holding->IsDeleted()||holding->IsTemporary()||!holding->baseForm||
        holding->baseForm->formType!=FormType::Container) return false;
    // Match the exact original crafting trigger by its real HoldingContainer
    // property. For an interior, read the installed InteriorSwapTriggers
    // array; do not infer a player's room from stale ambient selection.
    std::optional<bool> active;
    auto inspect=[&](TESObjectREFR* trigger)->bool
    {
        if (!trigger||trigger->IsDeleted()||trigger->IsTemporary()) return true;
        const auto h=policy->GetHandleForObject(61,trigger);
        HomeBoundScript bound;
        if (!ExactHandle(policy,61,h,trigger)||
            !vm->FindBoundObject(h,"BYOHHouseCraftingTriggerScript",bound.Value)||
            !bound.Value||bound.Value->GetHandle()!=h) return true;
        if (HomePropertyForm(vm,bound,"HoldingContainer",61)!=holding) return true;
        if (active||HomePropertyForm(vm,bound,"BYOHHouseBuilding",kQuestType)!=master) return false;
        active=HomeBoolean(vm,bound,"bPlayerInTrigger");
        return active.has_value();
    };
    if (!interior)
    {
        if (!inspect(static_cast<TESObjectREFR*>(HomePropertyForm(vm,estate,"HouseCraftingTrigger",61)))) return false;
    }
    else
    {
        BSScript::Variable triggers;
        if (!vm->GetPropertyValue(estate.Value,"InteriorSwapTriggers",triggers)||
            triggers.type<=BSScript::Variable::kMax||!(triggers.type&1)||!triggers.data.pObj) return false;
        const auto* bytes=reinterpret_cast<const uint8_t*>(triggers.data.pObj);
        uint32_t size{};std::memcpy(&size,bytes+0x10,sizeof(size));
        if (!size||size>128) return false;
        const auto* entries=reinterpret_cast<const BSScript::Variable*>(bytes+0x20);
        for (uint32_t i=0;i<size;++i)
            if (!inspect(static_cast<TESObjectREFR*>(HomeForm(vm,entries[i],61)))) return false;
    }
    const auto busy=HomeBoolean(vm,building,"bCraftingTriggerBusy");
    if (!active||!busy||*busy) return false;
    out.Holding=holding;out.InTrigger=*active;
    return true;
}
std::optional<int64_t> BuildCount(TESObjectREFR* holder,TESBoundObject* token)
{
    if (!holder||!token||!holder->GetContainer()) return {};
    const auto* changes=holder->GetContainerChanges();
    if (!changes||!changes->entries) return {};
    const auto n=holder->GetItemCountInInventory(token);
    return n>=0?std::optional<int64_t>{n}:std::nullopt;
}
std::optional<int64_t> BuildTokenCount(const BuildPieceBinding& b,TESBoundObject* token)
{
    const auto chest=BuildCount(b.Holding,token);
    if (!chest) return {};
    if (!b.InTrigger) return chest;
    const auto player=BuildCount(PlayerCharacter::Get(),token);
    if (!player) return {};
    return *chest+*player;
}
std::optional<int64_t> BuildTokens(const BuildPieceBinding& b)
{
    return BuildTokenCount(b,b.Layout?b.LayoutToken:b.Token);
}
bool StructureStages(const BuildPieceBinding& b)
{
    return b.House&&b.House->IsStageReached(120)&&
        (!b.Start||(b.StartRecorded&&b.House->IsStageReached(130)))&&
        (!b.Finish||(b.FinishRecorded&&b.House->IsStageReached(CityHouseBinding::FinishStage(b.Finish))));
}
CityHouseBinding::BuildState BuildReadback(const BuildPieceBinding& b,int64_t tokens)
{
    if (b.OppositeBenchToken)
    {
        const auto opposite=BuildTokenCount(b,b.OppositeBenchToken);
        return CityHouseBinding::ClassifyBench(b.Effects,tokens,opposite.value_or(-1));
    }
    if (b.Layout) return CityHouseBinding::ClassifyLayout(b.Effects&&StructureStages(b),tokens);
    if (b.Remodel) return CityHouseBinding::ClassifyRemodel(b.Remodeled,b.Effects,b.CanBuild,tokens);
    if (!b.Structure) return CityHouseBinding::ClassifyBuildPiece(b.Marker->IsDisabled(),tokens);
    const bool transitionRecorded=b.StartRecorded||b.FinishRecorded||
        (b.Finish&&b.House->IsStageReached(CityHouseBinding::FinishStage(b.Finish)));
    return CityHouseBinding::ClassifyStructure(b.Effects,StructureStages(b),b.CanBuild,
        transitionRecorded,tokens,b.Start||b.Finish);
}
// The original layout method disables the entire layout range and removes
// both native lists from the holder AND player. It may fill an absent
// choice only when the actual destination has no selected layout, no
// started wing and no token in either inventory. Do not treat unreadable
// data as empty or use the method to resolve competing saved choices.
bool EmptySavedLayout(const NativeHomePurchase::BuildPiece& e,const BuildPieceBinding& b)
{
    if (!b.Layout||!b.House||!b.House->IsStageReached(CityHouseBinding::FinishStage(2))||
        !b.LayoutRecipes||!b.LayoutTokens) return false;
    HomeBoundScript estate;
    if (!b.Vm->FindBoundObject(b.HouseHandle,"BYOHHouseScript",estate.Value)||
        !estate.Value||estate.Value->GetHandle()!=b.HouseHandle) return false;
    const auto first=HomeInteger(b.Vm,estate,"AdditionLayoutIndexMin");
    const auto last=HomeInteger(b.Vm,estate,"AdditionLayoutIndexMax");
    if (!first||!last||*first>*last||*last>=1024||e.Index<*first||e.Index>*last) return false;
    for (uint32_t i=*first;i<=*last;++i)
    {
        const auto* marker=static_cast<TESObjectREFR*>(HomeArrayEntry(b.Vm,estate,"EnableList",i,61));
        if (!marker||marker->IsDeleted()||marker->IsTemporary()||!marker->IsDisabled()) return false;
    }
    // The original IsHouseComplete uses addition room IDs 3..11;
    // 12 is basement, not a wing.
    for (uint32_t room=3;room<12;++room)
    {
        const auto started=ReadHomeRoomFlag(b.Vm,estate,"RoomStartedFlags",room);
        const auto done=ReadHomeRoomFlag(b.Vm,estate,"RoomDoneFlags",room);
        if (!started||!done||*started!=0.f||*done!=0.f) return false;
    }
    for (auto* list:{b.LayoutRecipes,b.LayoutTokens})
        for (uint32_t i=0;i<list->ArrayOfForms.length;++i)
        {
            auto* token=Cast<TESBoundObject>(list->ArrayOfForms[i]);
            const auto held=BuildCount(b.Holding,token);
            const auto carried=BuildCount(PlayerCharacter::Get(),token);
            if (!held||!carried||*held||*carried) return false;
        }
    return true;
}
CityHouseBinding::BuildState BuildReadbackFor(const NativeHomePurchase::BuildPiece& e,
    const BuildPieceBinding& b,int64_t tokens,bool recovery)
{
    using namespace CityHouseBinding;
    const auto native=BuildReadback(b,tokens);
    if (!recovery||native!=BuildState::Ready) return native;
    if (e.Slot==StructureSlot) return ClassifySavedStructure(native,b.SavedCabinAddition);
    if (e.Slot==LayoutSlot) return ClassifySavedLayout(native,EmptySavedLayout(e,b));
    return e.Slot<=StewardRoomCount?native:BuildState::Conflict;
}
// Capture after the native master has performed all lower effects,
// native room stages, style, adoption scheduling and achievements, just
// before its original UpdateLogCount completes.
NativeHomePurchase::BuildPiece ObserveStructure(const void* function,void* argument)
{
    if (!argument||function!=s_stewardSetValueNative.load(std::memory_order_acquire)||
        !NativeHomePurchase::ShareEnabled()||!World::Exists()||World::Get().IsLoadingSave()) return {};
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* native=stack?stack->Top:nullptr;
    auto* update=native?native->Previous:nullptr;
    auto* master=update?update->Previous:nullptr;
    auto* source=master?master->Previous:nullptr;
    if (!HomeFrameIs(update,"BYOHHouseBuildingScript","UpdateLogCount",0)||
        !HomeFrameIs(master,"BYOHHouseBuildingScript","BuildHousePart",6)||
        !HomeFrameIs(source,"BYOHBuildingObjectScript","OnContainerChanged",2)||
        native->Parent!=update->Parent||update->Parent!=master->Parent||master->Parent!=source->Parent) return {};
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if (!vm||!dlc||!dlc->IsLoaded()||!PlayerCharacter::Get()) return {};
    auto* q=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster)));
    const auto* location=HomeFrameArg(master,0);
    const auto* part=HomeFrameArg(master,1);
    const auto* form=HomeFrameArg(master,2);
    const auto* finish=HomeFrameArg(master,3);
    const auto* start=HomeFrameArg(master,4);
    const auto* layout=HomeFrameArg(master,5);
    const auto* target=HomeFrameArg(source,0);
    const auto* old=HomeFrameArg(source,1);
    auto* token=form?static_cast<TESForm*>(HomeForm(vm,*form,32)):nullptr;
    if (!q||HomeForm(vm,update->Self,kQuestType)!=q||HomeForm(vm,master->Self,kQuestType)!=q||
        !token||HomeForm(vm,source->Self,32)!=token||
        !target||HomeForm(vm,*target,static_cast<uint32_t>(Actor::Type))!=PlayerCharacter::Get()||
        !old||old->GetObject()||!location||location->type!=BSScript::Variable::kInteger||
        location->data.i<0||location->data.i>=static_cast<int32_t>(CityHouseBinding::Plots.size())||
        !part||part->type!=BSScript::Variable::kInteger||part->data.i<0||
        !finish||finish->type!=BSScript::Variable::kInteger||finish->data.i<0||finish->data.i>12||
        !start||start->type!=BSScript::Variable::kInteger||start->data.i<0||start->data.i>12||
        !layout||layout->type!=BSScript::Variable::kBoolean) return {};
    const auto mh=HouseHandle(vm,q);
    HomeBoundScript building;
    if (!mh||!vm->FindBoundObject(mh,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=mh) return {};
    auto* house=static_cast<TESQuest*>(HomeArrayEntry(vm,building,"HouseQuests",location->data.i,kQuestType));
    auto* list=static_cast<BGSListForm*>(HomePropertyForm(vm,building,"BuildingMasterList",0x5B));
    if (!house||!RuntimePlot(house->formID)||!list||list->iScriptAddedFormCount||
        !list->ArrayOfForms.data||list->ArrayOfForms.length>1024) return {};
    for (uint16_t i=0;i<list->ArrayOfForms.length;++i)
    {
        if (list->ArrayOfForms[i]!=token) continue;
        NativeHomePurchase::BuildPiece e{house->formID,token->formID,
            layout->data.b?CityHouseBinding::LayoutSlot:CityHouseBinding::StructureSlot,i};
        BuildPieceBinding b;
        if (!ResolveBuildPiece(e,b,false))
        {
            if (layout->data.b) return {};
            e.Slot=CityHouseBinding::BenchSlot;
            if (!ResolveBuildPiece(e,b,false)) return {};
        }
        if (b.Location!=static_cast<uint32_t>(location->data.i)||
            b.Part!=static_cast<uint32_t>(part->data.i)||b.Finish!=static_cast<uint32_t>(finish->data.i)||
            b.Start!=static_cast<uint32_t>(start->data.i)||!b.Effects||!StructureStages(b)) return {};
        return e;
    }
    return {};
}
struct StructureArguments final:BSScript::IFunctionArguments
{
    BSScript::IVirtualMachine* Vm;
    uint64_t TokenHandle;
    int32_t Location,Part,Finish,Start;
    bool Layout;
    explicit StructureArguments(const BuildPieceBinding& b):
        Vm(b.Vm),TokenHandle(b.TokenHandle),Location(static_cast<int32_t>(b.Location)),
        Part(static_cast<int32_t>(b.Part)),Finish(static_cast<int32_t>(b.Finish)),Start(static_cast<int32_t>(b.Start)),Layout(b.Layout){}
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override
    {
        out.SetSize(6);
        if (!out.vars||out.size!=6||out.capacity<6) return false;
        // Pass the actual native recipe object (the original master's fast
        // form lookup), not a guessed ID-only selection of an earlier item.
        HomeBoundScript bound;
        if (!Vm->FindBoundObject(TokenHandle,"BYOHBuildingObjectScript",bound.Value)||
            !bound.Value||bound.Value->GetHandle()!=TokenHandle) return false;
        uint64_t type{};
        std::memcpy(&type,reinterpret_cast<const uint8_t*>(bound.Value)+0x08,sizeof(type));
        if (type<=BSScript::Variable::kMax||(type&1)) return false;
        out.vars[0].Set(Location);out.vars[1].Set(Part);
        out.vars[2].Clear();
        out.vars[2].type=static_cast<BSScript::Variable::Type>(type);
        out.vars[2].data.pObj=bound.Value;bound.Value=nullptr;
        out.vars[3].Set(Finish);out.vars[4].Set(Start);out.vars[5].Set(Layout);
        return true;
    }
};
// Observe the last original exterior DisableNoWait, after the native
// MoveEntryRoomFurniture (including chest contents), flags and benches.
NativeHomePurchase::BuildPiece ObserveRemodel(const void* function,void* argument)
{
    if (!argument||function!=s_buildDisableNative.load(std::memory_order_acquire)||
        !NativeHomePurchase::ShareEnabled()||!World::Exists()||World::Get().IsLoadingSave()) return {};
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* native=stack?stack->Top:nullptr;
    auto* house=native?native->Previous:nullptr;
    auto* master=house?house->Previous:nullptr;
    auto* source=master?master->Previous:nullptr;
    if (!HomeFrameIs(house,"BYOHHouseScript","RemodelEntryRoom",1)||
        !HomeFrameIs(master,"BYOHHouseBuildingScript","RemodelEntryRoom",2)||
        !HomeFrameIs(source,"BYOHBuildingRemodelEntryScript","OnContainerChanged",2)||
        native->Parent!=house->Parent||house->Parent!=master->Parent||master->Parent!=source->Parent) return {};
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    if (!vm||!PlayerCharacter::Get()) return {};
    auto* quest=static_cast<TESQuest*>(HomeForm(vm,house->Self,kQuestType));
    auto* token=static_cast<TESForm*>(HomeForm(vm,source->Self,32));
    auto* marker=static_cast<TESObjectREFR*>(HomeForm(vm,native->Self,61));
    const auto* target=HomeFrameArg(source,0);
    const auto* old=HomeFrameArg(source,1);
    const auto* part=HomeFrameArg(house,0);
    const auto* masterPart=HomeFrameArg(master,1);
    const auto* loc=HomeFrameArg(master,0);
    if (!quest||!token||!marker||!target||
        HomeForm(vm,*target,static_cast<uint32_t>(Actor::Type))!=PlayerCharacter::Get()||
        !old||old->GetObject()||!part||part->type!=BSScript::Variable::kInteger||
        part->data.i<1||part->data.i>3||!masterPart||masterPart->type!=BSScript::Variable::kInteger||
        masterPart->data.i!=part->data.i||!loc||loc->type!=BSScript::Variable::kInteger||loc->data.i<0) return {};
    const auto h=HouseHandle(vm,quest);
    HomeBoundScript estate;
    if (!h||!vm->FindBoundObject(h,"BYOHHouseScript",estate.Value)||
        !estate.Value||estate.Value->GetHandle()!=h) return {};
    const auto last=HomeInteger(vm,estate,"Room1MaxIndex");
    if (!last||*last>=1024) return {};
    NativeHomePurchase::BuildPiece e{quest->formID,token->formID,CityHouseBinding::RemodelSlot,static_cast<uint16_t>(*last)};
    BuildPieceBinding b;
    if (!ResolveBuildPiece(e,b,false)||!b.Remodeled||b.Marker!=marker||
        b.Master!=HomeForm(vm,master->Self,kQuestType)||b.Location!=static_cast<uint32_t>(loc->data.i)||
        b.Part!=static_cast<uint32_t>(part->data.i)) return {};
    return e;
}
// Capture the exact lower call with explicit native index and room variant.
// The original crafted token's OnContainerChanged must be the origin;
// replaying the lower method or steward furnishing cannot echo a build.
NativeHomePurchase::BuildPiece ObserveBuildPiece(const void* function,void* argument)
{
    if (!argument||function!=s_buildEnableNative.load(std::memory_order_acquire)||
        !NativeHomePurchase::ShareEnabled()||!World::Exists()||World::Get().IsLoadingSave()) return {};
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* native=stack?stack->Top:nullptr;
    auto* house=native?native->Previous:nullptr;
    auto* master=house?house->Previous:nullptr;
    auto* source=master?master->Previous:nullptr;
    const bool interior=HomeFrameIs(house,"BYOHHouseScript","BuildHouseInteriorPart",3);
    const auto* method=interior?"BuildHouseInteriorPart":"BuildHouseExteriorPart";
    if ((!interior&&!HomeFrameIs(house,"BYOHHouseScript",method,1))||
        !HomeFrameIs(master,"BYOHHouseBuildingScript",method,interior?4:3)||
        !HomeFrameIs(source,interior?"BYOHBuildingObjectInteriorScript":"BYOHBuildingObjectExteriorScript","OnContainerChanged",2)||
        native->Parent!=house->Parent||house->Parent!=master->Parent||master->Parent!=source->Parent) return {};
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    if (!vm||!PlayerCharacter::Get()) return {};
    const auto* loc=HomeFrameArg(master,0);
    const auto* part=HomeFrameArg(master,1);
    const auto* item=HomeFrameArg(master,2);
    const auto* target=HomeFrameArg(source,0);
    const auto* old=HomeFrameArg(source,1);
    const auto* index=HomeFrameArg(house,interior?2:0);
    auto* token=item?static_cast<TESForm*>(HomeForm(vm,*item,32)):nullptr;
    auto* quest=static_cast<TESQuest*>(HomeForm(vm,house->Self,kQuestType));
    auto* marker=static_cast<TESObjectREFR*>(HomeForm(vm,native->Self,61));
    if (!quest||!token||!marker||!marker->IsDisabled()||
        HomeForm(vm,source->Self,32)!=token||
        !target||HomeForm(vm,*target,static_cast<uint32_t>(Actor::Type))!=PlayerCharacter::Get()||
        !old||old->GetObject()||!loc||loc->type!=BSScript::Variable::kInteger||loc->data.i<0||
        !part||part->type!=BSScript::Variable::kInteger||part->data.i<0||
        !index||index->type!=BSScript::Variable::kInteger||index->data.i<0||index->data.i>=128) return {};
    uint16_t slot=0;
    if (interior)
    {
        const auto* room=HomeFrameArg(house,0);
        const auto* variant=HomeFrameArg(house,1);
        const auto* masterRoom=HomeFrameArg(master,3);
        if (!room||room->type!=BSScript::Variable::kInteger||room->data.i<1||room->data.i>12||
            !masterRoom||masterRoom->type!=BSScript::Variable::kInteger||masterRoom->data.i!=room->data.i) return {};
        slot=static_cast<uint16_t>(room->data.i+1);
        if (room->data.i==1)
        {
            if (!variant||variant->type!=BSScript::Variable::kString||!variant->data.s) return {};
            if (!std::strcmp(variant->data.s,"A")) slot=1;
            else if (!std::strcmp(variant->data.s,"B")) slot=2;
            else return {};
        }
    }
    NativeHomePurchase::BuildPiece e{quest->formID,token->formID,slot,static_cast<uint16_t>(index->data.i)};
    BuildPieceBinding b;
    if (!ResolveBuildPiece(e,b,false)||b.Marker!=marker||
        b.Master!=HomeForm(vm,master->Self,kQuestType)||b.Location!=static_cast<uint32_t>(loc->data.i)||
        b.Part!=static_cast<uint32_t>(part->data.i)) return {};
    return e;
}
struct BuildPieceArguments final:BSScript::IFunctionArguments
{
    uint16_t Slot,Index;
    BuildPieceArguments(uint16_t slot,uint16_t index):Slot(slot),Index(index){}
    static void operator delete(void* p) noexcept {Memory::Free(p);}
    bool Prepare(Statement& out) const noexcept override
    {
        out.SetSize(Slot?3:1);
        if (!out.vars||out.size!=(Slot?3:1)||out.capacity<out.size) return false;
        if (!Slot) out.vars[0].Set(static_cast<int32_t>(Index));
        else
        {
            out.vars[0].Set(static_cast<int32_t>(Slot<=2?1:Slot-1));
            out.vars[1].Set(Slot==1?"A":Slot==2?"B":"");
            out.vars[2].Set(static_cast<int32_t>(Index));
        }
        return true;
    }
};
NativeHomePurchase::Trophy ObserveTrophy(const void* function,void* argument)
{
    if (!argument||function!=s_stewardSetValueNative.load(std::memory_order_acquire)||
        !NativeHomePurchase::ShareEnabled()||!World::Exists()||World::Get().IsLoadingSave()) return {};
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* native=stack?stack->Top:nullptr;
    auto* update=native?native->Previous:nullptr;
    auto* master=update?update->Previous:nullptr;
    auto* source=master?master->Previous:nullptr;
    if (!HomeFrameIs(update,"BYOHHouseBuildingScript","UpdateLogCount",0)||
        !HomeFrameIs(master,"BYOHHouseBuildingScript","BuildTrophy",1)||
        !HomeFrameIs(source,"BYOHBuildingObjectTrophyScript","OnContainerChanged",2)||
        native->Parent!=update->Parent||update->Parent!=master->Parent||master->Parent!=source->Parent) return {};
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if (!vm||!dlc||!dlc->IsLoaded()) return {};
    auto* q=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster)));
    const auto part=HomeFrameArg(master,0);
    const auto* target=HomeFrameArg(source,0);
    const auto* old=HomeFrameArg(source,1);
    auto* token=static_cast<TESForm*>(HomeForm(vm,source->Self,32));
    if (!q||HomeForm(vm,master->Self,kQuestType)!=q||HomeForm(vm,update->Self,kQuestType)!=q||
        !part||part->type!=BSScript::Variable::kInteger||part->data.i<0||
        !token||!target||!PlayerCharacter::Get()||
        HomeForm(vm,*target,static_cast<uint32_t>(Actor::Type))!=PlayerCharacter::Get()||
        !old||old->GetObject()) return {};
    const auto h=HouseHandle(vm,q);
    HomeBoundScript building;
    if (!h||!vm->FindBoundObject(h,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=h) return {};
    auto* base=static_cast<TESObjectREFR*>(HomePropertyForm(vm,building,"TrophyBase",61));
    if (!base) return {};
    NativeHomePurchase::Trophy e{base->formID,token->formID};
    TrophyBinding b;
    if (!ResolveTrophy(e,b)||b.Part!=static_cast<uint32_t>(part->data.i)||
        HomePropertyForm(vm,building,"TrophyBuildMarker",61)!=b.Build||
        HomePropertyForm(vm,building,"TrophyIdleMarker",61)!=b.Idle||
        TrophyReadback(b)!=CityHouseBinding::TrophyState::Complete) return {};
    return e;
}

// ReferenceAlias VMTYPEID 140 (CommonLibSSE-NG, donor StewardForActor).
// Only the actual installed master HouseStewards array may be edited.
constexpr uint32_t kReferenceAliasType=140;
struct StewardAliasBinding
{
    BSScript::IVirtualMachine* Vm{};
    void* Alias{};
    TESQuest* Plot{};
};
TESObjectREFR* StewardAliasRef(BSScript::IVirtualMachine* vm,void* alias)
{
    const auto* address=s_aliasGet.load(std::memory_order_acquire);
    if (!address||!alias) return nullptr;
    return s_aliasGetLong.load(std::memory_order_acquire)?
        reinterpret_cast<TESObjectREFR*(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,void*)>(const_cast<void*>(address))(vm,0,alias):
        reinterpret_cast<TESObjectREFR*(__fastcall*)(void*)>(const_cast<void*>(address))(alias);
}
bool BindStewardAlias(uint32_t plot,StewardAliasBinding& b)
{
    if (!RuntimePlot(plot)||ReadPlot(plot)!=NativeHomePurchase::State::Owned||
        !s_aliasGet.load(std::memory_order_acquire)) return false;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    if (!dlc||!dlc->IsLoaded()||!vm) return false;
    auto* master=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster)));
    auto* house=Cast<TESQuest>(TESForm::GetById(plot));
    const auto h=HouseHandle(vm,master);
    HomeBoundScript building;
    if (!house||!master||master->IsStopped()||!h||
        !vm->FindBoundObject(h,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=h) return false;
    void* found{};
    for (uint32_t i=0;i<CityHouseBinding::Plots.size();++i)
    {
        if (HomeArrayEntry(vm,building,"HouseQuests",i,kQuestType)!=house) continue;
        if (found) return false;
        found=HomeArrayEntry(vm,building,"HouseStewards",i,kReferenceAliasType);
        if (!found) return false;
    }
    if (!found) return false;
    b={vm,found,house};
    return true;
}
bool StewardProperty(const StewardAliasBinding& b,HomeBoundScript& bound,bool& have)
{
    const auto h=HouseHandle(b.Vm,b.Plot);
    if (!h||!b.Vm->FindBoundObject(h,"BYOHHouseScript",bound.Value)||
        !bound.Value||bound.Value->GetHandle()!=h) return false;
    BSScript::Variable value;
    if (!b.Vm->GetPropertyValue(bound.Value,"bHaveSteward",value)||value.type!=BSScript::Variable::kBoolean)
        return false;
    have=value.data.b;
    return true;
}
bool ActualStewardActor(Actor* actor)
{
    return actor&&actor!=PlayerCharacter::Get()&&!actor->IsDeleted()&&!actor->IsTemporary()&&!actor->IsDead();
}
NativeHomePurchase::StewardChange ObserveStewardAlias(const void* function,void* argument)
{
    const bool hire=function==s_aliasForceNative.load(std::memory_order_acquire);
    const bool dismiss=function==s_aliasClearNative.load(std::memory_order_acquire);
    if ((!hire&&!dismiss)||!argument||!NativeHomePurchase::ShareEnabled()||
        !World::Exists()||World::Get().IsLoadingSave()) return {};
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* frame=stack?stack->Top:nullptr;
    auto* caller=frame?frame->Previous:nullptr;
    if (!HomeFrameIs(caller,"BYOHHouseBuildingScript",hire?"HireSteward":"DismissSteward",2)||
        !frame||frame->Parent!=caller->Parent) return {};
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if (!vm||!dlc||!dlc->IsLoaded()||
        HomeForm(vm,caller->Self,kQuestType)!=TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster))) return {};
    const auto* index=HomeFrameArg(caller,0);
    const auto* actorArg=HomeFrameArg(caller,1);
    auto* actor=actorArg?static_cast<Actor*>(HomeForm(vm,*actorArg,static_cast<uint32_t>(Actor::Type))):nullptr;
    if (!index||index->type!=BSScript::Variable::kInteger||index->data.i<0||
        index->data.i>=static_cast<int32_t>(CityHouseBinding::Plots.size())||!ActualStewardActor(actor)) return {};
    const auto plot=dlc->GetFormId(CityHouseBinding::Plots[index->data.i].Quest);
    StewardAliasBinding b;
    if (!BindStewardAlias(plot,b)||HomeForm(vm,frame->Self,kReferenceAliasType)!=b.Alias) return {};
    if (hire)
    {
        const auto* arg=HomeFrameArg(frame,0);
        if (!arg||HomeForm(vm,*arg,61)!=actor) return {};
    }
    HomeBoundScript bound;
    bool have{};
    if (!StewardProperty(b,bound,have)) return {};
    const auto* current=StewardAliasRef(vm,b.Alias);
    const auto action=hire?CityHouseBinding::StewardHire:CityHouseBinding::StewardDismiss;
    if (CityHouseBinding::ClassifySteward(current?current->formID:0,have,actor->formID,action)!=
        CityHouseBinding::ResidentState::Ready) return {};
    return {plot,actor->formID,action};
}

// The original paid native resident methods have exactly two effects:
 // set the existing auto/conditional property, then debit the player's gold.
 // Do not spawn a bard, driver or animal, change their AI or duplicate aliases.
bool ResolveResident(const NativeHomePurchase::ResidentPurchase& e,BSScript::IVirtualMachine*& vm,HomeBoundScript& bound)
{
    const auto* plot=RuntimePlot(e.Plot);
    if (!plot||!CityHouseBinding::FindResident(e.Kind)||ReadPlot(e.Plot)!=NativeHomePurchase::State::Owned) return false;
    auto* game=GameVM::Get();
    vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* house=Cast<TESQuest>(TESForm::GetById(e.Plot));
    const auto h=HouseHandle(vm,house);
    return h&&vm->FindBoundObject(h,"BYOHHouseScript",bound.Value)&&bound.Value&&bound.Value->GetHandle()==h;
}
std::optional<uint16_t> ResidentValue(BSScript::IVirtualMachine* vm,HomeBoundScript& bound,uint16_t kind)
{
    const auto* binding=CityHouseBinding::FindResident(kind);
    BSScript::Variable value;
    if (!binding||!vm->GetPropertyValue(bound.Value,binding->Property,value)) return {};
    if (!binding->Count)
        return value.type==BSScript::Variable::kBoolean?std::optional<uint16_t>{value.data.b?uint16_t{1}:uint16_t{0}}:std::nullopt;
    if (value.type!=BSScript::Variable::kInteger||value.data.i<0||value.data.i>65535) return {};
    return static_cast<uint16_t>(value.data.i);
}
TESQuest* BoundBardHouse(BSScript::IVirtualMachine* vm,Actor* actor)
{
    if(!vm||!ActualStewardActor(actor))return nullptr;
    auto* policy=vm->GetObjectHandlePolicy();
    const auto type=static_cast<uint32_t>(Actor::Type);
    const auto h=policy?policy->GetHandleForObject(type,actor):0;
    HomeBoundScript bard;
    if(!ExactHandle(policy,type,h,actor)||!vm->FindBoundObject(h,"BYOHHouseBardScript",bard.Value)||
        !bard.Value||bard.Value->GetHandle()!=h)return nullptr;
    return static_cast<TESQuest*>(HomePropertyForm(vm,bard,"houseQuest",kQuestType));
}
// USSEP DismissBard sets the native plot flag, stops songs and finally
// evaluates that actual bard. Observe only that original completed path.
NativeHomePurchase::ResidentPurchase ObserveBardDismiss(const void* function,void* argument,BSScript::IVirtualMachine* vm)
{
    if(!function||function!=s_bardEvaluateNative.load(std::memory_order_acquire)||!argument||!vm||
        !NativeHomePurchase::ShareEnabled()||!World::Exists()||World::Get().IsLoadingSave())return {};
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* frame=stack?stack->Top:nullptr;
    auto* caller=frame?frame->Previous:nullptr;
    if(!HomeFrameIs(caller,"BYOHHouseBuildingScript","DismissBard",1)||frame->Parent!=caller->Parent)return {};
    auto* actor=static_cast<Actor*>(HomeForm(vm,frame->Self,static_cast<uint32_t>(Actor::Type)));
    const auto* arg=HomeFrameArg(caller,0);
    if(!actor||!arg||HomeForm(vm,*arg,static_cast<uint32_t>(Actor::Type))!=actor)return {};
    auto* house=BoundBardHouse(vm,actor);
    const auto* plot=house?RuntimePlot(house->formID):nullptr;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* master=dlc&&dlc->IsLoaded()?Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster))):nullptr;
    if(!plot||!master||HomeForm(vm,caller->Self,kQuestType)!=master)return {};
    const auto handle=HouseHandle(vm,master);
    HomeBoundScript building;
    if(!handle||!vm->FindBoundObject(handle,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=handle)return {};
    auto* player=PlayerCharacter::Get();
    auto* location=player?player->GetCurrentLocation():nullptr;
    constexpr const char* interiors[]={"BYOHHouse1LocationInterior","BYOHHouse2LocationInterior","BYOHHouse3LocationInterior"};
    bool matching=false;
    for(uint32_t i=0;i<CityHouseBinding::Plots.size();++i)
        if(HomeArrayEntry(vm,building,"HouseQuests",i,kQuestType)==house)
        {
            if(matching||!location||HomePropertyForm(vm,building,interiors[i],static_cast<uint32_t>(location->formType))!=location)return {};
            matching=true;
        }
    if(!matching)return {};
    NativeHomePurchase::ResidentPurchase e{house->formID,CityHouseBinding::BardResident,0,actor->formID};
    HomeBoundScript bound;BSScript::IVirtualMachine* resolved{};
    if(!ResolveResident(e,resolved,bound)||ResidentValue(resolved,bound,e.Kind)!=std::optional<uint16_t>{0})return {};
    return e;
}
NativeHomePurchase::ResidentPurchase ObserveResidentCharge(void* argument)
{
    if (!argument||!NativeHomePurchase::ShareEnabled()||!World::Exists()||World::Get().IsLoadingSave()) return {};
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* frame=stack?stack->Top:nullptr;
    auto* caller=frame?frame->Previous:nullptr;
    auto* master=caller?caller->Previous:nullptr;
    if (!frame||!frame->Parent||!caller||!master||frame->Parent!=caller->Parent||
        caller->Parent!=master->Parent||!caller->Function) return {};
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    if (!vm||HomeForm(vm,frame->Self,static_cast<uint32_t>(Actor::Type))!=PlayerCharacter::Get()||
        !PlayerCharacter::Get()) return {};
    auto* q=static_cast<TESQuest*>(HomeForm(vm,caller->Self,kQuestType));
    const auto* plot=q?RuntimePlot(q->formID):nullptr;
    if (!plot) return {};
    const auto* method=caller->Function->GetName().AsAscii();
    if (!method||!HomeFrameIs(caller,"BYOHHouseScript",method,0)||
        !HomeFrameIs(master,"BYOHHouseBuildingScript",method,1)) return {};
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if (!dlc||!dlc->IsLoaded()||HomeForm(vm,master->Self,kQuestType)!=
        TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster))) return {};
    for (uint16_t kind=1;kind<=CityHouseBinding::Residents.size();++kind)
    {
        const auto* binding=CityHouseBinding::FindResident(kind);
        if (_stricmp(method,binding->Method)) continue;
        NativeHomePurchase::ResidentPurchase e{q->formID,kind,0};
        HomeBoundScript bound;
        BSScript::IVirtualMachine* resolved{};
        if (!ResolveResident(e,resolved,bound)) return {};
        // In the inspected original methods the property is already
        // changed by the time the real native RemoveItem executes.
        const auto value=ResidentValue(resolved,bound,kind);
        if (!value||!CityHouseBinding::ValidResident(plot->Quest,kind,*value)) return {};
        e.Value=*value;
        return e;
    }
    return {};
}

// Observe only original native dialogue -> adoption helper -> Enable/Disable.
// A remote direct helper invocation lacks the INFO parent and cannot echo.
struct RoomObservation {uint32_t Cell{};uint16_t Choice{};};
RoomObservation ObserveRoom(const void* function,void* argument)
{
    if (!argument||!World::Exists()||World::Get().IsLoadingSave()||
        (function!=s_roomEnable.load(std::memory_order_acquire)&&
         function!=s_roomDisable.load(std::memory_order_acquire))) return {};
    auto* stack=*static_cast<RewardStack**>(argument);
    auto* native=stack?stack->Top:nullptr;
    auto* helper=native?native->Previous:nullptr;
    auto* topic=helper?helper->Previous:nullptr;
    if (!native||!helper||!topic||!helper->Parent||native->Parent!=helper->Parent||
        topic->Parent!=helper->Parent||!topic->Function||!helper->Function||
        helper->Function->GetParamCount()!=0) return {};
    auto* game=GameVM::Get();
    auto* policy=game&&game->virtualMachine&&!game->inactive?
        game->virtualMachine->GetObjectHandlePolicy():nullptr;
    auto* info=topic->Self.GetObject();
    const auto h=info?info->GetHandle():0;
    if (!policy||!h||!policy->HandleIsType(kInfoType,h)||
        !policy->IsHandleObjectAvailable(h)||!policy->GetObjectForHandle(kInfoType,h)||
        !FrameIsHouseQuest(helper,policy)) return {};
    const auto* script=helper->Function->GetObjectTypeName().AsAscii();
    const auto* method=helper->Function->GetName().AsAscii();
    if (!script||!method||_stricmp(script,CityHouseBinding::RoomScript)) return {};
    for (const auto& room:CityHouseBinding::Rooms)
    {
        if (!_stricmp(method,room.ChildMethod)) return {room.Cell,CityHouseBinding::ChildRoom};
        if (!_stricmp(method,room.AlternativeMethod)) return {room.Cell,CityHouseBinding::AlternativeRoom};
    }
    return {};
}

BSScript::CallResult TP_MAKE_THISCALL(HookRewardNativeCall, BSScript::NativeFunctionBase,
    void* stackArgument,void* logger,BSScript::IVirtualMachine* vm,bool flag)
{
    struct Restore
    {
        NativeRewardContext Previous;
        uint32_t City,Starter;
        NativeHomePurchase::ResidentPurchase Resident;
        ~Restore(){s_rewardContext=Previous;s_cityCharge=City;s_plotStarter=Starter;s_residentCharge=Resident;}
    } restore{s_rewardContext,s_cityCharge,s_plotStarter,s_residentCharge};
    s_rewardContext={};
    s_cityCharge=s_plotStarter=0;
    s_residentCharge={};
    if (apThis==s_removeItemNative.load(std::memory_order_acquire))
    {
        s_cityCharge=CityCharge(stackArgument);
        if (!s_cityCharge) s_residentCharge=ObserveResidentCharge(stackArgument);
    }
    if (apThis==s_addItemNative.load(std::memory_order_acquire)&&stackArgument)
    {
        auto* stack=*static_cast<RewardStack**>(stackArgument);
        auto* frame=stack?stack->Top:nullptr;
        auto* caller=frame?frame->Previous:nullptr;
        // CityCharge matches the exact original player/BuyProperty/QF stack.
        const auto plot=CityCharge(stackArgument);
        if (RuntimePlot(plot))
        {
            const auto* arg=HomeFrameArg(frame,0);
            const auto* count=HomeFrameArg(frame,1);
            const auto id=NativeHomePurchase::LumberForm();
            if (id&&arg&&count&&count->type==BSScript::Variable::kInteger&&count->data.i==20&&
                HomeForm(vm,*arg,32)==TESForm::GetById(id))
                s_plotStarter=plot;
        }
        if (frame&&frame->Parent&&caller&&caller->Parent&&caller->Function)
        {
            auto* gameVM=GameVM::Get();
            auto* policy=gameVM&&gameVM->virtualMachine?gameVM->virtualMachine->GetObjectHandlePolicy():nullptr;
            auto* object=caller->Self.GetObject();
            const auto handle=object?object->GetHandle():0;
            constexpr auto questType=static_cast<uint32_t>(FormType::QuestItem);
            if (policy&&handle&&policy->HandleIsType(questType,handle)&&policy->IsHandleObjectAvailable(handle))
            {
                const auto* quest=static_cast<const TESQuest*>(policy->GetObjectForHandle(questType,handle));
                const auto* script=caller->Function->GetObjectTypeName().AsAscii();
                const auto* fragment=caller->Function->GetName().AsAscii();
                if (quest&&quest->formType==FormType::QuestItem&&script&&fragment&&
                    !_strnicmp(script,"qf_",3)&&!_strnicmp(fragment,"fragment_",9)&&
                    (quest->flags&TESQuest::RunOnce)&&!(quest->flags&TESQuest::AllowRepeatStages)&&quest->currentStage)
                    s_rewardContext={quest->formID,quest->currentInstanceID,quest->currentStage};
            }
        }
    }
    const auto storyMove=ObserveStoryMove(apThis,stackArgument,vm);
    const auto room=ObserveRoom(apThis,stackArgument);
    bool stewardCompleted=false;
    const auto steward=ObserveStewardFlag(apThis,stackArgument,stewardCompleted);
    const auto piece=ObserveStewardPiece(apThis,stackArgument);
    const auto trophy=ObserveTrophy(apThis,stackArgument);
    const auto alias=ObserveStewardAlias(apThis,stackArgument);
    const auto bardDismiss=ObserveBardDismiss(apThis,stackArgument,vm);
    auto build=ObserveBuildPiece(apThis,stackArgument);
    if (!build.Plot) build=ObserveStructure(apThis,stackArgument);
    if (!build.Plot) build=ObserveRemodel(apThis,stackArgument);
    BSScript::CallResult result;
    {
        // Exact native furnishing token only; its paired result travels
        // below, not as an unrelated container delta. Other items unchanged.
        std::optional<ScopedInventoryOverride> tokenScope;
        if (piece.Piece.Plot) tokenScope.emplace();
        result=TiltedPhoques::ThisCall(s_nativeCall,apThis,stackArgument,logger,vm,flag);
    }
    if (storyMove.Quest&&(result==BSScript::CallResult::kCompleted||result==BSScript::CallResult::kInProgress))
        QuestService::ObserveStoryTravel(storyMove.Quest,storyMove.Instance,storyMove.Stage);
    if (s_plotStarter&&result==BSScript::CallResult::kCompleted)
    {
        NativeHomePurchase::LumberChanged();
        // Ownership/stage alone can precede the original starter grant.
        NativeHomePurchase::PendingWaivers.fetch_and(~OperationBit(s_plotStarter),std::memory_order_acq_rel);
    }
    if (apThis==s_stewardSetValueNative.load(std::memory_order_acquire)&&stackArgument&&
        result==BSScript::CallResult::kCompleted)
    {
        auto* stack=*static_cast<RewardStack**>(stackArgument);
        auto* frame=stack?stack->Top:nullptr;
        auto* caller=frame?frame->Previous:nullptr;
        auto* mods=ModManager::Get();
        auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
        if (frame&&caller&&frame->Parent==caller->Parent&&dlc&&dlc->IsLoaded()&&
            HomeFrameIs(caller,"BYOHHouseBuildingScript","UpdateLogCount",0)&&
            HomeForm(vm,caller->Self,kQuestType)==TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster)))
            NativeHomePurchase::LumberChanged();
    }
    if (piece.Piece.Plot&&result==BSScript::CallResult::kCompleted)
    {
        auto* chest=Cast<TESObjectREFR>(TESForm::GetById(piece.Chest));
        auto* token=Cast<TESBoundObject>(TESForm::GetById(piece.Piece.Token));
        if (chest&&token&&chest->GetContainer()&&chest->GetContainerChanges()&&
            chest->GetContainerChanges()->entries&&chest->GetItemCountInInventory(token)==1)
            NativeHomePurchase::ObservedStewardPiece(piece.Piece);
    }
    if (build.Plot&&(result==BSScript::CallResult::kCompleted||result==BSScript::CallResult::kInProgress))
        NativeHomePurchase::ObservedBuildPiece(build);
    if (alias.Plot&&result==BSScript::CallResult::kCompleted)
        NativeHomePurchase::ObservedStewardChange(alias);
    if (bardDismiss.Plot&&result==BSScript::CallResult::kCompleted)
        NativeHomePurchase::ObservedResidentResult(bardDismiss);
    if (trophy.Base&&result==BSScript::CallResult::kCompleted)
        NativeHomePurchase::ObservedTrophy(trophy);
    if (steward&&result==BSScript::CallResult::kCompleted)
    {
        const auto* form=TESForm::GetById(steward);
        if (form&&static_cast<uint32_t>(form->formType)==9&&static_cast<const TESGlobal*>(form)->f==(stewardCompleted?3.f:2.f))
            NativeHomePurchase::ObservedStewardOrder(steward,stewardCompleted);
    }
    if (room.Cell&&(result==BSScript::CallResult::kCompleted||result==BSScript::CallResult::kInProgress))
        NativeHomePurchase::ObservedRoom(room.Cell,room.Choice);
    return result;
}
#endif
}
NativeRewardContext CurrentNativeReward() noexcept {return s_rewardContext;}

bool QuestService::SaarthalPassageOpen(TESQuest* quest) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (!quest||quest->formID!=QuestRecovery::Saarthal||quest->IsStopped()||
        !quest->IsStageReached(40)||!quest->IsStageReached(50)) return false;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    const auto handle=HouseHandle(vm,quest);
    HomeBoundScript bound;
    if (!handle||!vm->FindBoundObject(handle,"MG02QuestScript",bound.Value)||
        !bound.Value||bound.Value->GetHandle()!=handle) return false;
    BSScript::Variable entered;
    if (!vm->GetPropertyValue(bound.Value,"PlayerVisionReady",entered)||
        entered.type!=BSScript::Variable::kInteger) return false;
    auto* marker=static_cast<TESObjectREFR*>(HomePropertyForm(vm,bound,"MG02VisionCollisionPlane",61));
    const bool known=marker&&!marker->IsDeleted()&&!marker->IsTemporary();
    // The stage event precedes the actual Disable in the scene end
    // script. Read its current native marker, not elapsed time.
    return QuestRecovery::PassageReady(true,true,entered.data.i==1,known,
        known&&marker->IsDisabled());
#else
    return false;
#endif
}

uint32_t NativeHomePurchase::ChargeContext() noexcept {return s_cityCharge;}

uint32_t NativeHomePurchase::LumberForm() noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if (dlc&&dlc->IsLoaded()&&!dlc->IsLite())
    {
        const auto id=dlc->GetFormId(LumberSync::Logs);
        auto* form=TESForm::GetById(id);
        if (form&&static_cast<uint32_t>(form->formType)==32) return id;
    }
#endif
    return 0;
}
std::optional<uint32_t> NativeHomePurchase::ReadLumber() noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    auto* player=PlayerCharacter::Get();
    const auto id=LumberForm();
    auto* item=id?Cast<TESBoundObject>(TESForm::GetById(id)):nullptr;
    if (!World::Exists()||World::Get().IsLoadingSave()||!player||!player->GetParentCellEx()||
        !player->GetNiNode()||!item||!player->GetContainer()) return {};
    auto* changes=player->GetContainerChanges();
    if (!changes||!changes->entries) return {}; // unknown, never assume zero
    const auto count=static_cast<int64_t>(player->GetItemCountInInventory(item));
    if (count>=0&&count<=LumberSync::Max) return static_cast<uint32_t>(count);
#endif
    return {};
}
bool NativeHomePurchase::ApplyLumber(uint32_t count) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (count>LumberSync::Max) return false;
    const auto before=ReadLumber();
    if (!before) return false;
    if (*before==count) return true;
    auto* player=PlayerCharacter::Get();
    auto* item=Cast<TESBoundObject>(TESForm::GetById(LumberForm()));
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* master=dlc?Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster))):nullptr;
    const auto h=HouseHandle(vm,master);
    HomeBoundScript bound;
    if (!item||!h||master->IsStopped()||
        !vm->FindBoundObject(h,"BYOHHouseBuildingScript",bound.Value)||
        !bound.Value||bound.Value->GetHandle()!=h||
        HomePropertyForm(vm,bound,"BYOHMaterialLog",32)!=item) return false;
    auto* storage=Memory::Allocate(sizeof(EmptyHomeArguments));
    if (!storage) return false;
    {
        ScopedInventoryOverride scope;
        if (count>*before) player->AddObjectToContainer(item,nullptr,static_cast<int32_t>(count-*before),nullptr);
        else player->RemoveItem(item,static_cast<int32_t>(*before-count),ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
    }
    const auto actual=ReadLumber();
    BSFixedString script("BYOHHouseBuildingScript"),method("UpdateLogCount");
    void* callback=nullptr;
    const bool dispatched=vm->DispatchMethodCall2(h,script,method,::new(storage) EmptyHomeArguments,callback);
    return dispatched&&actual&&*actual==count;
#else
    return false;
#endif
}
bool NativeHomePurchase::SkipMirroredStarter(uint32_t item,int32_t count) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (!s_plotStarter||count!=20||item!=LumberForm()||!ShareEnabled()||
        !LumberSynchronized()||!World::Exists()||World::Get().IsLoadingSave()||
        !World::Get().GetTransport().IsOnline()) return false;
    const auto bit=OperationBit(s_plotStarter);
    return bit&&(PendingWaivers.load(std::memory_order_acquire)&bit);
#else
    return false;
#endif
}

bool NativeHomePurchase::ConfirmBuiltPiece(const BuildPiece& e) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    BuildPieceBinding b;
    if (CityHouseBinding::ReversibleBuild(e.Slot))
    {
        if (!ResolveBuildPiece(e,b,true)) return false;
        const auto tokens=BuildTokens(b);
        return tokens&&BuildReadback(b,*tokens)==CityHouseBinding::BuildState::Complete;
    }
    return ResolveBuildPiece(e,b,false)&&(b.Remodel?b.Remodeled&&b.Effects:
        b.Structure?b.Effects&&StructureStages(b):!b.Marker->IsDisabled());
#else
    return false;
#endif
}
CityHouseBinding::BuildState NativeHomePurchase::ReadBuildPiece(const BuildPiece& e,bool recovery) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    BuildPieceBinding b;
    if (ResolveBuildPiece(e,b,true))
        if (const auto tokens=BuildTokens(b))
            return BuildReadbackFor(e,b,*tokens,recovery);
#endif
    return CityHouseBinding::BuildState::Unknown;
}
bool NativeHomePurchase::DispatchBuildPiece(const BuildPiece& e,bool recovery) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    BuildPieceBinding b;
    if (!ResolveBuildPiece(e,b,true)) return false;
    const auto tokens=BuildTokens(b);
    if (!tokens||BuildReadbackFor(e,b,*tokens,recovery)!=CityHouseBinding::BuildState::Ready) return false;
    if (b.Remodel)
    {
        auto* memory=Memory::Allocate(sizeof(BuildPieceArguments));
        if (!memory) return false;
        // The real USSEP method moves furniture/EndTable contents, updates
        // both room flags, swaps workbenches and disables old exterior.
        BSFixedString scope("BYOHHouseScript"),method("RemodelEntryRoom");
        void* callback=nullptr;
        return b.Vm->DispatchMethodCall2(b.HouseHandle,scope,method,
            ::new(memory) BuildPieceArguments(0,static_cast<uint16_t>(b.Part)),callback);
    }
    if (b.Structure)
    {
        // Native layout replacement also clears the player's layout lists.
        // Outside the target trigger those tokens may belong to another
        // plot; do not dispatch the destructive native call in that case.
        if (b.Layout&&!b.InTrigger)
        {
            for (auto* list:{b.LayoutRecipes,b.LayoutTokens})
                for (uint32_t i=0;i<list->ArrayOfForms.length;++i)
                {
                    auto* token=Cast<TESBoundObject>(list->ArrayOfForms[i]);
                    const auto n=BuildCount(PlayerCharacter::Get(),token);
                    if (!n||*n) return false;
                }
        }
        auto* memory=Memory::Allocate(sizeof(StructureArguments));
        if (!memory) return false;
        // Native master owns all structural effects including stage
        // fragments, room counters, wing style and native achievements.
        BSFixedString scope("BYOHHouseBuildingScript"),method("BuildHousePart");
        void* callback=nullptr;
        return b.Vm->DispatchMethodCall2(b.MasterHandle,scope,method,::new(memory) StructureArguments(b),callback);
    }
    auto* memory=Memory::Allocate(sizeof(BuildPieceArguments));
    if (!memory) return false;
    // Lower original method preserves USSEP's actual furniture consequences.
    // Its explicit room/variant avoids touching the master's ambient state.
    BSFixedString scope("BYOHHouseScript"),method(e.Slot?"BuildHouseInteriorPart":"BuildHouseExteriorPart");
    void* callback=nullptr;
    return b.Vm->DispatchMethodCall2(b.HouseHandle,scope,method,::new(memory) BuildPieceArguments(e.Slot,e.Index),callback);
#else
    return false;
#endif
}
bool NativeHomePurchase::FinishBuildPiece(const BuildPiece& e,bool completion) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    BuildPieceBinding b;
    if (!ResolveBuildPiece(e,b,true)) return false;
    if (b.Layout)
    {
        const auto tokens=BuildTokens(b);
        return tokens&&BuildReadback(b,*tokens)==CityHouseBinding::BuildState::Complete;
    }
    if (b.Remodel?(!b.Remodeled||!b.Effects):
        b.Structure?(!b.Effects||!StructureStages(b)):b.Marker->IsDisabled()) return false;
    const auto tokens=BuildTokens(b);
    if (b.OppositeBenchToken)
    {
        const auto opposite=BuildTokenCount(b,b.OppositeBenchToken);
        if (!tokens||!opposite||*tokens>1||*opposite!=1) return false;
        // Credit the new native recipe token first, with the original
        // holding-chest transfer (never simulate a fresh craft).
    }
    if (!tokens||*tokens>1) return false;
    if (!*tokens)
    {
        // Put the hidden recipe token in the actual native holding chest.
        // Transfer with a non-None old container if this exact trigger is
        // active; no fresh OnContainerChanged craft and no ingredient debit.
        ScopedInventoryOverride guard;
        b.Holding->AddObjectToContainer(b.Token,nullptr,1,nullptr);
        if (BuildCount(b.Holding,b.Token)!=1) return false;
    }
    if (b.InTrigger&&BuildCount(b.Holding,b.Token)==1)
    {
        auto* player=PlayerCharacter::Get();
        if (!player||BuildCount(player,b.Token)!=0) return false;
        ScopedInventoryOverride guard;
        b.Holding->RemoveItem(b.Token,1,ITEM_REMOVE_REASON::kRemove,nullptr,player);
        if (BuildCount(player,b.Token)!=1||BuildCount(b.Holding,b.Token)!=0) return false;
    }
    if (BuildTokens(b)!=1) return false;
    if (b.OppositeBenchToken)
    {
        // Only the confirmed counterpart in this plot is removed. Never
        // touch a token in the player's bag outside the matching trigger.
        const auto chest=BuildCount(b.Holding,b.OppositeBenchToken);
        if (!chest||*chest>1) return false;
        auto* from=b.Holding;
        if (!*chest)
        {
            if (!b.InTrigger) return false;
            from=PlayerCharacter::Get();
        }
        if (BuildCount(from,b.OppositeBenchToken)!=1) return false;
        ScopedInventoryOverride guard;
        from->RemoveItem(b.OppositeBenchToken,1,ITEM_REMOVE_REASON::kRemove,nullptr,nullptr);
        return BuildCount(from,b.OppositeBenchToken)==0&&BuildTokens(b)==1&&
            BuildTokenCount(b,b.OppositeBenchToken)==0;
    }
    // The master's original completion helper increments native counters.
    // Only run it once after our own accepted lower replay, never merely
    // because a preexisting enabled marker needed its token restored.
    if (e.Slot&&!b.Structure&&!b.Remodel&&completion)
    {
        auto* memory=Memory::Allocate(sizeof(StewardCompletionArguments));
        if (!memory) return false;
        BSFixedString scope("BYOHHouseBuildingScript"),method("UpdateCompletionStatus");
        void* callback=nullptr;
        return b.Vm->DispatchMethodCall2(b.MasterHandle,scope,method,
            ::new(memory) StewardCompletionArguments(b.Vm,b.HouseHandle,e.Slot,b.Part),callback);
    }
    return true;
#else
    return false;
#endif
}
std::vector<NativeHomePurchase::BuildFact> NativeHomePurchase::ReadSavedBuildFacts(uint32_t plot) noexcept
{
    std::vector<BuildFact> result;
#ifdef TP_SKYRIM_1_6_1170
    using namespace CityHouseBinding;
    if (!RuntimePlot(plot)||ReadPlot(plot)!=State::Owned) return result;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    if (!dlc||!dlc->IsLoaded()||!vm) return result;
    auto* master=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(StewardMaster)));
    auto* house=Cast<TESQuest>(TESForm::GetById(plot));
    const auto mh=HouseHandle(vm,master),hh=HouseHandle(vm,house);
    HomeBoundScript building,estate;
    if (!master||master->IsStopped()||!mh||!hh||
        !vm->FindBoundObject(mh,"BYOHHouseBuildingScript",building.Value)||
        !building.Value||building.Value->GetHandle()!=mh||
        !vm->FindBoundObject(hh,"BYOHHouseScript",estate.Value)||
        !estate.Value||estate.Value->GetHandle()!=hh) return result;
    uint32_t matches=0;
    for (uint32_t i=0;i<Plots.size();++i)
        if (HomeArrayEntry(vm,building,"HouseQuests",i,kQuestType)==house) ++matches;
    if (matches!=1) return result;
    // The original outside parts are independent EnableNoWait effects.
    // Permanent structures and selected layout tokens share the master
    // list; report only the actual current marker effects plus a saved
    // token. Do not report superseded structural geometry.
    auto* holder=static_cast<TESObjectREFR*>(HomePropertyForm(vm,estate,"HouseHoldingChest",61));
    const auto layoutFirst=HomeInteger(vm,estate,"AdditionLayoutIndexMin");
    const auto layoutLast=HomeInteger(vm,estate,"AdditionLayoutIndexMax");
    auto readList=[&](uint16_t slot,const char* property)
    {
        auto* list=static_cast<BGSListForm*>(HomePropertyForm(vm,building,property,0x5B));
        const uint32_t limit=slot?1024:StewardPartLimit;
        if (!list||list->iScriptAddedFormCount||!list->ArrayOfForms.data||
            !list->ArrayOfForms.length||list->ArrayOfForms.length>limit) return;
        for (uint16_t index=0;index<list->ArrayOfForms.length;++index)
        {
            auto* token=Cast<TESBoundObject>(list->ArrayOfForms[index]);
            if (!token||static_cast<uint32_t>(token->formType)!=32) continue;
            uint16_t kind=slot;
            if (slot==StructureSlot&&layoutFirst&&layoutLast&&
                *layoutFirst<=index&&index<=*layoutLast) kind=LayoutSlot;
            if (kind!=LayoutSlot)
            {
                // Cheap positive candidate filter. The exact trigger and
                // holder are still validated by ResolveBuildPiece below;
                // another plot's carried token cannot become this fact.
                const auto held=BuildCount(holder,token);
                const auto carried=BuildCount(PlayerCharacter::Get(),token);
                if ((!held||!*held)&&(!carried||!*carried)) continue;
            }
            const BuildPiece piece{plot,token->formID,kind,index};
            BuildPieceBinding b;
            if (!ResolveBuildPiece(piece,b,true)) continue;
            const auto count=BuildTokens(b);
            if (!count||*count!=1||BuildReadback(b,*count)!=BuildState::Complete) continue;
            if (b.Structure&&(!b.Effects||!StructureStages(b))) continue;
            result.push_back({BuildFactKind::Built,piece});
        }
    };
    readList(0,"ExteriorMasterList");
    readList(StructureSlot,"BuildingMasterList");
    for (uint16_t room=1;room<=StewardRoomCount;++room)
    {
        // The native room must exist and be the current A/B variant.
        // Never reconstruct a superseded room using its old recipe tokens.
        const auto* flag=StewardFlag(plot,room);
        if (!flag||(flag->f!=1.f&&flag->f!=2.f&&flag->f!=3.f)) continue;
        const bool ordered=flag->f==2.f||flag->f==3.f;
        if (ordered) result.push_back({BuildFactKind::Ordered,{plot,0,room,0}});
        auto* list=static_cast<BGSListForm*>(HomeArrayEntry(vm,building,"RoomMasterLists",room-1,0x5B));
        if (!list||list->iScriptAddedFormCount||!list->ArrayOfForms.data||
            !list->ArrayOfForms.length||list->ArrayOfForms.length>StewardPartLimit) continue;
        for (uint16_t index=0;index<list->ArrayOfForms.length;++index)
        {
            auto* token=Cast<TESBoundObject>(list->ArrayOfForms[index]);
            const auto* marker=static_cast<TESObjectREFR*>(HomeArrayEntry(vm,estate,StewardEnableList(room),index,61));
            if (!token||!marker||marker->IsDeleted()||marker->IsTemporary()||marker->IsDisabled()) continue;
            const BuildPiece piece{plot,token->formID,room,index};
            if (ordered)
            {
                StewardPieceBinding b;
                if (ResolveStewardPiece({plot,token->formID,room,index},b))
                    if (const auto count=StewardTokenCount(b);
                        count&&ConfirmedSavedFurniture(b.Marker->IsDisabled(),*count))
                    {
                        result.push_back({BuildFactKind::Furnished,piece});
                        continue; // one native route per exact item
                    }
            }
            BuildPieceBinding b;
            if (ResolveBuildPiece(piece,b,true))
                if (const auto count=BuildTokens(b);
                    count&&ConfirmedSavedFurniture(b.Marker->IsDisabled(),*count)&&
                    BuildReadback(b,*count)==BuildState::Complete)
                    result.push_back({BuildFactKind::Built,piece});
        }
        // Completion is independent of the number of reports. The
        // receiver still verifies its entire actual native enable array.
        if (ReadStewardCompletion(plot,room)==PieceState::Complete)
            result.push_back({BuildFactKind::Completed,{plot,0,room,0}});
    }
#endif
    return result;
}
bool NativeHomePurchase::IsConstructionHoldingContainer(const TESObjectREFR* ref) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (!ref||!ref->baseForm||ref->baseForm->formType!=FormType::Container||
        ref->IsTemporary()||ref->IsDeleted()) return false;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    // Native estate holders are placed by HearthFires. Do not query
    // the VM on each ordinary Skyrim/container inventory operation.
    if (!dlc||!dlc->IsLoaded()||dlc->IsLite()||
        dlc->GetFormId(ref->formID&0xFFFFFFu)!=ref->formID) return false;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    if (!vm) return false;
    for (const auto& plot:CityHouseBinding::Plots)
    {
        auto* quest=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(plot.Quest)));
        const auto h=HouseHandle(vm,quest);
        HomeBoundScript bound;
        if (!h||!vm->FindBoundObject(h,"BYOHHouseScript",bound.Value)||
            !bound.Value||bound.Value->GetHandle()!=h) continue;
        // These are the game's existing recipe holders. Never classify
        // a real player chest by cell, encounter zone, or ownership.
        if (HomePropertyForm(vm,bound,"HouseHoldingChest",61)==ref) return true;
        for (uint32_t i=0;i<CityHouseBinding::StewardRoomCount;++i)
            if (HomeArrayEntry(vm,bound,"RoomHoldingChests",i,61)==ref) return true;
    }
#endif
    return false;
}
TESObjectREFR* NativeHomePurchase::RentalBed(Actor* keeper) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (!keeper||keeper->IsDead()||keeper->IsDeleted()||keeper->IsDisabled()||
        keeper->IsStillLoading()) return nullptr;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    constexpr auto type=static_cast<uint32_t>(Actor::Type);
    const auto handle=policy?policy->GetHandleForObject(type,keeper):0;
    HomeBoundScript bound;
    if (!ExactHandle(policy,type,handle,keeper)||
        !vm->FindBoundObject(handle,"RentRoomScript",bound.Value)||
        !bound.Value||bound.Value->GetHandle()!=handle) return nullptr;
    return static_cast<TESObjectREFR*>(HomePropertyForm(vm,bound,"Bed",61));
#else
    return nullptr;
#endif
}
TESObjectREFR* NativeHomePurchase::RentalLinkedStorage(TESObjectREFR* bed) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    return vm&&bed?TrophyLink(vm,bed,nullptr):nullptr;
#else
    return nullptr;
#endif
}
bool NativeHomePurchase::IsConstructionStation(const TESObjectREFR* ref) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (!ref||!ref->baseForm||static_cast<uint32_t>(ref->baseForm->formType)!=40||
        ref->IsTemporary()||ref->IsDeleted()||ref->IsDisabled()) return false;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if (!dlc||!dlc->IsLoaded()) return false;
    // Original drafting table may be activated before its script binds.
    // Other construction furniture is recognized by the actual bound
    // native workbench or trophy script and its real master property.
    if (ref->baseForm->formID==dlc->GetFormId(0x305B)) return true;
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* policy=vm?vm->GetObjectHandlePolicy():nullptr;
    const auto h=policy?policy->GetHandleForObject(61,ref):0;
    auto* master=Cast<TESQuest>(TESForm::GetById(dlc->GetFormId(CityHouseBinding::StewardMaster)));
    if (!master||!ExactHandle(policy,61,h,ref)) return false;
    for (const auto* script:{"BYOHWorkbenchScript","BYOHHouseTrophyBaseScript"})
    {
        HomeBoundScript bound;
        if (vm->FindBoundObject(h,script,bound.Value)&&bound.Value&&bound.Value->GetHandle()==h&&
            HomePropertyForm(vm,bound,"BYOHHouseBuilding",kQuestType)==master) return true;
    }
#endif
    return false;
}

CityHouseBinding::ResidentState NativeHomePurchase::ReadStewardChange(const StewardChange& e) noexcept
{
    using R=CityHouseBinding::ResidentState;
#ifdef TP_SKYRIM_1_6_1170
    const auto* plot=RuntimePlot(e.Plot);
    if (!plot||!CityHouseBinding::ValidStewardChange(plot->Quest,e.Action)||!e.Actor) return R::Unknown;
    StewardAliasBinding b;
    HomeBoundScript bound;
    bool have{};
    if (!BindStewardAlias(e.Plot,b)||!StewardProperty(b,bound,have)) return R::Unknown;
    const auto* current=StewardAliasRef(b.Vm,b.Alias);
    return CityHouseBinding::ClassifySteward(current?current->formID:0,have,e.Actor,e.Action);
#else
    return R::Unknown;
#endif
}
bool NativeHomePurchase::ApplyStewardChange(const StewardChange& e) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (ReadStewardChange(e)!=CityHouseBinding::ResidentState::Ready) return false;
    StewardAliasBinding b;
    HomeBoundScript bound;
    bool have{};
    if (!BindStewardAlias(e.Plot,b)||!StewardProperty(b,bound,have)) return false;
    const bool hire=e.Action==CityHouseBinding::StewardHire;
    auto* current=StewardAliasRef(b.Vm,b.Alias);
    if (CityHouseBinding::ClassifySteward(current?current->formID:0,have,e.Actor,e.Action)!=
        CityHouseBinding::ResidentState::Ready) return false;
    if (hire)
    {
        auto* actor=Cast<Actor>(TESForm::GetById(e.Actor));
        const auto* address=s_aliasForce.load(std::memory_order_acquire);
        if (!ActualStewardActor(actor)||!address) return false;
        // Never run the original master DismissFollower on the other
        // player's local follower. If the intended actor is actually this
        // client's follower, the distinct ownership conflict stays open.
        auto* followerQuest=Cast<TESQuest>(TESForm::GetById(0x750BA));
        const auto* nullHandle=TESObjectREFR::GetNullHandle();
        if (!followerQuest||!nullHandle) return false;
        const auto handle=followerQuest->GetAliasedHandle(0);
        if (handle&&handle!=*nullHandle)
        {
            auto* follower=TESObjectREFR::GetByHandle(handle);
            if (!follower||follower==actor) return false;
        }
        // Do not steal an NPC from another estate's native alias.
        auto* mods=ModManager::Get();
        auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
        if (!dlc||!dlc->IsLoaded()) return false;
        for (const auto& plot:CityHouseBinding::Plots)
        {
            const auto id=dlc->GetFormId(plot.Quest);
            if (id==e.Plot) continue;
            StewardAliasBinding other;
            if (BindStewardAlias(id,other)&&StewardAliasRef(other.Vm,other.Alias)==actor) return false;
        }
        if (s_aliasForceLong.load(std::memory_order_acquire))
            reinterpret_cast<void(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,void*,TESObjectREFR*)>(const_cast<void*>(address))(b.Vm,0,b.Alias,actor);
        else reinterpret_cast<void(__fastcall*)(void*,TESObjectREFR*)>(const_cast<void*>(address))(b.Alias,actor);
        if (StewardAliasRef(b.Vm,b.Alias)!=actor) return false;
    }
    else
    {
        const auto* address=s_aliasClear.load(std::memory_order_acquire);
        if (!address||!current||current->formID!=e.Actor) return false;
        if (s_aliasClearLong.load(std::memory_order_acquire))
            reinterpret_cast<void(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,void*)>(const_cast<void*>(address))(b.Vm,0,b.Alias);
        else reinterpret_cast<void(__fastcall*)(void*)>(const_cast<void*>(address))(b.Alias);
        if (StewardAliasRef(b.Vm,b.Alias)) return false;
    }
    BSScript::Variable value;value.Set(hire);
    // Exact original auto-property consequence. Native alias package and
    // quest behavior, and the initiating player's dismissal, remain native.
    return b.Vm->SetPropertyValue(bound.Value,"bHaveSteward",value)&&
        ReadStewardChange(e)==CityHouseBinding::ResidentState::Complete;
#else
    return false;
#endif
}
NativeHomePurchase::ResidentPurchase NativeHomePurchase::ResidentChargeContext() noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    return s_residentCharge;
#else
    return {};
#endif
}
CityHouseBinding::ResidentState NativeHomePurchase::ReadResident(const ResidentPurchase& e) noexcept
{
    using R=CityHouseBinding::ResidentState;
#ifdef TP_SKYRIM_1_6_1170
    BSScript::IVirtualMachine* vm{};
    HomeBoundScript bound;
    if (ResolveResident(e,vm,bound))
        if (const auto current=ResidentValue(vm,bound,e.Kind))
        {
            if(e.Actor&&BoundBardHouse(vm,Cast<Actor>(TESForm::GetById(e.Actor)))!=TESForm::GetById(e.Plot))return R::Unknown;
            return CityHouseBinding::ClassifyLiveResident(e.Kind,*current,e.Value,e.Actor!=0);
        }
#endif
    return R::Unknown;
}
bool NativeHomePurchase::ApplyResident(const ResidentPurchase& e) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    const auto* plot=RuntimePlot(e.Plot);
    if (!plot||!CityHouseBinding::ValidLiveResident(plot->Quest,e.Kind,e.Value,e.Actor!=0)) return false;
    BSScript::IVirtualMachine* vm{};
    HomeBoundScript bound;
    if (!ResolveResident(e,vm,bound)) return false;
    const auto current=ResidentValue(vm,bound,e.Kind);
    if (!current||CityHouseBinding::ClassifyLiveResident(e.Kind,*current,e.Value,e.Actor!=0)!=CityHouseBinding::ResidentState::Ready) return false;
    auto* actor=e.Actor?Cast<Actor>(TESForm::GetById(e.Actor)):nullptr;
    if(e.Actor&&BoundBardHouse(vm,actor)!=TESForm::GetById(e.Plot))return false;
    const auto* binding=CityHouseBinding::FindResident(e.Kind);
    BSScript::Variable value;
    if (binding->Count) value.Set(static_cast<int32_t>(e.Value));
    else value.Set(e.Value!=0);
    // Native auto-property is the original saved conditional used by
    // resident actor scripts/packages. Their actual behavior stays native.
    if(!vm->SetPropertyValue(bound.Value,binding->Property,value)||ResidentValue(vm,bound,e.Kind)!=e.Value)return false;
    // Do not call location-based DismissBard or global StopAllSongs on a
    // peer who may be in an unrelated tavern. Native unload handles
    // dismissal; re-evaluate only this loaded local simulator's bard.
    if(actor&&actor->GetExtension()&&actor->GetExtension()->IsLocal()&&actor->GetNiNode())
        if(const auto* address=s_bardEvaluateAddress.load(std::memory_order_acquire))
        {
            if(s_bardEvaluateLong.load(std::memory_order_acquire))
                reinterpret_cast<void(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,Actor*)>(const_cast<void*>(address))(vm,0,actor);
            else reinterpret_cast<void(__fastcall*)(Actor*)>(const_cast<void*>(address))(actor);
        }
    return true;
#else
    return false;
#endif
}

void CharacterService::EvaluateNativeFollowerPackage(Actor* actor) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    // Same registered native, including its observed short/long signature,
    // already used by the native resident package evaluation path.
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    const auto* address=s_bardEvaluateAddress.load(std::memory_order_acquire);
    if(!vm||!address||!actor||!actor->GetExtension()||
       !actor->GetExtension()->IsLocal()||!actor->currentProcess||
       !actor->GetNiNode()||actor->IsDead()||actor->IsDeleted()||
       actor->IsDisabled()||actor->IsStillLoading()||
       !World::Exists()||World::Get().IsLoadingSave()||!World::Get().IsGameThread())return;
    if(s_bardEvaluateLong.load(std::memory_order_acquire))
        reinterpret_cast<void(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,Actor*)>(const_cast<void*>(address))(vm,0,actor);
    else reinterpret_cast<void(__fastcall*)(Actor*)>(const_cast<void*>(address))(actor);
#endif
}

uint32_t NativeHomePurchase::TrophyRecoveryCell() noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    auto* player=PlayerCharacter::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    if (cell&&cell->IsAttached()&&CityHouseBinding::PlotByInteriorCell(cell->formID&0xFFFFFFu))
        return cell->formID;
#endif
    return 0;
}
std::vector<NativeHomePurchase::Trophy> NativeHomePurchase::ReadSavedTrophies(uint32_t id) noexcept
{
    std::vector<Trophy> result;
#ifdef TP_SKYRIM_1_6_1170
    if (!id||TrophyRecoveryCell()!=id) return result;
    auto* player=PlayerCharacter::Get();
    auto* cell=player?player->GetParentCellEx():nullptr;
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if (!cell||!cell->refData.refArray||!dlc||!dlc->IsLoaded()||dlc->IsLite()||
        dlc->GetFormId(id&0xFFFFFFu)!=id) return result;
    const auto plot=CityHouseBinding::PlotByInteriorCell(id&0xFFFFFFu);
    if (!plot||ReadPlot(dlc->GetFormId(plot))!=State::Owned) return result;
    for (uint32_t i=0;i<cell->refData.capacity;++i)
    {
        auto* base=cell->refData.refArray[i].Get();
        if (!base||base->IsTemporary()||base->IsDeleted()||!(base->flags&(1u<<23))||
            !base->baseForm||static_cast<uint32_t>(base->baseForm->formType)!=40) continue;
        TrophyBinding b;
        if (!BindTrophyBase(base->formID,b)||b.Build->GetParentCellEx()!=cell||
            (b.Idle&&b.Idle->IsDisabled())) continue;
        // Discover the actual unique current placed result once. An
        // ambiguous/disabled duplicate is not an empty workbench.
        TESForm* occupant=nullptr;
        bool ambiguous=false;
        for (uint32_t j=0;j<cell->refData.capacity&&!ambiguous;++j)
        {
            auto* candidate=cell->refData.refArray[j].Get();
            if (!TrophyAtMarker(candidate,cell,b)) continue;
            for (uint32_t k=0;k<b.PlaceList->ArrayOfForms.length;++k)
                if (b.PlaceList->ArrayOfForms[k]==candidate->baseForm)
                {
                    if (occupant||candidate->IsDisabled()) ambiguous=true;
                    else occupant=candidate->baseForm;
                    break;
                }
        }
        if (ambiguous||!occupant) continue;
        // Resolve the original token from the installed paired lists;
        // more than one matching recipe is not a unique saved identity.
        TESForm* recipe=nullptr;
        for (uint32_t k=0;k<b.PlaceList->ArrayOfForms.length;++k)
            if (b.PlaceList->ArrayOfForms[k]==occupant)
            {
                if (recipe) {ambiguous=true;break;}
                recipe=b.RecipeList->ArrayOfForms[k];
                if (!recipe) {ambiguous=true;break;}
            }
        if (ambiguous||!recipe) continue;
        const Trophy e{base->formID,recipe->formID};
        if (ReadTrophy(e)==CityHouseBinding::TrophyState::Complete)
            result.push_back(e);
    }
#endif
    return result;
}
CityHouseBinding::TrophyState NativeHomePurchase::ReadTrophy(const Trophy& e) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    // Do not repeatedly resolve an unloaded estate's script lists.
    auto* base=Cast<TESObjectREFR>(TESForm::GetById(e.Base));
    auto* cell=base?base->GetParentCellEx():nullptr;
    if (cell&&!cell->IsAttached()) return CityHouseBinding::TrophyState::Deferred;
    TrophyBinding b;
    if (ResolveTrophy(e,b)) return TrophyReadback(b);
#endif
    return CityHouseBinding::TrophyState::Unknown;
}
bool NativeHomePurchase::ApplyTrophy(const Trophy& e) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    TrophyBinding b;
    const auto* place=s_trophyPlace.load(std::memory_order_acquire);
    const auto* destroy=s_trophyDestroy.load(std::memory_order_acquire);
    const auto* enable=s_stewardEnableAddress.load(std::memory_order_acquire);
    if (!place||!destroy||!enable||!ResolveTrophy(e,b)||
        TrophyReadback(b)!=CityHouseBinding::TrophyState::Ready) return false;
    // Exact original BuildTrophy effects using registered native
    // callbacks. Do not write the master's ambient TrophyBase context:
    // an asynchronous replay could use a different local workbench.
    // Original PSC defaults: count 1, forcePersist false, initiallyDisabled false.
    auto* spawned=s_trophyPlaceLong.load(std::memory_order_acquire)?
        reinterpret_cast<TESObjectREFR*(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,TESObjectREFR*,TESForm*,int32_t,bool,bool)>(const_cast<void*>(place))(b.Vm,0,b.Build,b.Placed,1,false,false):
        reinterpret_cast<TESObjectREFR*(__fastcall*)(TESObjectREFR*,TESForm*,int32_t,bool,bool)>(const_cast<void*>(place))(b.Build,b.Placed,1,false,false);
    if (!spawned||spawned->IsDeleted()||spawned->baseForm!=b.Placed||
        spawned->GetParentCellEx()!=b.Build->GetParentCellEx()) return false;
    if (s_trophyDestroyLong.load(std::memory_order_acquire))
        reinterpret_cast<void(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,TESObjectREFR*,bool)>(const_cast<void*>(destroy))(b.Vm,0,b.Base,true);
    else reinterpret_cast<void(__fastcall*)(TESObjectREFR*,bool)>(const_cast<void*>(destroy))(b.Base,true);
    if (b.Idle)
    {
        if (s_stewardEnableLong.load(std::memory_order_acquire))
            reinterpret_cast<void(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,TESObjectREFR*,bool)>(const_cast<void*>(enable))(b.Vm,0,b.Idle,false);
        else reinterpret_cast<void(__fastcall*)(TESObjectREFR*,bool)>(const_cast<void*>(enable))(b.Idle,false);
    }
    // Never delete a partially created trophy or retry an ambiguous spawn.
    // UpdateLogCount is left to the shared native lumber block; no recipe
    // token or ingredient is granted or consumed here.
    return TrophyReadback(b)==CityHouseBinding::TrophyState::Complete;
#else
    return false;
#endif
}

CityHouseBinding::PieceState NativeHomePurchase::ReadStewardPiece(const StewardPiece& piece) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    StewardPieceBinding b;
    if (ResolveStewardPiece(piece,b))
        if (const auto count=StewardTokenCount(b))
            return CityHouseBinding::ClassifyStewardPiece(b.Flag->f==2.f,b.Marker->IsDisabled(),*count);
#endif
    return CityHouseBinding::PieceState::Unknown;
}
bool NativeHomePurchase::ApplyStewardPiece(const StewardPiece& piece) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    StewardPieceBinding b;
    if (!ResolveStewardPiece(piece,b)) return false;
    const auto count=StewardTokenCount(b);
    const auto* enable=s_stewardEnableAddress.load(std::memory_order_acquire);
    if (!count||!enable||CityHouseBinding::ClassifyStewardPiece(b.Flag->f==2.f,b.Marker->IsDisabled(),*count)!=
        CityHouseBinding::PieceState::Ready) return false;
    auto* storage=Memory::Allocate(sizeof(StewardCompletionArguments));
    if (!storage) return false;
    // Reproduce exactly the three verified native EnableRoomFurniture
    // effects. Never call that time-dependent routine again on the receiver.
    if (s_stewardEnableLong.load(std::memory_order_acquire))
        reinterpret_cast<void(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,TESObjectREFR*,bool)>(const_cast<void*>(enable))(b.Vm,0,b.Marker,false);
    else reinterpret_cast<void(__fastcall*)(TESObjectREFR*,bool)>(const_cast<void*>(enable))(b.Marker,false);
    if (b.Marker->IsDisabled()) {Memory::Free(storage);return false;}
    if (*count==0)
    {
        ScopedInventoryOverride scope;
        b.Chest->AddObjectToContainer(b.Token,nullptr,1,nullptr);
    }
    const auto actual=StewardTokenCount(b);
    if (!actual||*actual!=1) {Memory::Free(storage);return false;}
    BSFixedString script("BYOHHouseBuildingScript"),method("UpdateCompletionStatus");
    void* callback=nullptr;
    // The original method owns spouse/children conditions, chest transfer,
    // bed changes and adoption notifications; never imitate them by flags.
    return b.Vm->DispatchMethodCall2(b.MasterHandle,script,method,
        ::new(storage) StewardCompletionArguments(b.Vm,b.HouseHandle,piece.Room,b.Part),callback);
#else
    return false;
#endif
}

std::optional<NativeHomePurchase::StewardOrder> NativeHomePurchase::DescribeStewardOrder(uint32_t flag) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    auto* mods=ModManager::Get();
    auto* dlc=mods?mods->GetByName("HearthFires.esm"):nullptr;
    if (!dlc||!dlc->IsLoaded()||!flag) return {};
    std::optional<StewardOrder> found;
    for (const auto& plot:CityHouseBinding::Plots)
    {
        const auto id=dlc->GetFormId(plot.Quest);
        for (uint16_t room=1;room<=CityHouseBinding::StewardRoomCount;++room)
        {
            const auto* global=StewardFlag(id,room);
            if (!global||global->formID!=flag||(global->f!=2.f&&global->f!=3.f)) continue;
            if (found) return {}; // ambiguous native binding
            found=StewardOrder{id,room};
        }
    }
    return found;
#else
    return {};
#endif
}
NativeHomePurchase::StewardState NativeHomePurchase::ReadStewardOrder(uint32_t plot,uint16_t room) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    const auto* flag=StewardFlag(plot,room);
    if (flag&&flag->f==1.f) return StewardState::Ready;
    if (flag&&(flag->f==2.f||flag->f==3.f)) return StewardState::Ordered;
#endif
    return StewardState::Unknown;
}
bool NativeHomePurchase::ApplyStewardOrder(uint32_t plot,uint16_t room) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    return SetStewardFlag(StewardFlag(plot,room),1.f,2.f);
#else
    return false;
#endif
}
CityHouseBinding::PieceState NativeHomePurchase::ReadStewardCompletion(uint32_t plot,uint16_t room) noexcept
{
    using P=CityHouseBinding::PieceState;
#ifdef TP_SKYRIM_1_6_1170
    const auto* flag=StewardFlag(plot,room);
    if (!flag||!StewardMarkersComplete(plot,room)) return P::Unknown;
    if (flag->f==3.f) return P::Complete;
    if (flag->f==2.f) return P::Ready;
#endif
    return P::Unknown;
}
bool NativeHomePurchase::ApplyStewardCompletion(uint32_t plot,uint16_t room) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (ReadStewardCompletion(plot,room)==CityHouseBinding::PieceState::Ready)
        return SetStewardFlag(StewardFlag(plot,room),2.f,3.f);
#endif
    return false;
}

std::optional<uint8_t> NativeHomePurchase::ReadRoom(uint32_t cell) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    const auto* room=CityHouseBinding::FindRoom(cell);
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    const auto handle=HouseHandle(vm,HouseQuest());
    HomeBoundScript bound;
    if (!room||!handle||!vm->FindBoundObject(handle,CityHouseBinding::RoomScript,bound.Value)||
        !bound.Value||bound.Value->GetHandle()!=handle) return {};
    auto* policy=vm->GetObjectHandlePolicy();
    if (!policy) return {};
    uint8_t bits=0,mask=1;
    for (const auto* property:{room->ChildProperty,room->AlternativeProperty})
    {
        BSScript::Variable value;
        if (!vm->GetPropertyValue(bound.Value,property,value)) return {};
        auto* object=value.GetObject();
        const auto h=object?object->GetHandle():0;
        constexpr uint32_t refType=61;
        if (!h||!policy->HandleIsType(refType,h)||!policy->IsHandleObjectAvailable(h)) return {};
        const auto* ref=static_cast<TESObjectREFR*>(policy->GetObjectForHandle(refType,h));
        if (!ref||static_cast<uint32_t>(ref->formType)!=refType||ref->IsDeleted()||ref->IsTemporary()) return {};
        if (!ref->IsDisabled()) bits|=mask;
        mask<<=1;
    }
    return bits;
#else
    return {};
#endif
}
bool NativeHomePurchase::ReplayRoom(uint32_t cell,uint16_t choice) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (!CityHouseBinding::ValidRoom(cell,choice)||Read(cell)!=State::Owned) return false;
    const auto markers=ReadRoom(cell);
    if (!markers||*markers==3||*markers==choice) return false;
    const auto* room=CityHouseBinding::FindRoom(cell);
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    const auto handle=HouseHandle(vm,HouseQuest());
    HomeBoundScript bound;
    if (!handle||!vm->FindBoundObject(handle,CityHouseBinding::RoomScript,bound.Value)||
        !bound.Value||bound.Value->GetHandle()!=handle) return false;
    auto* storage=Memory::Allocate(sizeof(EmptyHomeArguments));
    if (!storage) return false;
    BSFixedString scope(CityHouseBinding::RoomScript),method(
        choice==CityHouseBinding::ChildRoom?room->ChildMethod:room->AlternativeMethod);
    void* callback=nullptr;
    return vm->DispatchMethodCall2(handle,scope,method,::new(storage) EmptyHomeArguments,callback);
#else
    return false;
#endif
}
bool NativeHomePurchase::IsFurniture(uint32_t id) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    return RuntimeDecoration(id)!=nullptr;
#else
    return false;
#endif
}
bool NativeHomePurchase::IsPlotQuest(uint32_t quest) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    return RuntimePlot(quest)!=nullptr;
#else
    return false;
#endif
}
NativeHomePurchase::State NativeHomePurchase::Read(uint32_t cellId) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    using S=State;
    if (RuntimePlot(cellId)) return ReadPlot(cellId);
    if (const auto* d=RuntimeDecoration(cellId)) return ReadDecor(*d);
    const auto* house=CityHouseBinding::Find(cellId);
    auto* quest=HouseQuest();
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    auto* cell=TESForm::GetById(cellId);
    auto* player=PlayerCharacter::Get();
    auto* key=house?Cast<TESBoundObject>(TESForm::GetById(house->Key)):nullptr;
    const auto* address=s_cityFactionOwner.load(std::memory_order_acquire);
    if (!house||!quest||quest->IsStopped()||!vm||!cell||
        static_cast<uint32_t>(cell->formType)!=kCellType||!player||!key||
        !s_nativeCall||!s_removeItemNative.load(std::memory_order_acquire)||!address)
        return S::Unknown;
    const auto handle=HouseHandle(vm,quest);
    HomeBoundScript object;
    if (!handle||!vm->FindBoundObject(handle,CityHouseBinding::Script,object.Value)||
        !object.Value||object.Value->GetHandle()!=handle) return S::Unknown;
    BSScript::Variable value;
    if (!vm->GetPropertyValue(object.Value,house->Variable,value)||
        value.type!=BSScript::Variable::kInteger||value.data.i<0) return S::Unknown;
    const auto* owner=s_cityFactionOwnerLong.load(std::memory_order_acquire)?
        reinterpret_cast<TESFaction*(__fastcall*)(BSScript::IVirtualMachine*,uint32_t,const TESForm*)>(const_cast<void*>(address))(vm,0,cell):
        reinterpret_cast<TESFaction*(__fastcall*)(const TESForm*)>(const_cast<void*>(address))(cell);
    const bool faction=owner&&owner->formID==CityHouseBinding::PlayerFaction;
    if (value.data.i>0&&faction&&player->GetItemCountInInventory(key)>0) return S::Owned;
    if (!value.data.i&&!faction&&player->GetItemCountInInventory(key)==0) return S::Unowned;
#endif
    return State::Unknown; // partial/unknown native state is never blindly replayed
}
bool NativeHomePurchase::Replay(uint32_t cellId) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    if (!World::Exists()||World::Get().IsLoadingSave()||Read(cellId)!=State::Unowned) return false;
    auto& runner=World::Get().GetRunner();
    const auto ticket=runner.WorldTicket();
    if (!runner.AllowsWorldTicket(ticket)) return false;
     const auto bit=OperationBit(cellId);
    // Check an earlier accepted dispatch before even considering the TIF
    // marker fallback: a missing bound script is not proof of failure.
    if (!bit||(NativeHomePurchase::PendingWaivers.load(std::memory_order_acquire)&bit)) return false;
    if (RuntimePlot(cellId))
    {
        auto* quest=Cast<TESQuest>(TESForm::GetById(cellId));
        if (!quest||ReadPlot(cellId)!=State::Unowned) return false;
        // The native paid stage owns charter/aliases, map/site, objectives
        // and the original 20-log grant. Do not separately grant logs or
        // invent a stage result. Only the matching native gold call is waived.
        NativeHomePurchase::PendingWaivers.fetch_or(bit,std::memory_order_acq_rel);
        if (!quest->ScriptSetStage(CityHouseBinding::PlotPurchaseStage))
            spdlog::warn("STM plot {:X}: native stage did not report acceptance; await actual ownership",cellId);
        return true; // attempted once; never blindly replay an uncertain stage
    }
    const auto* house=CityHouseBinding::Find(cellId);
    const auto* decor=RuntimeDecoration(cellId);
    auto* game=GameVM::Get();
    auto* vm=game&&!game->inactive?game->virtualMachine:nullptr;
    if (!vm||(!house&&!decor)) return false;
    auto* policy=vm->GetObjectHandlePolicy();
    uint64_t handle{};
    const char* script{};
    const char* fragment{};
    if (house)
    {
        handle=HouseHandle(vm,HouseQuest());
        script=CityHouseBinding::Fragments;
        fragment=house->Fragment;
    }
    else
    {
        auto* info=TESForm::GetById(cellId);
        if (!info||static_cast<uint32_t>(info->formType)!=kInfoType) return false;
        handle=policy?policy->GetHandleForObject(kInfoType,info):0;
        if (!ExactHandle(policy,kInfoType,handle,info)) handle=0;
        script=decor->Script;
        fragment="Fragment_1";
    }
    HomeBoundScript object;
    if (!handle||!vm->FindBoundObject(handle,script,object.Value)||
        !object.Value||object.Value->GetHandle()!=handle)
    {
        // Only the donor's verified non-replaceable, marker-only TIFs have
        // a native known-effect fallback. Never use this for a city purchase,
        // child room, adoption, steward or a rejected/started VM call.
        return decor&&ApplyKnownDecoration(*decor);
    }
    BSScript::IFunctionArguments* args{};
    if (decor)
    {
        auto* storage=Memory::Allocate(sizeof(FurnitureArguments));
        if (!storage) return false;
        args=::new(storage) FurnitureArguments;
    }
    else
    {
        auto* storage=Memory::Allocate(sizeof(EmptyHomeArguments));
        if (!storage) return false;
        args=::new(storage) EmptyHomeArguments;
    }
    BSFixedString scope(script),method(fragment);
    void* callback=nullptr;
    // Install the exact waiver before the VM can execute the QF. On an
    // accepted call it survives a disconnect or readback timeout.
    NativeHomePurchase::PendingWaivers.fetch_or(bit,std::memory_order_acq_rel);
    if (vm->DispatchMethodCall2(handle,scope,method,args,callback)) return true;
    NativeHomePurchase::PendingWaivers.fetch_and(~bit,std::memory_order_acq_rel);
#endif
    return false;
}
bool NativeHomePurchase::Waive(uint32_t cellId) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    const auto bit=OperationBit(cellId);
    return bit&&s_cityCharge==cellId&&World::Exists()&&!World::Get().IsLoadingSave()&&
        (NativeHomePurchase::PendingWaivers.load(std::memory_order_acquire)&bit);
#else
    return false;
#endif
}
void NativeHomePurchase::FinishReplay(uint32_t cellId) noexcept
{
#ifdef TP_SKYRIM_1_6_1170
    // Plot waiver ends at the exact native starter call, not early stage readback.
    if (!RuntimePlot(cellId)&&World::Exists()&&!World::Get().IsLoadingSave())
        NativeHomePurchase::PendingWaivers.fetch_and(~OperationBit(cellId),std::memory_order_acq_rel);
#endif
}

void TP_MAKE_THISCALL(HookRegisterPapyrusFunction, BSScript::IVirtualMachine, NativeFunction* apFunction)
{
    // SKSE plugins can register other subclasses (including std::function
    // callbacks). Only engine-owned vtables have the vanilla callback layout.
    HMODULE owner{};
    if (!apFunction || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(*reinterpret_cast<void* const*>(apFunction)), &owner) ||
        owner != GetModuleHandleW(nullptr))
    {
        TiltedPhoques::ThisCall(RealRegisterPapyrusFunction, apThis, apFunction);
        return;
    }
#ifdef TP_SKYRIM_1_6_1170
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii())
    {
        const auto move=StoryTravel::NativeMove(apFunction->typeName.AsAscii(),apFunction->functionName.AsAscii());
        if (move!=StoryTravel::Move::None)
            s_storyMoves[static_cast<size_t>(move)].store(apFunction,std::memory_order_release);
    }
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ObjectReference")&&
        !_stricmp(apFunction->functionName.AsAscii(),"AddItem"))
        s_addItemNative.store(apFunction,std::memory_order_release);
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ObjectReference")&&
        !_stricmp(apFunction->functionName.AsAscii(),"RemoveItem"))
        s_removeItemNative.store(apFunction,std::memory_order_release);
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ObjectReference"))
    {
        if (!_stricmp(apFunction->functionName.AsAscii(),"Enable")) s_roomEnable.store(apFunction,std::memory_order_release);
        if (!_stricmp(apFunction->functionName.AsAscii(),"Disable")) s_roomDisable.store(apFunction,std::memory_order_release);
        if (apFunction->usesLongSignature<=1&&apFunction->functionAddress)
        {
            const bool longSignature=apFunction->usesLongSignature==1;
            const auto* name=apFunction->functionName.AsAscii();
            if (!_stricmp(name,"GetLinkedRef"))
            {
                s_trophyLinkedLong.store(longSignature,std::memory_order_release);
                s_trophyLinked.store(apFunction->functionAddress,std::memory_order_release);
            }
            if (!_stricmp(name,"PlaceAtMe"))
            {
                s_trophyPlaceLong.store(longSignature,std::memory_order_release);
                s_trophyPlace.store(apFunction->functionAddress,std::memory_order_release);
            }
            if (!_stricmp(name,"SetDestroyed"))
            {
                s_trophyDestroyLong.store(longSignature,std::memory_order_release);
                s_trophyDestroy.store(apFunction->functionAddress,std::memory_order_release);
            }
        }
        if (!_stricmp(apFunction->functionName.AsAscii(),"EnableNoWait")&&apFunction->usesLongSignature<=1)
        {
            s_stewardEnableLong.store(apFunction->usesLongSignature==1,std::memory_order_release);
            s_stewardEnableAddress.store(apFunction->functionAddress,std::memory_order_release);
            s_buildEnableNative.store(apFunction,std::memory_order_release);
        }
        if (!_stricmp(apFunction->functionName.AsAscii(),"DisableNoWait"))
            s_buildDisableNative.store(apFunction,std::memory_order_release);
    }
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"Actor")&&
        !_stricmp(apFunction->functionName.AsAscii(),"EvaluatePackage")&&
        apFunction->functionAddress&&apFunction->usesLongSignature<=1)
    {
        s_bardEvaluateLong.store(apFunction->usesLongSignature==1,std::memory_order_release);
        s_bardEvaluateAddress.store(apFunction->functionAddress,std::memory_order_release);
        s_bardEvaluateNative.store(apFunction,std::memory_order_release);
    }
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ReferenceAlias")&&
        apFunction->functionAddress&&apFunction->usesLongSignature<=1)
    {
        const bool longSignature=apFunction->usesLongSignature==1;
        const auto* name=apFunction->functionName.AsAscii();
        if (!_stricmp(name,"GetReference"))
        {
            s_aliasGetLong.store(longSignature,std::memory_order_release);
            s_aliasGet.store(apFunction->functionAddress,std::memory_order_release);
        }
        if (!_stricmp(name,"ForceRefTo"))
        {
            s_aliasForceLong.store(longSignature,std::memory_order_release);
            s_aliasForce.store(apFunction->functionAddress,std::memory_order_release);
            s_aliasForceNative.store(apFunction,std::memory_order_release);
        }
        if (!_stricmp(name,"Clear"))
        {
            s_aliasClearLong.store(longSignature,std::memory_order_release);
            s_aliasClear.store(apFunction->functionAddress,std::memory_order_release);
            s_aliasClearNative.store(apFunction,std::memory_order_release);
        }
    }
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"GlobalVariable")&&
        !_stricmp(apFunction->functionName.AsAscii(),"SetValue")&&apFunction->usesLongSignature<=1)
    {
        s_stewardSetValueLong.store(apFunction->usesLongSignature==1,std::memory_order_release);
        s_stewardSetValueAddress.store(apFunction->functionAddress,std::memory_order_release);
        s_stewardSetValueNative.store(apFunction,std::memory_order_release);
    }
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"Cell")&&
        !_stricmp(apFunction->functionName.AsAscii(),"GetFactionOwner")&&apFunction->usesLongSignature<=1)
    {
        s_cityFactionOwnerLong.store(apFunction->usesLongSignature==1,std::memory_order_release);
        s_cityFactionOwner.store(apFunction->functionAddress,std::memory_order_release);
    }
#endif
    // Native callback bindings belong to the VM/process, not to an ESS or
    // multiplayer world. The world runner deliberately rejects work at title,
    // during load and across disconnect; it must never discard registration.
    // Publish before the original registration makes the callback callable.
    if(apFunction&&apFunction->functionName.AsAscii()&&apFunction->typeName.AsAscii()&&apFunction->functionAddress&&apFunction->usesLongSignature<=1)
    {
        PapyrusFunctionRegisterEvent event(apFunction->functionName.AsAscii(),apFunction->typeName.AsAscii(),apFunction->functionAddress,apFunction->usesLongSignature==1);
        World::Get().ctx().at<PapyrusService>().HandlePapyrusFunctionEvent(event);
    }
    TiltedPhoques::ThisCall(RealRegisterPapyrusFunction, apThis, apFunction);
}

namespace
{
struct McmSettingFunction final:BSScript::NativeFunction
{
    explicit McmSettingFunction(bool write)
        :NativeFunction(write?"SubmitSharedSetting":"ReadSharedSetting","STMSettingsNative",true,write?2u:1u),Write(write)
    {
        returnType=BSScript::Variable::kInteger;
        parameters.data[0].type=BSScript::Variable::kInteger;
        if(Write)parameters.data[1].type=BSScript::Variable::kInteger;
        pFunction=Write?reinterpret_cast<void*>(&McmGameplaySettings::Submit):reinterpret_cast<void*>(&McmGameplaySettings::Read);
    }
    bool MarshallAndDispatch(BSScript::Variable*,BSScript::IVirtualMachine*,uint32_t,
        BSScript::Variable* result,BSScript::StackFrame* frame) override
    {
        if(!frame||!result)return false;
        const auto page=frame->GetPageForFrame();
        auto* key=frame->GetStackFrameVariable(0,page);
        if(!key||key->type!=BSScript::Variable::kInteger)return false;
        int32_t answer{};
        if(Write)
        {
            auto* value=frame->GetStackFrameVariable(1,page);
            if(!value||value->type!=BSScript::Variable::kInteger)return false;
            answer=McmGameplaySettings::Submit(key->data.i,value->data.i);
        }
        else answer=McmGameplaySettings::Read(key->data.i);
        result->Set<int32_t>(answer);return true;
    }
    bool Write;
};
}

void TP_MAKE_THISCALL(HookBindEverythingToScript, BSScript::IVirtualMachine*)
{
    (*apThis)->BindNativeMethod(new BSScript::IsRemotePlayerFunc("IsRemotePlayer", "SkyrimTogetherUtils", PapyrusFunctions::IsRemotePlayer, BSScript::Variable::kBoolean));
    (*apThis)->BindNativeMethod(new BSScript::IsPlayerFunc("IsPlayer", "SkyrimTogetherUtils", PapyrusFunctions::IsPlayer, BSScript::Variable::kBoolean));
    (*apThis)->BindNativeMethod(new BSScript::DidLaunchSkyrimTogetherFunc("DidLaunchSkyrimTogether", "SkyrimTogetherVerifyLaunchScript", PapyrusFunctions::DidLaunchSkyrimTogether, BSScript::Variable::kBoolean));

    (*apThis)->BindNativeMethod(new McmSettingFunction(false));
    (*apThis)->BindNativeMethod(new McmSettingFunction(true));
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
        POINTER_SKYRIMSE(TRewardNativeCall, rewardNativeCall, 104651);
        s_nativeCall=rewardNativeCall.Get();
        TP_HOOK(&s_nativeCall,HookRewardNativeCall);
#endif
        // TP_HOOK(&RealCompareVariables, HookCompareVariables);
    });
