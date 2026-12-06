#pragma once

#include "Message.h"
#include <Structs/GameId.h>

struct RequestQuestUpdate final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kRequestQuestUpdate;

    RequestQuestUpdate()
        : ClientMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const RequestQuestUpdate& acRhs) const noexcept
    {
        return GetOpcode() == acRhs.GetOpcode() && Id == acRhs.Id && Stage == acRhs.Stage &&
            Status == acRhs.Status && ClientQuestType == acRhs.ClientQuestType &&
            JournalObjective == acRhs.JournalObjective && CompletedRunOnce == acRhs.CompletedRunOnce &&
            Targets == acRhs.Targets && BindInstance == acRhs.BindInstance && Instance == acRhs.Instance &&
            ExpectedRun == acRhs.ExpectedRun && PhysicalStage == acRhs.PhysicalStage &&
            UnconfirmedStage == acRhs.UnconfirmedStage && RewardToken == acRhs.RewardToken &&
            RewardCommand == acRhs.RewardCommand;
    }

    enum StatusCode : uint8_t
    {
        StageUpdate,
        Started,
        Stopped,
        LocalStageReached
    };

    // Direct native reward coordination, separate from quest history pulls.
    uint64_t RewardToken{};
    String RewardCommand{};
    bool JournalObjective{};
    bool CompletedRunOnce{};
    bool PhysicalStage{}; // actual local fragment observed a geometry effect
    bool UnconfirmedStage{}; // local stage occurred, but fragment completion was not observed
    String Targets{};
    bool BindInstance{};
    uint32_t Instance{};
    uint32_t ExpectedRun{}; // nonzero: join/progress only in this already accepted generation
    GameId Id;
    uint16_t Stage;
    uint8_t Status;
    uint8_t ClientQuestType;
};
