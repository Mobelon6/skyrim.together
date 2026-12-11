#include <Messages/RequestOwnershipClaim.h>
#include <Structs/WireRead.h>

void RequestOwnershipClaim::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, ExpectedOwnershipEpoch);
    Serialization::WriteBool(aWriter,NativeBrawl);
    Serialization::WriteBool(aWriter,NativeFollower);
    Serialization::WriteBool(aWriter,NativeGuard);
}

void RequestOwnershipClaim::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    ClientMessage::DeserializeRaw(aReader);

    if (!UInt32(aReader,ServerId)) return InvalidateDecode();
    if (!UInt32(aReader,ExpectedOwnershipEpoch)) return InvalidateDecode();
    if (!Bits(aReader,NativeBrawl,1)) return InvalidateDecode();
    if (!Bits(aReader,NativeFollower,1)) return InvalidateDecode();
    if (!Bits(aReader,NativeGuard,1)) return InvalidateDecode();
}
