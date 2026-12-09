#pragma once
#include "Message.h"
#include <common/DiagnosticTransfer.h>
struct NotifyDiagnosticTransfer final:ServerMessage
{
    static constexpr ServerOpcode Opcode=kNotifyDiagnosticTransfer;
    NotifyDiagnosticTransfer():ServerMessage(Opcode){}
    DiagnosticTransfer::Packet Transfer{};
    void SerializeRaw(TiltedPhoques::Buffer::Writer& w)const noexcept override{Transfer.Write(w);}
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& r)noexcept override
    {ServerMessage::DeserializeRaw(r);Transfer.Read(r);}
};
