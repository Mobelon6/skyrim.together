#include <Structs/Inventory.h>
#include <Structs/WireRead.h>
#include <limits>
#include <TiltedCore/Serialization.hpp>

using TiltedPhoques::Serialization;

void Inventory::EffectItem::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteFloat(aWriter, Magnitude);
    Serialization::WriteVarInt(aWriter, Area);
    Serialization::WriteVarInt(aWriter, Duration);
    Serialization::WriteFloat(aWriter, RawCost);
    EffectId.Serialize(aWriter);
}

bool Inventory::EffectItem::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    return Float(aReader,Magnitude)&&Int32(aReader,Area)&&Int32(aReader,Duration)&&
        Float(aReader,RawCost)&&Id(aReader,EffectId);
}

void Inventory::Entry::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    BaseId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, Count);

    Serialization::WriteFloat(aWriter, ExtraCharge);
    Serialization::WriteBool(aWriter, HasChargeData());

    ExtraEnchantId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, ExtraEnchantCharge);
    Serialization::WriteVarInt(aWriter, EnchantData.Effects.size());
    for (const EffectItem& effect : EnchantData.Effects)
    {
        effect.Serialize(aWriter);
    }

    Serialization::WriteFloat(aWriter, ExtraHealth);

    ExtraPoisonId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, ExtraPoisonCount);

    Serialization::WriteVarInt(aWriter, ExtraSoulLevel);

    Serialization::WriteBool(aWriter, EnchantData.IsWeapon);
    Serialization::WriteBool(aWriter, ExtraEnchantRemoveUnequip);
    Serialization::WriteBool(aWriter, ExtraWorn);
    Serialization::WriteBool(aWriter, ExtraWornLeft);
    Serialization::WriteBool(aWriter, IsQuestItem);
    Serialization::WriteBool(aWriter, !HasUsableNameData());
    Serialization::WriteString(aWriter, HasUsableNameData()?ExtraName:String{});
}

bool Inventory::Entry::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    Entry decoded{};
    uint32_t charge{},effectCount{};
    if (!Id(aReader,decoded.BaseId)||!Int32(aReader,decoded.Count)||
        !Float(aReader,decoded.ExtraCharge)||!Bits(aReader,decoded.ExtraChargePresent,1)||
        !Id(aReader,decoded.ExtraEnchantId)||!UInt32(aReader,charge)||charge>0xffffu||
        !UInt32(aReader,effectCount)) return false;
    decoded.ExtraEnchantCharge=static_cast<uint16_t>(charge);
    // Do not allocate or iterate on the basis of an unverified wire count:
    // each successful record consumes actual bytes.
    for (uint32_t i=0;i<effectCount;++i)
    {
        EffectItem effect{};
        if (!effect.Deserialize(aReader)) return false;
        decoded.EnchantData.Effects.push_back(effect);
    }
    if (!Float(aReader,decoded.ExtraHealth)||!Id(aReader,decoded.ExtraPoisonId)||
        !UInt32(aReader,decoded.ExtraPoisonCount)||!Int32(aReader,decoded.ExtraSoulLevel)||
        !Bits(aReader,decoded.EnchantData.IsWeapon,1)||!Bits(aReader,decoded.ExtraEnchantRemoveUnequip,1)||
        !Bits(aReader,decoded.ExtraWorn,1)||!Bits(aReader,decoded.ExtraWornLeft,1)||
        !Bits(aReader,decoded.IsQuestItem,1)||!Bits(aReader,decoded.ExtraNameUnresolved,1)||
        !WireRead::String(aReader,decoded.ExtraName)) return false;
    if (!decoded.HasUsableNameData()) {decoded.ExtraNameUnresolved=true;decoded.ExtraName.clear();}
    *this=std::move(decoded);
    return true;
}

bool Inventory::operator==(const Inventory& acRhs) const noexcept
{
    return Entries == acRhs.Entries;
}

