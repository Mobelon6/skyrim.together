#pragma once

#include "Message.h"

#include <Structs/GameId.h>

struct ActivateRequest final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kActivateRequest;

    ActivateRequest()
        : ClientMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const ActivateRequest& acRhs) const noexcept { return Id == acRhs.Id && ActivatorId == acRhs.ActivatorId && CellId == acRhs.CellId && PreActivationOpenState == acRhs.PreActivationOpenState && QuestId==acRhs.QuestId && QuestItem==acRhs.QuestItem && QuestAlias==acRhs.QuestAlias && QuestStage==acRhs.QuestStage && PickupCount==acRhs.PickupCount && GetOpcode() == acRhs.GetOpcode(); }

    GameId Id;
    GameId CellId;
    uint32_t ActivatorId;
    uint8_t PreActivationOpenState;
    // QuestId is nonzero only for a confirmed native protected original.
    // Id already identifies its exact placed reference, not its base form.
    GameId QuestId{},QuestItem{};
    uint32_t QuestAlias{},PickupCount{};
    uint16_t QuestStage{};
};
