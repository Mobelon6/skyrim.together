#pragma once

#include "MagicEquipment.h"
#include <cstddef>

using TiltedPhoques::Buffer;
using TiltedPhoques::String;
using TiltedPhoques::Vector;

struct Inventory
{
    struct EffectItem
    {
        float Magnitude{};
        int32_t Area{};
        int32_t Duration{};
        float RawCost{};
        GameId EffectId{};

        bool operator==(const EffectItem& rhs) const noexcept
        {
            return Magnitude == rhs.Magnitude && Area == rhs.Area && Duration == rhs.Duration &&
                   RawCost == rhs.RawCost && EffectId == rhs.EffectId;
        }

        void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
        void Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;
    };

    struct EnchantmentData
    {
        bool IsWeapon{};
        Vector<EffectItem> Effects{};
    };

    struct Entry
    {
        GameId BaseId{};
        int32_t Count{};

        float ExtraCharge{};
        // Missing charge extra and an explicitly exhausted enchantment are different.
        bool ExtraChargePresent{};
        bool HasChargeData() const noexcept { return ExtraChargePresent || ExtraCharge != 0.f; }

        GameId ExtraEnchantId{};
        uint16_t ExtraEnchantCharge{};
        EnchantmentData EnchantData{};

        float ExtraHealth{};

        GameId ExtraPoisonId{};
        uint32_t ExtraPoisonCount{};

        int32_t ExtraSoulLevel{};

        bool ExtraEnchantRemoveUnequip{};
        bool ExtraWorn{};
        bool ExtraWornLeft{};
        bool IsQuestItem{};
        // Only the explicit custom prefix, not Skyrim's derived temper
        // suffix, translated base name or a quest-owned display message.
        String ExtraName{};
        bool ExtraNameUnresolved{};
        static constexpr std::size_t MaxNameBytes=1024;
        bool HasUsableNameData() const noexcept
        {
            return !ExtraNameUnresolved&&ExtraName.size()<=MaxNameBytes&&
                ExtraName.find('\0')==String::npos;
        }

        bool operator==(const Entry& acRhs) const noexcept;
        bool operator!=(const Entry& acRhs) const noexcept;

        void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
        void Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;

        bool ContainsExtraData() const noexcept { return !IsExtraDataEquals(Entry{}); }

        bool HasResolvedEnchantEffects() const noexcept
        {
            if (EnchantData.Effects.empty()) return false;
            for (const auto& effect : EnchantData.Effects)
                if (!effect.EffectId) return false;
            return true;
        }

        bool EnchantmentEquals(const Entry& rhs) const noexcept
        {
            const bool dynamic = ExtraEnchantId.ModId == 0xFFFFFFFFu;
            const bool otherDynamic = rhs.ExtraEnchantId.ModId == 0xFFFFFFFFu;
            if (dynamic != otherDynamic) return false;
            if (!dynamic) return ExtraEnchantId == rhs.ExtraEnchantId;
            // Temporary FormIDs belong to a local game, not a shared identity.
            if (HasResolvedEnchantEffects() && rhs.HasResolvedEnchantEffects())
                return EnchantData.IsWeapon == rhs.EnchantData.IsWeapon && EnchantData.Effects == rhs.EnchantData.Effects;
            // Preserve equality for roundtrips without pretending that an
            // unresolved temporary enchantment can be merged across clients.
            return ExtraEnchantId == rhs.ExtraEnchantId && EnchantData.IsWeapon == rhs.EnchantData.IsWeapon &&
                   EnchantData.Effects == rhs.EnchantData.Effects;
        }

        bool CanBeMerged(const Entry& acRhs) const noexcept
        {
            if ((ExtraEnchantId.ModId == 0xFFFFFFFFu && !HasResolvedEnchantEffects()) ||
                (acRhs.ExtraEnchantId.ModId == 0xFFFFFFFFu && !acRhs.HasResolvedEnchantEffects())) return false;
            return HasUsableNameData() && acRhs.HasUsableNameData() &&
                BaseId == acRhs.BaseId && IsExtraDataEquals(acRhs);
        }

        bool IsExtraDataEquals(const Entry& acRhs) const noexcept
        {
            // TODO: the whole server side state thing is very flawed
            // since many of these things can and will change, like poison id or charge
            // or the fact that the enchant id can be temp
            return HasChargeData() == acRhs.HasChargeData() && ExtraCharge == acRhs.ExtraCharge && EnchantmentEquals(acRhs) && ExtraEnchantCharge == acRhs.ExtraEnchantCharge && ExtraEnchantRemoveUnequip == acRhs.ExtraEnchantRemoveUnequip && ExtraHealth == acRhs.ExtraHealth && ExtraPoisonId == acRhs.ExtraPoisonId &&
                   ExtraPoisonCount == acRhs.ExtraPoisonCount && ExtraSoulLevel == acRhs.ExtraSoulLevel && ExtraWorn == acRhs.ExtraWorn && ExtraWornLeft == acRhs.ExtraWornLeft && IsQuestItem == acRhs.IsQuestItem &&
                   ExtraNameUnresolved == acRhs.ExtraNameUnresolved && ExtraName == acRhs.ExtraName;
        }

        bool IsWorn() const noexcept { return ExtraWorn || ExtraWornLeft; }
    };

    bool operator==(const Inventory& acRhs) const noexcept;
    bool operator!=(const Inventory& acRhs) const noexcept;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    void Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;

    std::optional<Entry> GetEntryById(GameId& aItemId) const noexcept;
    int32_t GetEntryCountById(GameId& aItemId) const noexcept;

    void RemoveByFilter(std::function<bool(const Entry&)> aFilter) noexcept;
    int32_t AddOrRemoveEntry(const Entry& acEntry) noexcept;
    void UpdateEquipment(const Inventory& acNewInventory) noexcept;
    bool ContainsQuestItems() const noexcept;

    Vector<Entry> Entries{};
    MagicEquipment CurrentMagicEquipment{};
};
