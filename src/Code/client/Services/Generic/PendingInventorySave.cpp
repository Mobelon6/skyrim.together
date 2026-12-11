#include <TiltedOnlinePCH.h>
#include <Services/PendingInventorySave.h>
#include <Systems/ModSystem.h>
#include <Structs/ObjectData.h>
#include <SharedContainerDelta.h>
#include <STMCoSaveFormat.h>
#include <Windows.h>
#include <utility>

namespace
{
using namespace STMCoSave;
template<class T> T API(const char* name) noexcept
{
    const auto dll=GetModuleHandleW(L"STMCoSave.dll");
    return dll?reinterpret_cast<T>(GetProcAddress(dll,name)):nullptr;
}
using ReadAPI=uint32_t(*)(uint32_t,void*,uint32_t);
using PutAPI=bool(*)(const void*,uint32_t);
using FormAPI=void(*)(uint32_t);
bool Fetch(uint32_t form,Bytes& bytes) 
{
    auto read=API<ReadAPI>("STMCoSaveRead");
    if(!read)return false;
    const auto size=read(form,nullptr,0);
    if(size<sizeof(Header)||size>MaxRecord)return false;
    bytes.resize(size);
    return read(form,bytes.data(),size)==size&&Valid(bytes);
}
uint32_t Flags(uint32_t form) noexcept
{
    if(const auto flags=API<uint32_t(*)(uint32_t)>("STMCoSaveFlags"))return flags(form);
    // Older optional adapters remain usable without changing the saved
    // record format. Only that compatibility path reads the whole record.
    try
    {
        Bytes bytes;Header h{};size_t pos=0;
        return Fetch(form,bytes)&&STMCoSave::Read(bytes,pos,h)?h.Flags:0;
    }
    catch(...) {return 0;}
}
bool LocalId(ModSystem& mods,const GameId& id,uint32_t& form) noexcept
{
    if(!id){form=0;return true;}
    GameId check{};
    form=mods.GetGameId(id);
    return StaticForm(form)&&mods.GetServerModId(form,check)&&check==id;
}
bool NetworkId(ModSystem& mods,uint32_t form,GameId& id) noexcept
{
    if(!form){id={};return true;}
    return StaticForm(form)&&mods.GetServerModId(form,id)&&id&&mods.GetGameId(id)==form;
}
bool Decode(ModSystem& mods,const Bytes& bytes,Header& h,Inventory& inventory,uint32_t& pick)
{
    size_t pos=0;
    if(!STMCoSave::Read(bytes,pos,h))return false;
    pick=0;
    if((h.Flags&Corpse)&&!STMCoSave::Read(bytes,pos,pick))return false;
    Inventory result{};
    for(uint32_t i=0;i<h.Count;++i)
    {
        Item item{};
        if(!STMCoSave::Read(bytes,pos,item))return false;
        Inventory::Entry entry{};
        if(!NetworkId(mods,item.Base,entry.BaseId)||!entry.BaseId||
           !NetworkId(mods,item.Poison,entry.ExtraPoisonId)||
           !NetworkId(mods,item.Enchant,entry.ExtraEnchantId))return false;
        if(item.Flags&DynamicEnchant)entry.ExtraEnchantId=GameId{0xffffffffu,0};
        entry.Count=item.Count;entry.ExtraCharge=item.Charge;entry.ExtraHealth=item.Health;
        entry.ExtraChargePresent=(item.Flags&ChargePresent)!=0;
        entry.ExtraPoisonCount=item.PoisonCount;entry.ExtraEnchantCharge=static_cast<uint16_t>(item.EnchantCharge);
        entry.ExtraSoulLevel=item.Soul;entry.ExtraEnchantRemoveUnequip=(item.Flags&RemoveUnequip)!=0;
        entry.EnchantData.IsWeapon=(item.Flags&Weapon)!=0;
        for(uint32_t j=0;j<item.Effects;++j)
        {
            Effect effect{};Inventory::EffectItem native{};
            if(!STMCoSave::Read(bytes,pos,effect)||!NetworkId(mods,effect.Form,native.EffectId)||
                !native.EffectId)return false;
            native.Magnitude=effect.Magnitude;native.RawCost=effect.RawCost;
            native.Area=effect.Area;native.Duration=effect.Duration;
            entry.EnchantData.Effects.push_back(native);
        }
        if(item.NameBytes>bytes.size()-pos)return false;
        entry.ExtraName.assign(reinterpret_cast<const char*>(bytes.data()+pos),item.NameBytes);
        pos+=item.NameBytes;
        result.Entries.push_back(std::move(entry));
    }
    if(pos!=bytes.size())return false;
    inventory=std::move(result);return true;
}
bool Encode(ModSystem& mods,Header h,const Inventory& inventory,Bytes& bytes,uint32_t pick)
{
    h.Count=0;Append(bytes,h);
    if(h.Flags&Corpse)Append(bytes,pick);
    for(const auto& entry:inventory.Entries)
    {
        if(entry.IsQuestItem)continue; // native protected originals remain local
        if(++h.Count>MaxEntries||entry.Count<=0||entry.IsWorn()||!entry.HasUsableNameData()||
           entry.EnchantData.Effects.size()>MaxEffects)return false;
        Item item{};
        if(!LocalId(mods,entry.BaseId,item.Base)||!item.Base||
           !LocalId(mods,entry.ExtraPoisonId,item.Poison))return false;
        if(entry.ExtraEnchantId.ModId==0xffffffffu)
        {
            if(!entry.HasResolvedEnchantEffects())return false;
            item.Flags|=DynamicEnchant;
        }
        else if(!LocalId(mods,entry.ExtraEnchantId,item.Enchant))return false;
        item.Count=entry.Count;item.Charge=entry.ExtraCharge;item.Health=entry.ExtraHealth;
        item.PoisonCount=entry.ExtraPoisonCount;item.EnchantCharge=entry.ExtraEnchantCharge;
        item.Soul=entry.ExtraSoulLevel;
        if(entry.HasChargeData())item.Flags|=ChargePresent;
        if(entry.EnchantData.IsWeapon)item.Flags|=Weapon;
        if(entry.ExtraEnchantRemoveUnequip)item.Flags|=RemoveUnequip;
        item.Effects=static_cast<uint32_t>(entry.EnchantData.Effects.size());
        item.NameBytes=static_cast<uint32_t>(entry.ExtraName.size());
        Append(bytes,item);
        for(const auto& effect:entry.EnchantData.Effects)
        {
            Effect native{};
            if(!LocalId(mods,effect.EffectId,native.Form)||!native.Form)return false;
            native.Magnitude=effect.Magnitude;native.RawCost=effect.RawCost;
            native.Area=effect.Area;native.Duration=effect.Duration;Append(bytes,native);
        }
        bytes.insert(bytes.end(),entry.ExtraName.begin(),entry.ExtraName.end());
        if(bytes.size()>MaxRecord)return false;
    }
    Replace(bytes,0,h);return Valid(bytes);
}
}
bool PendingInventorySave::Any() noexcept
{
    const auto any=API<bool(*)()>("STMCoSaveAny");return any&&any();
}
bool PendingInventorySave::Has(uint32_t form) noexcept
{
    const auto read=API<ReadAPI>("STMCoSaveRead");return read&&read(form,nullptr,0)!=0;
}
bool PendingInventorySave::Restored(uint32_t form) noexcept
{
    return (Flags(form)&STMCoSave::Restored)!=0;
}
bool PendingInventorySave::Conflicted(uint32_t form) noexcept
{
    return (Flags(form)&Conflict)!=0;
}
void PendingInventorySave::Detach() noexcept
{
    if(auto detach=API<void(*)()>("STMCoSaveDetach"))detach();
}
void PendingInventorySave::Erase(uint32_t form) noexcept
{
    if(auto erase=API<FormAPI>("STMCoSaveErase"))erase(form);
}
void PendingInventorySave::MarkConflict(uint32_t form) noexcept
{
    if(auto conflict=API<FormAPI>("STMCoSaveConflict"))conflict(form);
}
void PendingInventorySave::MarkLocalAddition(uint32_t form) noexcept
{
    if(auto addition=API<FormAPI>("STMCoSaveLocalAddition"))addition(form);
    else MarkConflict(form); // older optional adapter retains its conservative behavior
}
void PendingInventorySave::MarkLocalWithdrawal(uint32_t form,uint32_t base) noexcept
{
    if(auto withdrawal=API<void(*)(uint32_t,uint32_t)>("STMCoSaveLocalWithdrawal"))withdrawal(form,base);
    else MarkConflict(form);
}
bool PendingInventorySave::Store(ModSystem& mods,const ObjectData& data,bool exactCycle,bool corpse,uint32_t pick) noexcept
{
    try
    {
        auto put=API<PutAPI>("STMCoSavePut");
        if(!put||!data.HasInventory||!data.InventoryGeneration)return false;
        Header h{};
        if(!LocalId(mods,data.Id,h.Form)||!h.Form||!LocalId(mods,data.CellId,h.Cell)||!h.Cell)return false;
        if(data.VendorInventory)h.Flags|=Vendor;
        if(corpse){if(pick&&!StaticForm(pick))return false;h.Flags|=Corpse;}
        if(exactCycle)h.Flags|=ExactCycle;
        Inventory candidate=data.CurrentInventory;
        if(corpse)NormalizeCorpseItems(candidate);
        Bytes previous;
        // A saved pending result must not be overwritten by a peer's newly
        // generated baseline. If two saved candidates conflict, use D-12.
        // Confirmed live state in an established local cycle is authoritative.
        if(Fetch(h.Form,previous))
        {
            Header old{};Inventory saved{};
            size_t pos=0;
            uint32_t oldPick{};
            if(!STMCoSave::Read(previous,pos,old)||old.Cell!=h.Cell||
                ((old.Flags&Corpse)!=0)!=corpse)return false;
            if(corpse&&(!STMCoSave::Read(previous,pos,oldPick)||oldPick!=pick))return false;
            // A confirmed local mutation after the pending snapshot
            // invalidates its exact-cycle evidence. A subsequent server
            // snapshot alone cannot establish that the mutation is included.
            if(old.Flags&Conflict)
            {
                // Latest confirmed live remainder supersedes the older
                // pending remainder for this established shared cycle.
                // Keep the conflict with local native state nonetheless.
                if(data.InventoryBasis!=ObjectData::LiveInventory||!exactCycle)
                {
                    if(!Decode(mods,previous,old,saved,oldPick))return false;
                    if(data.InventoryBasis!=ObjectData::GeneratedInventory&&!MergeSavedInventory(saved,candidate))
                        return false;
                    candidate=std::move(saved);
                }
                h.Flags|=Conflict|STMCoSave::Restored;
                h.Flags&=~ExactCycle;
            }
            else if((old.Flags&STMCoSave::Restored)&&
                (data.InventoryBasis!=ObjectData::LiveInventory||!exactCycle))
            {
                if(!Decode(mods,previous,old,saved,oldPick))return false;
                if(data.InventoryBasis!=ObjectData::GeneratedInventory&&!MergeSavedInventory(saved,candidate))
                    return false;
                candidate=std::move(saved);
                h.Flags|=old.Flags&(STMCoSave::Restored|Conflict);
                h.Flags&=~ExactCycle;
            }
        }
        Bytes bytes;
        if(!Encode(mods,h,candidate,bytes,pick))return false;
        return put(bytes.data(),static_cast<uint32_t>(bytes.size()));
    }
    catch(...) {return false;}
}
bool PendingInventorySave::IsCorpse(uint32_t form) noexcept
{
    return (Flags(form)&Corpse)!=0;
}
bool PendingInventorySave::Read(ModSystem& mods,uint32_t form,uint32_t cell,bool vendor,
    Inventory& inventory,bool& exactCycle,bool corpse,uint32_t pick,bool* conflict) noexcept
{
    try
    {
        Bytes bytes;Header h{};uint32_t savedPick{};
        if(!Fetch(form,bytes)||!Decode(mods,bytes,h,inventory,savedPick)||h.Form!=form||h.Cell!=cell||
           ((h.Flags&Vendor)!=0&&!vendor)||((h.Flags&Conflict)&&!conflict)||
           ((h.Flags&Corpse)!=0)!=corpse||(corpse&&savedPick!=pick))return false;
        if(conflict)*conflict=(h.Flags&Conflict)!=0;
        // A detached or loaded snapshot has no current-session authority,
        // including records from older optional adapters.
        exactCycle=(h.Flags&ExactCycle)!=0&&(h.Flags&(Conflict|STMCoSave::Restored))==0;
        return true;
    }
    catch(...) {return false;}
}
