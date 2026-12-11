#pragma once
#include "Message.h"
#include <Structs/WireRead.h>
#include <Structs/GameId.h>

struct NotifyFollowerState final : ServerMessage
{
    static constexpr ServerOpcode Opcode=kNotifyFollowerState;
    enum : uint8_t { Free=0, Busy=1, Granted=2, Denied=3 };
    NotifyFollowerState():ServerMessage(Opcode) {}
    uint8_t Kind{};
    GameId Npc{};
    uint32_t Token{};
    void SerializeRaw(TiltedPhoques::Buffer::Writer& w) const noexcept override
    { w.WriteBits(Kind,2); Npc.Serialize(w); Serialization::WriteVarInt(w,Token); }
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& r) noexcept override
    { ServerMessage::DeserializeRaw(r); if(!WireRead::Bits(r,Kind,2)||!WireRead::Id(r,Npc)||!WireRead::UInt32(r,Token)) InvalidateDecode(); }
};
