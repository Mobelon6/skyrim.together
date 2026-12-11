#include <Messages/NotifyHealthChangeBroadcast.h>
#include <cmath>
#include <Structs/WireRead.h>

void NotifyHealthChangeBroadcast::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Id);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Serialization::WriteFloat(aWriter, DeltaHealth);
    Serialization::WriteBool(aWriter, KeepAlive);
}

void NotifyHealthChangeBroadcast::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);
    using namespace WireRead;
    if (!UInt32(aReader,Id)||!UInt32(aReader,OwnershipEpoch)||
        !Float(aReader,DeltaHealth)||!std::isfinite(DeltaHealth)||
        !Bits(aReader,KeepAlive,1)) return InvalidateDecode();
}
