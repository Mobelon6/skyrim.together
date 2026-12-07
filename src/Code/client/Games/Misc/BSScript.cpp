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

BSScript::CallResult TP_MAKE_THISCALL(HookRewardNativeCall, BSScript::NativeFunctionBase,
    void* stackArgument,void* logger,BSScript::IVirtualMachine* vm,bool flag)
{
    struct Restore
    {
        NativeRewardContext Previous;
        ~Restore(){s_rewardContext=Previous;}
    } restore{s_rewardContext};
    s_rewardContext={};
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
