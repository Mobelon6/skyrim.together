#pragma once
#include "Message.h"
// A reliable barrier on the existing authenticated connection, not a save ID.
struct NotifyWorldReload final:ServerMessage
{
    static constexpr ServerOpcode Opcode=kNotifyWorldReload;
    NotifyWorldReload():ServerMessage(Opcode){}
    uint64_t Token{};
    void SerializeRaw(Buffer::Writer& w) const noexcept override {w.WriteBits(Token,64);}
    void DeserializeRaw(Buffer::Reader& r) noexcept override
    {ServerMessage::DeserializeRaw(r);if(!r.ReadBits(Token,64))Token=0;}
};
