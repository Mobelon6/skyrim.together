#pragma once
#include "Message.h"
struct NotifyPairedSave final:ServerMessage
{
    static constexpr ServerOpcode Opcode=kNotifyPairedSave;
    NotifyPairedSave():ServerMessage(Opcode){}
    uint64_t Token{}; uint8_t Phase{};
    void SerializeRaw(Buffer::Writer& w) const noexcept override {w.WriteBits(Token,64);w.WriteBits(Phase,8);}
    void DeserializeRaw(Buffer::Reader& r) noexcept override
    {ServerMessage::DeserializeRaw(r);uint64_t p{};r.ReadBits(Token,64);r.ReadBits(p,8);Phase=static_cast<uint8_t>(p);}
};
