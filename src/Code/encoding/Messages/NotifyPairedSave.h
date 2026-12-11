#pragma once
#include "Message.h"
struct NotifyPairedSave final:ServerMessage
{
    static constexpr ServerOpcode Opcode=kNotifyPairedSave;
    NotifyPairedSave():ServerMessage(Opcode){}
    uint64_t Token{}; uint8_t Phase{}; bool Quick{}; uint32_t Initiator{};
    void SerializeRaw(Buffer::Writer& w) const noexcept override {w.WriteBits(Token,64);w.WriteBits(Phase,8);w.WriteBits(Quick?1:0,1);w.WriteBits(Initiator,32);}
    void DeserializeRaw(Buffer::Reader& r) noexcept override
    {ServerMessage::DeserializeRaw(r);uint64_t p{},q{},id{};if(!r.ReadBits(Token,64)||!r.ReadBits(p,8)||!r.ReadBits(q,1)||!r.ReadBits(id,32)){Token=0;Phase=0;Quick=false;Initiator=0;return;}
        Phase=static_cast<uint8_t>(p);Quick=q!=0;Initiator=static_cast<uint32_t>(id);}
};
