#pragma once
#include "Message.h"
#include <Structs/GameId.h>

struct RequestFollowerState final : ClientMessage
{
    static constexpr ClientOpcode Opcode=kRequestFollowerState;
    enum : uint8_t { Report=0, Reserve=1, Cancel=2 };
    RequestFollowerState():ClientMessage(Opcode) {}
    uint8_t Kind{};
    GameId Npc{};
    uint32_t Token{};
    void SerializeRaw(TiltedPhoques::Buffer::Writer& w) const noexcept override
    { w.WriteBits(Kind,2); Npc.Serialize(w); Serialization::WriteVarInt(w,Token); }
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& r) noexcept override
    { ClientMessage::DeserializeRaw(r); uint64_t k{}; r.ReadBits(k,2); Kind=static_cast<uint8_t>(k); Npc.Deserialize(r); Token=Serialization::ReadVarInt(r)&0xffffffffu; }
};
