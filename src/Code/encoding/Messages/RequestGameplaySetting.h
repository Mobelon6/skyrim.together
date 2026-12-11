#pragma once
#include "Message.h"
struct RequestGameplaySetting final:ClientMessage
{
    static constexpr ClientOpcode Opcode=kRequestGameplaySetting;
    RequestGameplaySetting():ClientMessage(Opcode){}
    uint32_t Key{},Value{};
    void SerializeRaw(Buffer::Writer& w) const noexcept override
    {w.WriteBits(Key,32);w.WriteBits(Value,32);}
    void DeserializeRaw(Buffer::Reader& r) noexcept override
    {
        ClientMessage::DeserializeRaw(r);uint64_t k{},v{};
        if(!r.ReadBits(k,32)||!r.ReadBits(v,32)){Key=Value=0;return;}
        Key=static_cast<uint32_t>(k);Value=static_cast<uint32_t>(v);
    }
    bool operator==(const RequestGameplaySetting& rhs) const noexcept {return Key==rhs.Key&&Value==rhs.Value;}
};
