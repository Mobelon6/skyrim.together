#pragma once
#include "Message.h"
// Server=0 means unavailable; nonzero acknowledges capture membership,
// not that the report was successfully persisted.
struct NotifyDiagnosticCapture final:ServerMessage
{
    static constexpr ServerOpcode Opcode=kNotifyDiagnosticCapture;
    NotifyDiagnosticCapture():ServerMessage(Opcode){}
    uint64_t Local{},Server{};
    uint32_t Player{};
    void SerializeRaw(Buffer::Writer& w) const noexcept override
    {w.WriteBits(Local,64);w.WriteBits(Server,64);w.WriteBits(Player,32);}
    void DeserializeRaw(Buffer::Reader& r) noexcept override
    {ServerMessage::DeserializeRaw(r);r.ReadBits(Local,64);r.ReadBits(Server,64);uint64_t player{};r.ReadBits(player,32);Player=static_cast<uint32_t>(player);}
};
