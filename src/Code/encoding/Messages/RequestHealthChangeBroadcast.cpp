#include <Messages/RequestHealthChangeBroadcast.h>
#include <cmath>
#include <Structs/WireRead.h>

void RequestHealthChangeBroadcast::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Id);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Serialization::WriteFloat(aWriter, DeltaHealth);
    Serialization::WriteBool(aWriter, KeepAlive);
}

void RequestHealthChangeBroadcast::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    using namespace WireRead;
    if (!UInt32(aReader,Id)||!UInt32(aReader,OwnershipEpoch)||
        !Float(aReader,DeltaHealth)||!std::isfinite(DeltaHealth)||
        !Bits(aReader,KeepAlive,1)) return InvalidateDecode();
}
