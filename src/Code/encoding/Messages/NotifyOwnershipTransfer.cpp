#include <Messages/NotifyOwnershipTransfer.h>
#include <Structs/WireRead.h>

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
    using namespace WireRead;
    ServerMessage::DeserializeRaw(aReader);

    if (!UInt32(aReader,ServerId)) return InvalidateDecode();
    if (!UInt32(aReader,OwnerPlayerId)) return InvalidateDecode();
    if (!UInt32(aReader,OwnershipEpoch)) return InvalidateDecode();
    if (!CurrentActorData.Deserialize(aReader)) return InvalidateDecode();
    if (!WireRead::Id(aReader,LeveledNpcPickId)) return InvalidateDecode();
    if (!UInt32(aReader,LeveledGeneration)) return InvalidateDecode();
    if (!FactionsContent.Deserialize(aReader)) return InvalidateDecode();
    bool hasFinalPosition{};
    if (!Bits(aReader,hasFinalPosition,1)) return InvalidateDecode();
    if (hasFinalPosition)
    {
        auto& location = FinalPosition.emplace();
        if (!WireRead::Id(aReader,location.CellId)) return InvalidateDecode();
        if (!WireRead::Id(aReader,location.WorldSpaceId)) return InvalidateDecode();
        { uint64_t packed{}; if (!Bits(aReader,packed,64)) return InvalidateDecode(); location.Position.Unpack(packed); }
    }
    else
        FinalPosition.reset();
}
