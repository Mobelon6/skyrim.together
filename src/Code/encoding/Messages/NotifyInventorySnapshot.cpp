#include <Messages/NotifyInventorySnapshot.h>
#include <TiltedCore/Serialization.hpp>

void NotifyInventorySnapshot::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    CurrentInventory.Serialize(aWriter);
    Serialization::WriteBool(aWriter,CorpseRecovery);
}

void NotifyInventorySnapshot::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);

    ServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    OwnershipEpoch = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    CurrentInventory.Deserialize(aReader);
    CorpseRecovery=Serialization::ReadBool(aReader);
}
