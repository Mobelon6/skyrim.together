#include <Messages/NotifyOwnershipTransfer.h>

void NotifyOwnershipTransfer::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnerPlayerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    CurrentActorData.Serialize(aWriter);
    LeveledNpcPickId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter,LeveledGeneration);
    FactionsContent.Serialize(aWriter);
    Serialization::WriteBool(aWriter, FinalPosition.has_value());
    if (FinalPosition)
    {
        FinalPosition->CellId.Serialize(aWriter);
        FinalPosition->WorldSpaceId.Serialize(aWriter);
        FinalPosition->Position.Serialize(aWriter);
    }
}

void NotifyOwnershipTransfer::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);

    ServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    OwnerPlayerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    OwnershipEpoch = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    if (!CurrentActorData.Deserialize(aReader)) return InvalidateDecode();
    LeveledNpcPickId.Deserialize(aReader);
    const auto generation=Serialization::ReadVarInt(aReader);
    LeveledGeneration=generation<=0xffffffffull?static_cast<uint32_t>(generation):0;
    FactionsContent.Deserialize(aReader);
    if (Serialization::ReadBool(aReader))
    {
        auto& location = FinalPosition.emplace();
        location.CellId.Deserialize(aReader);
        location.WorldSpaceId.Deserialize(aReader);
        location.Position.Deserialize(aReader);
    }
    else
        FinalPosition.reset();
}
