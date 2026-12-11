#include <Messages/NotifyInventoryChanges.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void NotifyInventoryChanges::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Item.Serialize(aWriter);
    Serialization::WriteBool(aWriter, Drop);
    Ground.Serialize(aWriter);
    ContainerId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter,ContainerGeneration);
}

void NotifyInventoryChanges::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);
    using namespace WireRead;
    if (!UInt32(aReader,ServerId)||!UInt32(aReader,OwnershipEpoch)||
        !Item.Deserialize(aReader)||!Bits(aReader,Drop,1)||
        !Ground.Deserialize(aReader)||
        !Id(aReader,ContainerId)||!UInt32(aReader,ContainerGeneration)) return InvalidateDecode();
}
