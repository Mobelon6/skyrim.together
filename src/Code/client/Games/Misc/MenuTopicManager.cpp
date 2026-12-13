#include <Services/NativeTrade.h>
#include "MenuTopicManager.h"

#include <TESObjectREFR.h>
#include <Forms/TESTopicInfo.h>
#include <World.h>
#include <Services/CharacterService.h>
#include <Interface/UI.h>
#include <Forms/TESQuest.h>
#include <Utils.h>

TP_THIS_FUNCTION(TPlayDialogueOption, bool, MenuTopicManager, int32_t aIndex);
static TPlayDialogueOption* RealPlayDialogueOption = nullptr;

MenuTopicManager* MenuTopicManager::Get() noexcept
{
    POINTER_SKYRIMSE(MenuTopicManager*, s_singleton, 401099);
    return *s_singleton.Get();
}

bool MenuTopicManager::IsPlayerDialogueSpeaker(const TESObjectREFR* apSpeaker) noexcept
{
    if (!apSpeaker)
        return false;

    const auto* pManager = Get();
    // lastSpeaker survives menu closure; using it here would also capture
    // subsequent ambient speech from a remotely owned NPC.
    return pManager && pManager->IsCurrentSpeaker(apSpeaker->GetHandle());
}

namespace
{
bool IsNativeHireOption(const TESTopicInfo* info)
{
    if (!info) return false;
    bool freeSlot=false,potential=false;
    unsigned count=0;
    for (const auto* c=info->conditions.pHead;c && ++count<=1024;c=c->pNext)
    {
        if ((c->function!=74 && c->function!=71) || !c->params[0] || (c->flags&0x1E) ||
            c->object!=0 || c->GetOpCode()!=TESConditionItem::OpCode::kEqualTo) continue;
        const auto form=static_cast<const TESForm*>(c->params[0])->formID;
        if (c->function==74 && form==0xBCC98 && c->comparisonValue==0.f) freeSlot=true;
        if (c->function==71 && form==0x5C84D && c->comparisonValue==1.f) potential=true;
    }
    const auto topic=info->parentTopic?info->parentTopic->formID:0;
    return freeSlot && (potential || topic==0xB0EE6 || topic==0xBCC84 || topic==0x104F1B || topic==0x9BE49);
}
bool NativeDialogueOpen(const MenuTopicManager* menu)
{
    auto* ui=UI::Get();
    return menu && menu->menuOpen && ui && ui->GetMenuOpen(BSFixedString("Dialogue Menu"));
}
bool DialogueWorldReady() noexcept
{
    return World::Exists()&&!World::Get().IsLoadingSave()&&World::Get().GetTransport().IsOnline();
}
bool DialogueWorldTicketReady(uint64_t ticket) noexcept
{
    return DialogueWorldReady()&&World::Get().GetRunner().AllowsWorldTicket(ticket);
}
}

bool MenuTopicManager::ResumeNativeHire(uint32_t form,uint32_t topic) noexcept
{
    if (!DialogueWorldReady()||!World::Get().IsGameThread()) return false;
    const auto ticket=World::Get().GetRunner().WorldTicket();
    if (!DialogueWorldTicketReady(ticket)) return false;
    if (!NativeDialogueOpen(this) || !pOptions) return false;
    const auto* npc=TESObjectREFR::GetByHandle(speaker.handle.iBits);
    if (!npc || npc->formID!=form || npc->IsDeleted() || npc->IsDisabled() || npc->IsStillLoading()) return false;
    int index=0;
    for (auto* option:*pOptions)
    {
        if (option && option->text && option->quest && option->info && option->info->formID==topic && IsNativeHireOption(option->info))
        {
            auto& service=World::Get().GetCharacterService();
            service.ObserveNativeDialogue();
            const String text=option->text;
            // Do not access menu option storage after native code changes it.
            // Never retry a hire merely because its native return is false.
            const bool accepted=TiltedPhoques::ThisCall(RealPlayDialogueOption,this,index);
            if (accepted&&DialogueWorldTicketReady(ticket))
                service.PublishAcceptedDialogue(text);
            return true;
        }
        ++index;
    }
    return false;
}

