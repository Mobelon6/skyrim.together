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
#include <Forms/TESQuest.h>
#include <Services/QuestRewardClient.h>
#include <Services/QuestPhysicalStageClient.h>
#include <Forms/TESObjectCELL.h>
#include <array>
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
#ifdef TP_SKYRIM_1_6_1170
TP_THIS_FUNCTION(TRewardNativeCall, BSScript::CallResult, BSScript::NativeFunctionBase,
                 void*, void*, BSScript::IVirtualMachine*, bool);
TRewardNativeCall* s_nativeCall{};
std::atomic<const void*> s_addItemNative{};
// Only physical reference operations, never a catalogue of quests or objects.
constexpr const char* s_geometryMethods[]={"Enable","Disable","EnableNoWait","DisableNoWait",
    "Lock","SetOpen","SetDestroyed","MoveTo","MoveToMyEditorLocation","MoveToNode",
    "MoveToInteractionLocation","SetPosition","SetAngle","SetScale","SetMotionType",
    "TranslateTo","PlayAnimation","PlayAnimationAndWait"};
std::array<std::atomic<const void*>,std::size(s_geometryMethods)> s_geometryNatives{};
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

void ObserveGeometryCall(const void* function,void* stackArgument) noexcept
{
    if (!function||!stackArgument||!World::Exists()||World::Get().IsLoadingSave()) return;
    size_t index=std::size(s_geometryMethods);
    for (size_t i=0;i<std::size(s_geometryMethods);++i)
        if (function==s_geometryNatives[i].load(std::memory_order_acquire)) {index=i;break;}
    if (index==std::size(s_geometryMethods)) return;
    auto* stack=*static_cast<RewardStack**>(stackArgument);
    auto* frame=stack?stack->Top:nullptr;
    auto* gameVM=GameVM::Get();
    auto* policy=gameVM&&gameVM->virtualMachine?gameVM->virtualMachine->GetObjectHandlePolicy():nullptr;
    if (!frame||!frame->Parent||!policy) return;
    auto* self=frame->Self.GetObject();
    const auto handle=self?self->GetHandle():0;
    if (!handle||!policy->IsHandleObjectAvailable(handle)) return;
    auto* player=PlayerCharacter::Get();
    if (!player) return;
    bool travel=false;
    const bool moves=index>=7&&index<=15;
    if (moves&&policy->HandleIsType(static_cast<uint32_t>(Actor::Type),handle)&&
        policy->GetObjectForHandle<Actor>(handle)==player) travel=true;
    if (!travel)
    {
        constexpr uint32_t refrType=61;
        if (!policy->HandleIsType(refrType,handle)) return;
        auto* object=static_cast<TESObjectREFR*>(policy->GetObjectForHandle(refrType,handle));
        if (!object||static_cast<uint32_t>(object->formType)!=refrType||object->IsDeleted()||!object->baseForm) return;
        const auto type=static_cast<uint8_t>(object->baseForm->formType);
        // Activator, door, static/static collection/movable static only.
        // No loose inventory, NPC, container or furniture. Remote decoration
        // changes do not become local passage barriers merely on Enable.
        if (type!=0x18&&type!=0x1d&&type!=0x22&&type!=0x23&&type!=0x24) return;
        auto* cell=player->GetParentCellEx();
        if (!cell||object->GetParentCellEx()!=cell||!cell->IsAttached()) return;
        if ((index==0||index==2)&&!object->IsDisabled()) return;
        if ((index==1||index==3)&&object->IsDisabled()) return;
    }
    // Bound the walk. Identify a genuine QF owner through its native handle,
    // not the name of a quest or the object ID.
    unsigned depth{};
    for (auto* caller=frame->Previous;caller&&caller->Parent==frame->Parent&&depth++<32;caller=caller->Previous)
    {
        if (!caller->Function) continue;
        const auto* script=caller->Function->GetObjectTypeName().AsAscii();
        const auto* method=caller->Function->GetName().AsAscii();
        if (!script||!method||_strnicmp(script,"qf_",3)||_strnicmp(method,"fragment_",9)) continue;
        auto* object=caller->Self.GetObject();
        const auto qh=object?object->GetHandle():0;
        constexpr auto qt=static_cast<uint32_t>(FormType::QuestItem);
        if (!qh||!policy->HandleIsType(qt,qh)||!policy->IsHandleObjectAvailable(qh)) return;
        auto* quest=static_cast<TESQuest*>(policy->GetObjectForHandle(qt,qh));
        if (!quest||quest->IsTemporary()||(quest->flags&TESQuest::AllowRepeatStages)||!quest->currentStage) return;
        ObserveNativeQuestGeometry(quest->formID,quest->currentInstanceID,quest->currentStage,travel);
        return;
    }
}
BSScript::CallResult TP_MAKE_THISCALL(HookRewardNativeCall, BSScript::NativeFunctionBase,
    void* stackArgument,void* logger,BSScript::IVirtualMachine* vm,bool flag)
{
    struct Restore
    {
        NativeRewardContext Previous;
        ~Restore(){s_rewardContext=Previous;}
    } restore{s_rewardContext};
    s_rewardContext={};
    ObserveGeometryCall(apThis,stackArgument);
    if (apThis==s_addItemNative.load(std::memory_order_acquire)&&stackArgument)
    {
        auto* stack=*static_cast<RewardStack**>(stackArgument);
        auto* frame=stack?stack->Top:nullptr;
        auto* caller=frame?frame->Previous:nullptr;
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
    return TiltedPhoques::ThisCall(s_nativeCall,apThis,stackArgument,logger,vm,flag);
}
#endif
}
NativeRewardContext CurrentNativeReward() noexcept {return s_rewardContext;}

void TP_MAKE_THISCALL(HookRegisterPapyrusFunction, BSScript::IVirtualMachine, NativeFunction* apFunction)
{
#ifdef TP_SKYRIM_1_6_1170
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ObjectReference")&&
        !_stricmp(apFunction->functionName.AsAscii(),"AddItem"))
        s_addItemNative.store(apFunction,std::memory_order_release);
    if (apFunction&&apFunction->typeName.AsAscii()&&apFunction->functionName.AsAscii()&&
        !_stricmp(apFunction->typeName.AsAscii(),"ObjectReference"))
        for (size_t i=0;i<std::size(s_geometryMethods);++i)
            if (!_stricmp(apFunction->functionName.AsAscii(),s_geometryMethods[i]))
                s_geometryNatives[i].store(apFunction,std::memory_order_release);
#endif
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
        POINTER_SKYRIMSE(TRewardNativeCall, rewardNativeCall, 104651);
        s_nativeCall=rewardNativeCall.Get();
        TP_HOOK(&s_nativeCall,HookRewardNativeCall);
#endif
        // TP_HOOK(&RealCompareVariables, HookCompareVariables);
    });
