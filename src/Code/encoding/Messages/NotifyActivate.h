#pragma once

#include "Message.h"

#include <Structs/GameId.h>

struct NotifyActivate final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kNotifyActivate;
    NotifyActivate()
        : ServerMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const NotifyActivate& acRhs) const noexcept { return GetOpcode() == acRhs.GetOpcode() && Id == acRhs.Id && ActivatorId == acRhs.ActivatorId && PreActivationOpenState == acRhs.PreActivationOpenState && QuestId==acRhs.QuestId && QuestItem==acRhs.QuestItem && QuestAlias==acRhs.QuestAlias && QuestStage==acRhs.QuestStage && PickupCount==acRhs.PickupCount && WorkbenchOp==acRhs.WorkbenchOp && WorkbenchNonce==acRhs.WorkbenchNonce; }

    GameId Id;
    uint32_t ActivatorId{};
    uint8_t PreActivationOpenState{};
    enum : uint8_t { WorkbenchGranted=1, WorkbenchBusy=2, PersonalOwner=3 };
    uint8_t WorkbenchOp{};
    uint32_t WorkbenchNonce{};
    // QuestId is nonzero only for a confirmed native protected original.
    // Id already identifies its exact placed reference, not its base form.
    GameId QuestId{},QuestItem{};
    uint32_t QuestAlias{},PickupCount{};
    uint16_t QuestStage{};
};
