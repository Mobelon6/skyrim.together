#pragma once

#include "Message.h"

#include <Structs/Inventory.h>
#include <common/LiveDropMotion.h>

struct NotifyInventoryChanges final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kNotifyInventoryChanges;

    NotifyInventoryChanges()
        : ServerMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const NotifyInventoryChanges& acRhs) const noexcept
    {
        return GetOpcode() == acRhs.GetOpcode() && ServerId == acRhs.ServerId && OwnershipEpoch == acRhs.OwnershipEpoch && Item == acRhs.Item && Drop == acRhs.Drop && DropToken == acRhs.DropToken && DropRemaining == acRhs.DropRemaining && Motion == acRhs.Motion && DropSnapshot == acRhs.DropSnapshot && DropLocationEpoch == acRhs.DropLocationEpoch;
    }

    uint32_t ServerId{};
    uint32_t OwnershipEpoch{};
    Inventory::Entry Item{};
    bool Drop = false;
    uint64_t DropToken{};
    uint32_t DropRemaining{};
    LiveDropMotion::Sample Motion{};
    String DropSnapshot;
    uint64_t DropLocationEpoch{};
};
