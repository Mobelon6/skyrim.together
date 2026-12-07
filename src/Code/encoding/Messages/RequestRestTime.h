#pragma once
#include "Message.h"
#include "Structs/TimeModel.h"
struct RequestRestTime final : ClientMessage
{
    static constexpr ClientOpcode Opcode=kRequestRestTime;
    RequestRestTime():ClientMessage(Opcode){}
    TimeModel Start{},Arrival{};
    uint32_t Revision{};
    void SerializeRaw(Buffer::Writer& w) const noexcept override
    {Start.Serialize(w);Arrival.Serialize(w);w.WriteBits(Revision,32);}
    void DeserializeRaw(Buffer::Reader& r) noexcept override
    {ClientMessage::DeserializeRaw(r);Start.Deserialize(r);Arrival.Deserialize(r);uint64_t v{};r.ReadBits(v,32);Revision=static_cast<uint32_t>(v);}
    bool operator==(const RequestRestTime& other) const noexcept
    {return Start==other.Start&&Arrival==other.Arrival&&Revision==other.Revision;}
};
