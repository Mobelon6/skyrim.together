#include <TiltedOnlinePCH.h>
#include <Services/NativeTrade.h>
#include <World.h>
#include <Services/PapyrusService.h>
#include <Services/TransportService.h>
#include <PlayerCharacter.h>
#include <Games/TES.h>
#include <Forms/TESObjectCELL.h>
#include <ExtraData/ExtraContainerChanges.h>
#include <Interface/UI.h>
#include <Games/Overrides.h>
#include <Utils.h>

namespace NativeTrade
{
namespace
{
constexpr uint32_t DisplayRef=0x812,DisplayBase=0x810;
constexpr uint32_t EscrowRef=0x837,EscrowBase=0x836;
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
bool EmptyEscrow(TESObjectREFR& ref) noexcept
{
    // This shortcut is valid ONLY for the verified empty service base.
    const auto* changes=ref.GetContainerChanges();
    if (!changes || !changes->entries) return true;
    for (const auto* row:*changes->entries)
        if (row && (!row->form || row->count!=0)) return false;
    return true;
}
}

TESObjectREFR* Escrow() noexcept { return Resolve(EscrowRef,EscrowBase); }
TESObjectREFR* Display() noexcept { return Resolve(DisplayRef,DisplayBase); }

bool IsServiceContainer(const TESObjectREFR* ref) noexcept
{
    if (!ref || !ref->baseForm || ref->baseForm->formType!=FormType::Container) return false;
    // Most reference hooks never need to look up our plugin.
    const auto low=ref->formID&0xfffu;
    if (low!=DisplayRef && low!=EscrowRef) return false;
    auto* mod=ServiceMod();
    return mod && (ref->formID==mod->GetFormId(DisplayRef) ||
                   ref->formID==mod->GetFormId(EscrowRef));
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
    const auto* native=world.ctx().at<PapyrusService>().Get("ObjectReference","RemoveAllItems");
    if (!native) return ReturnResult::NotReady;
    // Do NOT delete/recreate items. The destination is the actual player,
    // the source is the dedicated persistent escrow in this ESS. The
    // native transfer retains extra data and ownership; never touch display.
    // The existing STR wrapper uses the same native Papyrus function.
    PapyrusFunction<void,TESObjectREFR,TESObjectREFR*,bool,bool> transfer(native);
    ScopedEquipOverride equip;
    const bool hadItems=!EmptyEscrow(*escrow);
    transfer(escrow,player,true,true);
    if (!EmptyEscrow(*escrow))
    {
        spdlog::warn("STM trade escrow {:X}: native return incomplete; remaining items preserved",escrow->formID);
        return ReturnResult::Incomplete;
    }
    if (hadItems) Utils::ShowHudMessage("Оставшиеся вклады обмена возвращены.");
    return ReturnResult::Complete;
}

void RequestIdleRecovery() noexcept { recoverIdle=true; }
void RecoverIdleEscrow(World& world) noexcept
{
    // Offline startup/load/disconnect only. Future active exchange
    // closes will invoke ReturnEscrow explicitly after settling the buffer.
    // Never force-load a cell, or retry a mutation that was not confirmed.
    if (!recoverIdle || world.GetTransport().IsOnline() || world.IsLoadingSave()) return;
    if (!ServiceMod()) return;
    const auto result=ReturnEscrow(world);
    if (result==ReturnResult::NotReady) return;
    recoverIdle=false;
    if (result==ReturnResult::Incomplete)
        Utils::ShowHudMessage("Не все вклады возвращены; остаток сохранён.");
}
}
