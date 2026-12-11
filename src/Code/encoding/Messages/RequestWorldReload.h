#pragma once
#include "Message.h"
// A reliable barrier on the existing authenticated connection, not a save ID.
struct RequestWorldReload final:ClientMessage
{
    static constexpr ClientOpcode Opcode=kRequestWorldReload;
    RequestWorldReload():ClientMessage(Opcode){}
    uint64_t Token{};
    void SerializeRaw(Buffer::Writer& w) const noexcept override {w.WriteBits(Token,64);}
    void DeserializeRaw(Buffer::Reader& r) noexcept override
    {ClientMessage::DeserializeRaw(r);if(!r.ReadBits(Token,64))Token=0;}
};
