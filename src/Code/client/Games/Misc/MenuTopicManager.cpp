#include "MenuTopicManager.h"

#include <Events/PlayerDialogueEvent.h>
#include <TESObjectREFR.h>
#include <Forms/TESTopicInfo.h>
#include <World.h>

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

bool TP_MAKE_THISCALL(HookPlayDialogueOption, MenuTopicManager, int32_t aIndex)
{
    uint32_t outcomeToken{};
    if (apThis->pOptions)
    {
        int i = 0;
        const char* pText = nullptr;
        for (auto option : *apThis->pOptions)
        {
            if (i == aIndex)
            {
                if (!option) break;
                pText = option->text;
#ifdef TP_SKYRIM_1_6_1170
                if (apThis->menuOpen && option->info && option->quest)
                    if (const auto* npc=TESObjectREFR::GetByHandle(apThis->speaker.handle.iBits))
                        outcomeToken=World::Get().GetCharacterService().BeginDialogueOutcome(npc->formID,option->info->formID,option->quest->formID);
#endif
                break;
            }
            i++;
        }

        if (pText != nullptr)
            World::Get().GetRunner().Trigger(PlayerDialogueEvent(pText));
    }

    const bool accepted=TiltedPhoques::ThisCall(RealPlayDialogueOption, apThis, aIndex);
    if (!accepted && outcomeToken) World::Get().GetCharacterService().CancelDialogueOutcome(outcomeToken);
    return accepted;
}

static TiltedPhoques::Initializer s_menuTopicHooks(
    []()
    {
        POINTER_SKYRIMSE(TPlayDialogueOption, s_playDialogueOption, 35269);

        RealPlayDialogueOption = s_playDialogueOption.Get();

        TP_HOOK(&RealPlayDialogueOption, HookPlayDialogueOption);
    });
