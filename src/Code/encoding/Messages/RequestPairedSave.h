#pragma once
#include "Message.h"
struct RequestPairedSave final:ClientMessage
{
    static constexpr ClientOpcode Opcode=kRequestPairedSave;
    RequestPairedSave():ClientMessage(Opcode){}
    uint64_t Token{}; uint8_t Phase{}; bool Success{};
    void SerializeRaw(Buffer::Writer& w) const noexcept override {w.WriteBits(Token,64);w.WriteBits(Phase,8);w.WriteBits(Success?1:0,1);}
    void DeserializeRaw(Buffer::Reader& r) noexcept override
    {ClientMessage::DeserializeRaw(r);uint64_t p{},v{};if(!r.ReadBits(Token,64)||!r.ReadBits(p,8)||!r.ReadBits(v,1)){Token=0;Phase=0;Success=false;return;}
        Phase=static_cast<uint8_t>(p);Success=v!=0;}
};
