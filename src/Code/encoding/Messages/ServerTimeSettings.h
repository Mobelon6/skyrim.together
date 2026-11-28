#pragma once

#include "Message.h"
#include "Structs/TimeModel.h"
#include "Structs/GameId.h"

struct ServerTimeSettings final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kServerTimeSettings;

    ServerTimeSettings()
        : ServerMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const ServerTimeSettings& achRhs) const noexcept
    {
        return GetOpcode() == achRhs.GetOpcode() && timeModel == achRhs.timeModel && RestCompleted == achRhs.RestCompleted &&
            Generation==achRhs.Generation && SleepPhase==achRhs.SleepPhase && Source==achRhs.Source && Bed==achRhs.Bed &&
            Ticket==achRhs.Ticket && AdmissionGranted==achRhs.AdmissionGranted;
    }

    bool operator!=(const ServerTimeSettings& achRhs) const noexcept
    {
        return !this->operator==(achRhs);
    }

    TimeModel timeModel;
    bool RestCompleted{};
    uint32_t Generation{},Source{};
    // 0 = clock update; 1 = sleep start (timeModel is the start); 2 = targeted
    // completed sleep/clock arrival (Generation is the completed generation);
    // 3 = rest admission response for the current menu ticket.
    uint8_t SleepPhase{};
    GameId Bed{0,0};
    uint32_t Ticket{};
    bool AdmissionGranted{};
};
