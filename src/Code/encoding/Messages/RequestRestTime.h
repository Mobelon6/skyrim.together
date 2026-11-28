#pragma once

#include "Message.h"
#include "Structs/TimeModel.h"
#include "Structs/GameId.h"

struct RequestRestTime final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kRequestRestTime;
    RequestRestTime() : ClientMessage(Opcode) {}

    TimeModel Arrival;
    uint32_t Generation{};
    GameId Bed{0,0};
    bool StartSleep{}, Slept{};
    uint32_t Ticket{};
    // 0 = native observation/result; 1 = acquire/renew; 2 = release.
    uint8_t Admission{};
    void SerializeRaw(Buffer::Writer& writer) const noexcept override
    {
        Arrival.Serialize(writer);
        writer.WriteBits(Generation,32);
        Bed.Serialize(writer);
        writer.WriteBits(StartSleep,1);
        writer.WriteBits(Slept,1);
        writer.WriteBits(Ticket,32);writer.WriteBits(Admission,2);
    }
    void DeserializeRaw(Buffer::Reader& reader) noexcept override
    {
        ClientMessage::DeserializeRaw(reader);
        Arrival.Deserialize(reader);
        uint64_t generation{},start{},slept{};
        reader.ReadBits(generation,32);
        Generation=static_cast<uint32_t>(generation);
        Bed.Deserialize(reader);
        reader.ReadBits(start,1);reader.ReadBits(slept,1);
        StartSleep=start!=0;Slept=slept!=0;
        uint64_t ticket{},admission{};
        reader.ReadBits(ticket,32);reader.ReadBits(admission,2);
        Ticket=static_cast<uint32_t>(ticket);Admission=static_cast<uint8_t>(admission);
    }
};
