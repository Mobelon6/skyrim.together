#pragma once
#include "Message.h"
#include <Structs/TradeWire.h>
struct NotifyTrade final : ServerMessage
{
    static constexpr ServerOpcode Opcode=kNotifyTrade;
    NotifyTrade():ServerMessage(Opcode){}
    TradeWire::Event Trade{};
    Inventory Contents{};
    void SerializeRaw(TiltedPhoques::Buffer::Writer& w) const noexcept override
    {Trade.Serialize(w);if(Trade.Op==TradeWire::Stock) Contents.Serialize(w);}
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& r) noexcept override
    {ServerMessage::DeserializeRaw(r);if(!Trade.Deserialize(r)||(Trade.Op==TradeWire::Stock&&!Contents.Deserialize(r)))InvalidateDecode();}
    bool operator==(const NotifyTrade& rhs) const noexcept
    {return Trade==rhs.Trade && Contents==rhs.Contents;}
};
