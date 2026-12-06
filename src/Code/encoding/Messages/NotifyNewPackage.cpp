#include <Messages/NotifyNewPackage.h>

void NotifyNewPackage::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ActorId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    PackageId.Serialize(aWriter);
}

void NotifyNewPackage::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);

    ActorId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    const auto epoch = Serialization::ReadVarInt(aReader);
    OwnershipEpoch = epoch <= 0xffffffffull ? static_cast<uint32_t>(epoch) : 0;
    PackageId.Deserialize(aReader);
}