bool Inventory::operator!=(const Inventory& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

bool Inventory::Entry::operator==(const Inventory::Entry& acRhs) const noexcept
{
    return BaseId == acRhs.BaseId && Count == acRhs.Count && IsExtraDataEquals(acRhs);
}

bool Inventory::Entry::operator!=(const Inventory::Entry& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void Inventory::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Entries.size());
    for (const Entry& entry : Entries)
    {
        entry.Serialize(aWriter);
    }

    CurrentMagicEquipment.Serialize(aWriter);
}

bool Inventory::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    Inventory decoded{};
    uint32_t count{};
    if (!UInt32(aReader,count)) return false;
    for (uint32_t i=0;i<count;++i)
    {
        Entry entry{};
        if (!entry.Deserialize(aReader)) return false;
        decoded.Entries.push_back(std::move(entry));
    }
    bool left{},right{},shout{};
    auto& magic=decoded.CurrentMagicEquipment;
    if (!Bits(aReader,left,1)||!Bits(aReader,right,1)||!Bits(aReader,shout,1)||
        (left&&!Id(aReader,magic.LeftHandSpell))||(right&&!Id(aReader,magic.RightHandSpell))||
        (shout&&!Id(aReader,magic.Shout))) return false;
    *this=std::move(decoded);
    return true;
}

std::optional<Inventory::Entry> Inventory::GetEntryById(GameId& aItemId) const noexcept
{
    auto entry = std::find_if(Entries.begin(), Entries.end(), [aItemId](auto entry) { return entry.BaseId == aItemId; });
    if (entry == Entries.end())
        return std::nullopt;

    return {*entry};
}

int32_t Inventory::GetEntryCountById(GameId& aItemId) const noexcept
{
    auto entry = GetEntryById(aItemId);
    if (!entry)
        return 0;

    return entry->Count;
}

int32_t Inventory::AddOrRemoveEntry(const Entry& item) noexcept
{
    if (!item.BaseId || !item.HasUsableNameData() || item.Count==0) return 0;
    if (item.Count>0)
    {
        for (auto& entry:Entries)
            if (entry.Count>0 && entry.CanBeMerged(item) &&
                item.Count<=std::numeric_limits<int32_t>::max()-entry.Count)
            {
                entry.Count+=item.Count;
                return item.Count;
            }
        Entries.push_back(item);
        return item.Count;
    }
    int64_t remaining=-static_cast<int64_t>(item.Count);
    for (auto it=Entries.begin();it!=Entries.end() && remaining;)
    {
        if (it->Count<=0 || !it->CanBeMerged(item)) {++it;continue;}
        const auto debit=static_cast<int32_t>(std::min<int64_t>(it->Count,remaining));
        it->Count-=debit;
        remaining-=debit;
        if (!it->Count) it=Entries.erase(it);
        else ++it;
    }
    return static_cast<int32_t>(item.Count+remaining);
}

void Inventory::UpdateEquipment(const Inventory& acNewInventory) noexcept
{
    while (true)
    {
        auto wornEntry = std::find_if(Entries.begin(), Entries.end(), [](auto& aEntry) { return aEntry.IsWorn(); });
        if (wornEntry == Entries.end())
            break;

        wornEntry->ExtraWorn = wornEntry->ExtraWornLeft = false;
    }

    for (const auto& newEntry : acNewInventory.Entries)
    {
        if (!newEntry.IsWorn())
            continue;

        auto entry = std::find_if(Entries.begin(), Entries.end(), [&newEntry](auto& aEntry) { return aEntry.BaseId == newEntry.BaseId; });

        // This shouldn't happen
        if (entry == Entries.end())
            continue;

        entry->ExtraWorn = newEntry.ExtraWorn;
        entry->ExtraWornLeft = newEntry.ExtraWornLeft;
    }

    CurrentMagicEquipment = acNewInventory.CurrentMagicEquipment;
}

void Inventory::RemoveByFilter(std::function<bool(const Entry&)> aFilter) noexcept
{
    Entries.erase(std::remove_if(Entries.begin(), Entries.end(), aFilter), Entries.end());
}

bool Inventory::ContainsQuestItems() const noexcept
{
    for (const auto& entry : Entries)
    {
        if (entry.IsQuestItem)
            return true;
    }
    return false;
}