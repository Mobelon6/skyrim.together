#include <Messages/RequestInventoryChanges.h>
#include <TiltedCore/Serialization.hpp>
#include <Structs/LiveDropMotionWire.h>

void RequestInventoryChanges::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Item.Serialize(aWriter);
    Serialization::WriteBool(aWriter, Drop);
    Serialization::WriteBool(aWriter, UpdateClients);
    QuestId.Serialize(aWriter);
    QuestRef.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, QuestAlias);
    Serialization::WriteBool(aWriter, QuestInitialEvidence);
    Serialization::WriteVarInt(aWriter, DropToken);
    if (DropToken)
    {
        LiveDropMotion::Write(aWriter,Motion);
        Serialization::WriteString(aWriter, DropPlacement);
    }
}

void RequestInventoryChanges::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);

    ServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    OwnershipEpoch = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    Item.Deserialize(aReader);
    Drop = Serialization::ReadBool(aReader);
    UpdateClients = Serialization::ReadBool(aReader);
    QuestId.Deserialize(aReader);
    QuestRef.Deserialize(aReader);
    QuestAlias = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    QuestInitialEvidence = Serialization::ReadBool(aReader);
    DropToken = Serialization::ReadVarInt(aReader);
    Motion = DropToken ? LiveDropMotion::Read(aReader) : LiveDropMotion::Sample{};
    DropPlacement = DropToken ? Serialization::ReadString(aReader) : String{};
}
