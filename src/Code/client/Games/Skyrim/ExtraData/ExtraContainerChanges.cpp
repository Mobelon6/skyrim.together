#include <TiltedOnlinePCH.h>

#include <ExtraData/ExtraContainerChanges.h>
#include <Services/SavedInventoryEvidence.h>
#include <Services/PendingInventorySave.h>
#include <Events/InventoryChangeEvent.h>
#include <Games/Overrides.h>
#include <SaveLoad.h>
#include <TESObjectREFR.h>
#include <World.h>
#include <VersionDb.h>

void ExtraContainerChanges::Data::Save(BGSSaveFormBuffer* apBuffer)
{
    TP_THIS_FUNCTION(TSaveFunc, void*, ExtraContainerChanges::Data, BGSSaveFormBuffer*);

    POINTER_SKYRIMSE(TSaveFunc, s_save, 16142);

    TiltedPhoques::ThisCall(s_save, this, apBuffer);
}

void ExtraContainerChanges::Data::Load(BGSLoadFormBuffer* apBuffer)
{
    TP_THIS_FUNCTION(TLoadFunc, void*, ExtraContainerChanges::Data, BGSLoadFormBuffer*);

    POINTER_SKYRIMSE(TLoadFunc, s_load, 16143);

    TiltedPhoques::ThisCall(s_load, this, apBuffer);
}

bool ExtraContainerChanges::Entry::IsQuestObject() noexcept
{
    TP_THIS_FUNCTION(TIsQuestObject, bool, ExtraContainerChanges::Entry);

    POINTER_SKYRIMSE(TIsQuestObject, s_isQuestObject, 16005);

    return TiltedPhoques::ThisCall(s_isQuestObject, this);
}

TESObjectARMO* ExtraContainerChanges::Data::GetArmor(uint32_t aSlotId) noexcept
{
    TP_THIS_FUNCTION(TGetArmor, TESObjectARMO*, ExtraContainerChanges::Data, uint32_t);

    POINTER_SKYRIMSE(TGetArmor, s_getArmor, 16113);

    return TiltedPhoques::ThisCall(s_getArmor, this, aSlotId);
}

#ifdef TP_SKYRIM_1_6_1170
namespace
{
// Existing STR wrapper above calls the same native deserializer (16143).
// Observe actual container change-data loading, not the mere existence of
// an initialized inventory. Ignore STR's own network save/load override.
TP_THIS_FUNCTION(TNativeContainerLoad,void*,ExtraContainerChanges::Data,BGSLoadFormBuffer*);
static TNativeContainerLoad* RealNativeContainerLoad{};
void* TP_MAKE_THISCALL(HookNativeContainerLoad,ExtraContainerChanges::Data,BGSLoadFormBuffer* buffer)
{
    const bool native=buffer && World::Exists() && World::Get().IsLoadingSave() &&
        !ScopedSaveLoadOverride::IsOverriden();
    auto* result=TiltedPhoques::ThisCall(RealNativeContainerLoad,apThis,buffer);
    if (native && apThis->entries && apThis->parent &&
        buffer->form==apThis->parent && apThis->parent->baseForm &&
        (apThis->parent->baseForm->formType==FormType::Container ||
         apThis->parent->formType==FormType::Character) && apThis->parent->formID!=0x14)
        SavedInventoryEvidence::Remember(apThis->parent->formID);
    return result;
}
// CommonLibSSE-NG InventoryChanges::InitLeveledItems (AE 16129).
// Observe the completed native generation; never invoke it to obtain stock.
TP_THIS_FUNCTION(TNativeLeveledItems,void,ExtraContainerChanges::Data);
static TNativeLeveledItems* RealNativeLeveledItems{};
void TP_MAKE_THISCALL(HookNativeLeveledItems,ExtraContainerChanges::Data)
{
    TiltedPhoques::ThisCall(RealNativeLeveledItems,apThis);
    auto* ref=apThis->parent;
    if(ref&&apThis->entries&&ref->baseForm&&ref->baseForm->formType==FormType::Container&&
       !ref->IsTemporary()&&!ref->IsDeleted()&&World::Exists()&&
       !World::Get().IsLoadingSave()&&(World::Get().GetTransport().IsOnline()||PendingInventorySave::Has(ref->formID))&&
       !ScopedSaveLoadOverride::IsOverriden()&&!ScopedInventoryOverride::IsOverriden())
        World::Get().GetRunner().Trigger(NativeContainerObservedEvent{ref->formID,true});
}
TiltedPhoques::Initializer s_nativeContainerLoad([]()
{
    POINTER_SKYRIMSE(TNativeContainerLoad,load,16143);
    RealNativeContainerLoad=load.Get();
    TP_HOOK(&RealNativeContainerLoad,HookNativeContainerLoad);
    if(VersionDb::Get().GetLoadedVersionString()=="1.6.1170.0")
    {
        RealNativeLeveledItems=reinterpret_cast<TNativeLeveledItems*>(VersionDb::Get().FindAddressById(16129));
        if(RealNativeLeveledItems){TP_HOOK(&RealNativeLeveledItems,HookNativeLeveledItems);}
    }
});
}
#endif
