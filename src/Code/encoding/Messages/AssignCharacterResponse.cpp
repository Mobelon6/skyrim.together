#include <Messages/AssignCharacterResponse.h>
#include <Structs/WireRead.h>

void AssignCharacterResponse::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Cookie);
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, PlayerId);
    Position.Serialize(aWriter);
    CellId.Serialize(aWriter);
    WorldSpaceId.Serialize(aWriter);
    AllActorValues.Serialize(aWriter);
    CurrentInventory.Serialize(aWriter);
    ActionsToReplay.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Serialization::WriteBool(aWriter, Owner);
    Serialization::WriteBool(aWriter, IsDead);
    Serialization::WriteBool(aWriter, IsWeaponDrawn);
    LeveledNpcPickId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter,LeveledGeneration);
    Serialization::WriteBool(aWriter,RestoredCorpseInventory);
}

void AssignCharacterResponse::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    if (!UInt32(aReader,Cookie)) return InvalidateDecode();
    if (!UInt32(aReader,ServerId)) return InvalidateDecode();
    if (!UInt32(aReader,PlayerId)) return InvalidateDecode();
    { uint64_t packed{}; if (!Bits(aReader,packed,64)) return InvalidateDecode(); Position.Unpack(packed); }
    if (!WireRead::Id(aReader,CellId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,WorldSpaceId)) return InvalidateDecode();
    if (!AllActorValues.Deserialize(aReader)) return InvalidateDecode();
    if (!CurrentInventory.Deserialize(aReader)) return InvalidateDecode();
    if (!ActionsToReplay.Deserialize(aReader)) return InvalidateDecode();
    if (!UInt32(aReader,OwnershipEpoch)) return InvalidateDecode();
    if (!Bits(aReader,Owner,1)) return InvalidateDecode();
    if (!Bits(aReader,IsDead,1)) return InvalidateDecode();
    if (!Bits(aReader,IsWeaponDrawn,1)) return InvalidateDecode();
    if (!WireRead::Id(aReader,LeveledNpcPickId)) return InvalidateDecode();
    if (!UInt32(aReader,LeveledGeneration)) return InvalidateDecode();
    if (!Bits(aReader,RestoredCorpseInventory,1)) return InvalidateDecode();
}
