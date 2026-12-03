#include <Messages/NotifyInventoryChanges.h>
#include <TiltedCore/Serialization.hpp>
#include <Structs/LiveDropMotionWire.h>

void NotifyInventoryChanges::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Item.Serialize(aWriter);
    Serialization::WriteBool(aWriter, Drop);
    Serialization::WriteVarInt(aWriter, DropToken);
    Serialization::WriteVarInt(aWriter, DropRemaining);
    if (DropToken)
    {
        LiveDropMotion::Write(aWriter,Motion);
        Serialization::WriteString(aWriter, DropSnapshot);
        if (!DropSnapshot.empty()) Serialization::WriteVarInt(aWriter,DropLocationEpoch);
    }
}

void NotifyInventoryChanges::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);

    ServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    OwnershipEpoch = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    Item.Deserialize(aReader);
    Drop = Serialization::ReadBool(aReader);
    DropToken = Serialization::ReadVarInt(aReader);
    DropRemaining = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    Motion = DropToken ? LiveDropMotion::Read(aReader) : LiveDropMotion::Sample{};
    DropSnapshot = DropToken ? Serialization::ReadString(aReader) : String{};
    DropLocationEpoch = DropSnapshot.empty() ? 0 : Serialization::ReadVarInt(aReader);
}
