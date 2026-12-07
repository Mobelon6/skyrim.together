#pragma once

#include "Message.h"

#include <Structs/Inventory.h>
#include <Structs/LiveDropWire.h>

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
        return GetOpcode() == acRhs.GetOpcode() && ServerId == acRhs.ServerId && OwnershipEpoch == acRhs.OwnershipEpoch && Item == acRhs.Item && Drop == acRhs.Drop && Ground==acRhs.Ground && ContainerId==acRhs.ContainerId && ContainerGeneration==acRhs.ContainerGeneration;
    }

    uint32_t ServerId{};
    uint32_t OwnershipEpoch{};
    Inventory::Entry Item{};
    LiveDropWire Ground{};
    GameId ContainerId{};
    uint32_t ContainerGeneration{};
    bool Drop = false;
};
