#pragma once
#include <Structs/Inventory.h>
#include <TiltedCore/Serialization.hpp>
#include <cmath>

namespace TradeWire
{
enum Kind : uint8_t { Invite, Invited, Offer, Accept, Open, Deposit, Take,
                      TakeAll, Grant, Received, Debit, Stock, Close, RescueInvite, RescueOpen };
constexpr size_t MaxStacks=128;
struct Event
{
    uint8_t Op{};
    uint32_t Session{},Peer{},Nonce{};
    Inventory::Entry Item{};
    bool operator==(const Event&) const noexcept=default;
    void Serialize(TiltedPhoques::Buffer::Writer& w) const noexcept
    {
        w.WriteBits(Op,4);
        for (auto v:{Session,Peer,Nonce}) TiltedPhoques::Serialization::WriteVarInt(w,v);
        Item.Serialize(w);
    }
    void Deserialize(TiltedPhoques::Buffer::Reader& r) noexcept
    {
        uint64_t op{};r.ReadBits(op,4);Op=static_cast<uint8_t>(op);
        for (auto* v:{&Session,&Peer,&Nonce}) *v=TiltedPhoques::Serialization::ReadVarInt(r)&0xffffffffu;
        Item.Deserialize(r);
    }
};
inline bool Supported(const Inventory::Entry& e) noexcept
{
    if (!e.BaseId || e.BaseId.ModId==0xffffffffu || e.Count<=0 ||
        e.IsQuestItem || e.IsWorn() || !e.HasUsableNameData() || !std::isfinite(e.ExtraCharge) ||
        e.ExtraCharge<0 || !std::isfinite(e.ExtraHealth) || e.ExtraHealth<0 ||
        e.ExtraSoulLevel<0 || e.ExtraSoulLevel>5 ||
        e.ExtraPoisonId.ModId==0xffffffffu || e.EnchantData.Effects.size()>16 ||
        (e.ExtraEnchantId.ModId==0xffffffffu && !e.HasResolvedEnchantEffects())) return false;
    for (const auto& effect:e.EnchantData.Effects)
        if (!effect.EffectId || effect.EffectId.ModId==0xffffffffu ||
            !std::isfinite(effect.Magnitude) || !std::isfinite(effect.RawCost)) return false;
    return true;
}
}
