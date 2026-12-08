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

    bool operator==(const RequestQuestUpdate& acRhs) const noexcept { return GetOpcode() == acRhs.GetOpcode() && Id == acRhs.Id && Stage == acRhs.Stage && Status == acRhs.Status && ClientQuestType == acRhs.ClientQuestType && JournalQuest==acRhs.JournalQuest && Repeat==acRhs.Repeat && Instance==acRhs.Instance && Targets==acRhs.Targets && LocalStage==acRhs.LocalStage && RewardCandidate==acRhs.RewardCandidate && RewardToken==acRhs.RewardToken && RewardItem==acRhs.RewardItem && RewardPlayer==acRhs.RewardPlayer && HomePart==acRhs.HomePart && HomeIndex==acRhs.HomeIndex && HomeTicket==acRhs.HomeTicket && HomeSequence==acRhs.HomeSequence && HomeBalance==acRhs.HomeBalance; }

    enum StatusCode : uint8_t
    {
        StageUpdate,
        Started,
        Stopped,
        RewardObserved,
        RewardChoose,
        RewardKept,
        HomePurchased,
        HomeFurnished,
        HomePlotPurchased,
        HomeRoomChanged,
        HomeStewardOrdered,
        HomeStewardPiece,
        HomeStewardCompleted,
        HomeTrophyBuilt,
        HomeResidentPurchased,
        HomeStewardChanged,
        HomeLumberReport,
        HomeLumberDelta,
        HomeConstructionPiece,
        HomeStateRequest,
        HomeStateReport,
        HomeSavedConstructionPiece,
        QuestStateReport
    };

    GameId Id;
    uint16_t Stage{};
    uint8_t Status{};
    uint8_t ClientQuestType{};
    bool JournalQuest{};
    bool Repeat{};
    uint32_t Instance{};
    TiltedPhoques::String Targets{}; // repeat target tuple or exact QuestStateReport prefix
    bool RewardCandidate{};
    bool LocalStage{}; // actual geometry or unconfirmed native fragments; do not execute remotely
    uint32_t RewardToken{};
    GameId RewardItem{};
    uint32_t RewardPlayer{};
    GameId HomePart{};
    uint16_t HomeIndex{};
    uint32_t HomeTicket{},HomeSequence{},HomeBalance{};
};
