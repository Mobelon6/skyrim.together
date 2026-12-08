#include <Messages/RequestOwnershipClaim.h>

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
    ClientMessage::DeserializeRaw(aReader);

    ServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    ExpectedOwnershipEpoch = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    NativeBrawl=Serialization::ReadBool(aReader);
    NativeFollower=Serialization::ReadBool(aReader);
    NativeGuard=Serialization::ReadBool(aReader);
}
