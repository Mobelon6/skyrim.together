#include <Messages/NotifyPartyTravel.h>
#include <Structs/WireRead.h>

void NotifyPartyTravel::SerializeRaw(TiltedPhoques::Buffer::Writer& writer) const noexcept
{
    Serialization::WriteVarInt(writer, Rider);
    Serialization::WriteVarInt(writer, Trip);
    Serialization::WriteVarInt(writer, Kind);
    if (Kind == TransportPassenger)
    {
        Cell.Serialize(writer);
        World.Serialize(writer);
        Position.Serialize(writer);
    }
    Serialization::WriteString(writer, Name);
}

void NotifyPartyTravel::DeserializeRaw(TiltedPhoques::Buffer::Reader& reader) noexcept
{
    ServerMessage::DeserializeRaw(reader);
    using namespace WireRead;
    if (!UInt32(reader,Rider)||!UInt32(reader,Trip)||
        !UInt32(reader,Kind)||Kind>InviteMarkerPassenger) return InvalidateDecode();
    Cell={};World={};Position=glm::vec3{};
    if (Kind==TransportPassenger)
    {
        uint64_t position{};
        if (!Id(reader,Cell)||!Id(reader,World)||!Bits(reader,position,64))
            return InvalidateDecode();
        Position.Unpack(position);
    }
    if (!WireRead::String(reader,Name)) return InvalidateDecode();
}
