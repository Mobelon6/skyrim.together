#pragma once

#include "Message.h"
#include <Structs/Inventory.h>
#include <common/LiveDropMotion.h>

struct RequestInventoryChanges final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kRequestInventoryChanges;

    RequestInventoryChanges()
        : ClientMessage(Opcode)
    {
    }

    virtual ~RequestInventoryChanges() = default;

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const RequestInventoryChanges& acRhs) const noexcept
    {
        return GetOpcode() == acRhs.GetOpcode() && ServerId == acRhs.ServerId && OwnershipEpoch == acRhs.OwnershipEpoch && Item == acRhs.Item && Drop == acRhs.Drop && UpdateClients == acRhs.UpdateClients && QuestId == acRhs.QuestId && QuestRef == acRhs.QuestRef && QuestAlias == acRhs.QuestAlias && QuestInitialEvidence == acRhs.QuestInitialEvidence && DropToken == acRhs.DropToken && Motion == acRhs.Motion && DropPlacement == acRhs.DropPlacement;
    }

    uint32_t ServerId{};
    uint32_t OwnershipEpoch{};
    Inventory::Entry Item{};
    GameId QuestId{}, QuestRef{};
    uint32_t QuestAlias{};
    uint64_t DropToken{};
    LiveDropMotion::Sample Motion{};
    String DropPlacement;
    bool QuestInitialEvidence{};
    bool Drop = false;
    bool UpdateClients = true;
};
