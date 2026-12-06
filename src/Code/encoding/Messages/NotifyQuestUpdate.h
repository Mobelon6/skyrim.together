#pragma once

#include "Message.h"
#include <Structs/GameId.h>

struct NotifyQuestUpdate final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kNotifyQuestUpdate;

    NotifyQuestUpdate()
        : ServerMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const NotifyQuestUpdate& acRhs) const noexcept { return GetOpcode() == acRhs.GetOpcode() && Id == acRhs.Id && Stage == acRhs.Stage && Status == acRhs.Status && ClientQuestType == acRhs.ClientQuestType && SharedRun == acRhs.SharedRun && Speaker == acRhs.Speaker && Encounter == acRhs.Encounter && Subject == acRhs.Subject && Targets == acRhs.Targets && CheckInstance == acRhs.CheckInstance && ExpectedInstance == acRhs.ExpectedInstance && RecoveryWitness == acRhs.RecoveryWitness && Delivery == acRhs.Delivery && RewardToken == acRhs.RewardToken && RewardState == acRhs.RewardState; }

    enum StatusCode : uint8_t
    {
        StageUpdate,
        Started,
        Stopped
    };

    enum class DeliveryKind : uint8_t { History, Live, LiveWithoutHistory, LocalOnly };
    // Only the server's direct native-event path may mark a notice live.
    // A catch-up offer is not interchangeable with a new observed event.
    DeliveryKind Delivery{DeliveryKind::History};
    uint64_t RewardToken{}; // live accepted stage, never a recovery ticket
    String RewardState{}; // nonempty only on a reward state reply
    uint32_t SharedRun{}, Speaker{}, Encounter{};
    GameId Subject{};
    String Targets{};
    String RecoveryWitness{}; // server-signed live result, not a durable ACK
    uint32_t LocalInstance{}; // client only; never serialized
    bool CheckInstance{};
    uint32_t ExpectedInstance{};
    GameId Id;
    uint16_t Stage;
    uint8_t Status;
    uint8_t ClientQuestType;
};
