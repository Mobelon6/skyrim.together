#include "ActorMagicCaster.h"

#include <Events/SpellCastEvent.h>
#include <Events/InterruptCastEvent.h>

#include <Games/Skyrim/Actor.h>
#include <Games/ActorExtension.h>

#include <World.h>

TP_THIS_FUNCTION(TSpellCast, void, ActorMagicCaster, bool sbSuccess, int32_t auiTargetCount, MagicItem* apSpell);
TP_THIS_FUNCTION(TInterruptCast, void, ActorMagicCaster, bool);

static TSpellCast* RealSpellCast = nullptr;
static TInterruptCast* RealInterruptCast = nullptr;

SpellCastEvent::SpellCastEvent(ActorMagicCaster* caster,uint32_t spell,uint32_t target) noexcept
    : SpellId(spell),DesiredTargetID(target)
{
    if (!caster || !caster->pCasterActor) return;
    auto* actor=caster->pCasterActor;
    CasterFormID=actor->formID;
    CasterHandle=actor->GetHandle().handle.iBits;
    CastingSource=caster->GetCastingSource();
    IsDualCasting=caster->GetIsDualCasting();
}

Actor* SpellCastEvent::ResolveCaster() const noexcept
{
    const auto* nullHandle=TESObjectREFR::GetNullHandle();
    if (!CasterFormID||!CasterHandle||!nullHandle||CasterHandle==*nullHandle) return nullptr;
    auto* ref=TESObjectREFR::GetByHandle(CasterHandle);
    if (!ref||ref->formID!=CasterFormID||ref->IsDeleted()) return nullptr;
    return Cast<Actor>(ref);
}

void TP_MAKE_THISCALL(HookSpellCast, ActorMagicCaster, bool abSuccess, int32_t auiTargetCount, MagicItem* apSpell)
{
    spdlog::debug("HookSpellCast, abSuccess: {}, auiTargetCount: {}, apSpell: {:X}", abSuccess, auiTargetCount, (uint64_t)apSpell);

    // Note: these if guards is how the game does it too
    if (!apThis->pCasterActor)
        return;
    if (!abSuccess)
        return;
    if (!apSpell && !apThis->pCurrentSpell)
        return;

    if (apThis->pCasterActor->GetExtension()->IsRemote())
        return;

    auto* world=World::Exists()?&World::Get():nullptr;
    const auto ticket=world?world->GetRunner().WorldTicket():0;
    uint32_t targetFormId = 0;

    if (apThis->hDesiredTarget)
    {
        TESObjectREFR* pDesiredTarget = TESObjectREFR::GetByHandle(apThis->hDesiredTarget.handle.iBits);
        if (pDesiredTarget)
        {
            targetFormId = pDesiredTarget->formID;
        }
    }

    if (apSpell && world && world->GetRunner().AllowsWorldTicket(ticket))
        world->GetRunner().TriggerAt(ticket,SpellCastEvent(apThis,apSpell->formID,targetFormId));

    TiltedPhoques::ThisCall(RealSpellCast, apThis, abSuccess, auiTargetCount, apSpell);
}

void TP_MAKE_THISCALL(HookInterruptCast, ActorMagicCaster, bool abRefund)
{
    if (auto* actor=apThis->pCasterActor; actor && World::Exists())
    {
        auto& runner=World::Get().GetRunner();
        const auto ticket=runner.WorldTicket();
        if (auto* extended=actor->GetExtension(); extended && extended->IsLocal())
            runner.TriggerAt(ticket,InterruptCastEvent(actor->formID,apThis->eCastingSource));
    }

    TiltedPhoques::ThisCall(RealInterruptCast, apThis, abRefund);
}

static TiltedPhoques::Initializer s_actorMagicCasterHooks(
    []()
    {
        POINTER_SKYRIMSE(TSpellCast, s_spellCast, 34144);
        POINTER_SKYRIMSE(TInterruptCast, s_interruptCast, 34140);

        RealSpellCast = s_spellCast.Get();
        RealInterruptCast = s_interruptCast.Get();

        TP_HOOK(&RealSpellCast, HookSpellCast);
        TP_HOOK(&RealInterruptCast, HookInterruptCast);
    });
