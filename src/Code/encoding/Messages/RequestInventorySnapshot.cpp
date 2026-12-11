#include <Messages/RequestInventorySnapshot.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void RequestInventorySnapshot::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    CurrentInventory.Serialize(aWriter);
    Serialization::WriteBool(aWriter,HasNativeInventory);
}

void RequestInventorySnapshot::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    using namespace WireRead;
    if (!UInt32(aReader,ServerId)||!UInt32(aReader,OwnershipEpoch)||
        !CurrentInventory.Deserialize(aReader)||!Bits(aReader,HasNativeInventory,1)) return InvalidateDecode();
}