bool TP_MAKE_THISCALL(HookPlayDialogueOption, MenuTopicManager, int32_t aIndex)
{
    // Do not observe or defer native dialogue in a suspended/absent world.
    // The original option must remain available, including solo play.
    if (!DialogueWorldReady()||!World::Get().IsGameThread())
        return TiltedPhoques::ThisCall(RealPlayDialogueOption,apThis,aIndex);
    const auto ticket=World::Get().GetRunner().WorldTicket();
    if (!DialogueWorldTicketReady(ticket))
        return TiltedPhoques::ThisCall(RealPlayDialogueOption,apThis,aIndex);
    uint32_t outcomeToken{};
    String selectedText;
    if (apThis->pOptions)
    {
        int i = 0;
        for (auto option : *apThis->pOptions)
        {
            if (i == aIndex)
            {
                if (!option) break;
                if (option->text) selectedText=option->text;
#ifdef TP_SKYRIM_1_6_1170
                if (NativeDialogueOpen(apThis) && option->info && option->quest)
                    if (const auto* npc=TESObjectREFR::GetByHandle(apThis->speaker.handle.iBits))
                    {
                        auto& service=World::Get().GetCharacterService();
                        if (NativeTrade::IsTradeOption(option->quest->formID,option->info->formID))
                        {
                            const auto handle=apThis->speaker.handle.iBits;
                            const auto form=npc->formID;
                            service.CancelNativeHire();
                            const bool accepted=[&]{
                                NativeTrade::DialogueScope scope(form);
                                return TiltedPhoques::ThisCall(RealPlayDialogueOption,apThis,aIndex);
                            }();
                            if (accepted && DialogueWorldTicketReady(ticket))
                                NativeTrade::QueueDialogueTrade(handle,form);
                            return accepted;
                        }
                        service.ObserveNativeDialogue();
                        const bool hire=IsNativeHireOption(option->info);
                        if (service.IsForeignFollower(npc->formID) && (hire || option->quest->formID==0x750BA))
                        {
                            service.CancelNativeHire();
                            Utils::ShowHudMessage("Этот спутник уже сопровождает другого игрока.");
                            return false;
                        }
                        if (hire && service.BeginNativeHire(npc->formID,option->info->formID)) return false;
                        outcomeToken=service.BeginDialogueOutcome(npc->formID,option->info->formID,option->quest->formID);
                    }
#endif
                break;
            }
            i++;
        }

    }

    // Any selection that proceeds normally supersedes a pending hire.
    // In particular an option without quest/info must not leave the old
    // reservation able to resume later in the same dialogue.
    if (DialogueWorldTicketReady(ticket))
        World::Get().GetCharacterService().CancelNativeHire();
    const bool accepted=TiltedPhoques::ThisCall(RealPlayDialogueOption, apThis, aIndex);
    if (!DialogueWorldTicketReady(ticket)) return accepted;
    if (accepted)
    {
        if (!selectedText.empty()) World::Get().GetCharacterService().PublishAcceptedDialogue(selectedText);
    }
    else if (outcomeToken) World::Get().GetCharacterService().CancelDialogueOutcome(outcomeToken);
    return accepted;
}

namespace
{
// Only evaluate native follower-dialogue conditions differently for the
// occupied speaker. No write to the real follower count or faction.
struct FollowerConditionContext { TESObjectREFR* action; TESObjectREFR* target; TESQuest* quest; };
static_assert(offsetof(FollowerConditionContext,quest)==0x10);
TP_THIS_FUNCTION(TFollowerCondition,bool,TESConditionItem,FollowerConditionContext&);
static TFollowerCondition* RealFollowerCondition{};
bool TP_MAKE_THISCALL(HookFollowerCondition,TESConditionItem,FollowerConditionContext& context)
{
    const auto fn=apThis->function;
    if (DialogueWorldReady() && (fn==74 || fn==71) && apThis->params[0] && !(apThis->flags&0x1E) && apThis->object==0 &&
        apThis->GetOpCode()==TESConditionItem::OpCode::kEqualTo && context.action && context.quest && context.quest->formID==0x750BA)
    {
        const auto* menu=MenuTopicManager::Get();
        if (menu && menu->IsCurrentSpeaker(context.action->GetHandle()) &&
            World::Get().GetCharacterService().IsForeignFollower(context.action->formID))
        {
            const auto param=static_cast<const TESForm*>(apThis->params[0])->formID;
            if (fn==74 && param==0xBCC98) return apThis->comparisonValue==1.f;
            if (fn==71 && param==0x5C84E) return apThis->comparisonValue==0.f;
        }
    }
    return TiltedPhoques::ThisCall(RealFollowerCondition,apThis,context);
}
}

static TiltedPhoques::Initializer s_menuTopicHooks(
    []()
    {
        POINTER_SKYRIMSE(TPlayDialogueOption, s_playDialogueOption, 35269);

        RealPlayDialogueOption = s_playDialogueOption.Get();

        TP_HOOK(&RealPlayDialogueOption, HookPlayDialogueOption);
#ifdef TP_SKYRIM_1_6_1170
        POINTER_SKYRIMSE(TFollowerCondition,checkFollowerCondition,29924);
        RealFollowerCondition=checkFollowerCondition.Get();
        TP_HOOK(&RealFollowerCondition,HookFollowerCondition);
#endif
    });
