#include <Messages/RequestInventoryChanges.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void RequestInventoryChanges::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Item.Serialize(aWriter);
    Serialization::WriteBool(aWriter, Drop);
    Serialization::WriteBool(aWriter, UpdateClients);
    Ground.Serialize(aWriter);
    ContainerId.Serialize(aWriter);
}

void RequestInventoryChanges::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    using namespace WireRead;
    if (!UInt32(aReader,ServerId)||!UInt32(aReader,OwnershipEpoch)||
        !Item.Deserialize(aReader)||!Bits(aReader,Drop,1)||
        !Bits(aReader,UpdateClients,1)||!Ground.Deserialize(aReader)||
        !Id(aReader,ContainerId)) return InvalidateDecode();
}
