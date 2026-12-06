#include <Messages/NewPackageRequest.h>

void NewPackageRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ActorId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    PackageId.Serialize(aWriter);
}

void NewPackageRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);

    ActorId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    const auto epoch = Serialization::ReadVarInt(aReader);
    OwnershipEpoch = epoch <= 0xffffffffull ? static_cast<uint32_t>(epoch) : 0;
    PackageId.Deserialize(aReader);
}
