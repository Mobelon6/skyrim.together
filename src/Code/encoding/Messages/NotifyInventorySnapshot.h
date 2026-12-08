#pragma once

#include "Message.h"
#include <Structs/Inventory.h>

struct NotifyInventorySnapshot final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kNotifyInventorySnapshot;

    NotifyInventorySnapshot()
        : ServerMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const NotifyInventorySnapshot& acRhs) const noexcept
    {
        return GetOpcode() == acRhs.GetOpcode() && ServerId == acRhs.ServerId && OwnershipEpoch == acRhs.OwnershipEpoch && CurrentInventory == acRhs.CurrentInventory && CorpseRecovery==acRhs.CorpseRecovery && CorpseReference==acRhs.CorpseReference && CorpseCell==acRhs.CorpseCell && CorpsePick==acRhs.CorpsePick && CorpseGeneration==acRhs.CorpseGeneration && CorpseBasis==acRhs.CorpseBasis;
    }

    uint32_t ServerId{};
    uint32_t OwnershipEpoch{};
    Inventory CurrentInventory{};
    bool CorpseRecovery{};
    // Stable placed reference metadata; no dependency on a remote ECS entity.
    GameId CorpseReference{},CorpseCell{},CorpsePick{};
    uint32_t CorpseGeneration{};
    uint8_t CorpseBasis{};
};
