#pragma once
#include "Message.h"
// Opt-in diagnostic recording only; never a gameplay permission or save ID.
struct RequestDiagnosticCapture final:ClientMessage
{
    static constexpr ClientOpcode Opcode=kRequestDiagnosticCapture;
    RequestDiagnosticCapture():ClientMessage(Opcode){}
    uint64_t Local{};
    bool Enabled{};
    void SerializeRaw(Buffer::Writer& w) const noexcept override
    {w.WriteBits(Local,64);w.WriteBits(Enabled?1:0,1);}
    void DeserializeRaw(Buffer::Reader& r) noexcept override
    {ClientMessage::DeserializeRaw(r);uint64_t enabled{};if(!r.ReadBits(Local,64)||!r.ReadBits(enabled,1)){Local=0;Enabled=false;return;}Enabled=enabled!=0;}
};
