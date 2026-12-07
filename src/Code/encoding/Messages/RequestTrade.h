#pragma once
#include "Message.h"
#include <Structs/TradeWire.h>
struct RequestTrade final : ClientMessage
{
    static constexpr ClientOpcode Opcode=kRequestTrade;
    RequestTrade():ClientMessage(Opcode){}
    TradeWire::Event Trade{};
    void SerializeRaw(TiltedPhoques::Buffer::Writer& w) const noexcept override {Trade.Serialize(w);}
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& r) noexcept override
    {ClientMessage::DeserializeRaw(r);Trade.Deserialize(r);}
    bool operator==(const RequestTrade& rhs) const noexcept {return Trade==rhs.Trade;}
};
