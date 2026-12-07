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

    bool operator==(const ActivateRequest& acRhs) const noexcept { return Id == acRhs.Id && ActivatorId == acRhs.ActivatorId && CellId == acRhs.CellId && PreActivationOpenState == acRhs.PreActivationOpenState && QuestId==acRhs.QuestId && QuestItem==acRhs.QuestItem && QuestAlias==acRhs.QuestAlias && QuestStage==acRhs.QuestStage && PickupCount==acRhs.PickupCount && WorkbenchOp==acRhs.WorkbenchOp && WorkbenchNonce==acRhs.WorkbenchNonce && GetOpcode() == acRhs.GetOpcode(); }

    GameId Id;
    GameId CellId;
    uint32_t ActivatorId{};
    uint8_t PreActivationOpenState{};
    enum : uint8_t { ReserveWorkbench=1, ReleaseWorkbench=2, ReserveConstructionWorkbench=3, PersonalClaim=4, PersonalRelease=5, PersonalReset=6 };
    static constexpr bool WorkbenchConflict(bool sameRef,bool heldConstruction,bool requestedConstruction,bool sameParty) noexcept
    {return sameRef||(sameParty&&heldConstruction&&requestedConstruction);}
    uint8_t WorkbenchOp{};
    uint32_t WorkbenchNonce{};
    // QuestId is nonzero only for a confirmed native protected original.
    // Id already identifies its exact placed reference, not its base form.
    GameId QuestId{},QuestItem{};
    uint32_t QuestAlias{},PickupCount{};
    uint16_t QuestStage{};
};
