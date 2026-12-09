#pragma once
#include "Message.h"
#include <common/DiagnosticTransfer.h>
struct RequestDiagnosticTransfer final:ClientMessage
{
    static constexpr ClientOpcode Opcode=kRequestDiagnosticTransfer;
    RequestDiagnosticTransfer():ClientMessage(Opcode){}
    DiagnosticTransfer::Packet Transfer{};
    void SerializeRaw(TiltedPhoques::Buffer::Writer& w)const noexcept override{Transfer.Write(w);}
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& r)noexcept override
    {ClientMessage::DeserializeRaw(r);Transfer.Read(r);}
};
