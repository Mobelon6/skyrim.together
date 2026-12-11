#include <Messages/PartyTravelRequest.h>
#include <Structs/WireRead.h>

void PartyTravelRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& writer) const noexcept
{
    Serialization::WriteVarInt(writer, Action);
    Serialization::WriteVarInt(writer, Rider);
    Serialization::WriteVarInt(writer, Trip);
    Cell.Serialize(writer);
    World.Serialize(writer);
    Position.Serialize(writer);
}

void PartyTravelRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& reader) noexcept
{
    ClientMessage::DeserializeRaw(reader);
    using namespace WireRead;
    uint64_t position{};
    if (!UInt32(reader,Action)||Action>ArriveByMarker||!UInt32(reader,Rider)||
        !UInt32(reader,Trip)||!Id(reader,Cell)||!Id(reader,World)||
        !Bits(reader,position,64)) return InvalidateDecode();
    Position.Unpack(position);
}
