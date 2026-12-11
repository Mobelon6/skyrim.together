#include <Messages/CharacterSpawnRequest.h>
#include <Structs/WireRead.h>

void CharacterSpawnRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    FormId.Serialize(aWriter);
    BaseId.Serialize(aWriter);
    CellId.Serialize(aWriter);
    WorldSpaceId.Serialize(aWriter);
    Position.Serialize(aWriter);
    Rotation.Serialize(aWriter);
    aWriter.WriteBits(ChangeFlags, 32);
    Serialization::WriteString(aWriter, AppearanceBuffer);
    InventoryContent.Serialize(aWriter);
    FactionsContent.Serialize(aWriter);
    ActionsToReplay.Serialize(aWriter);
    FaceTints.Serialize(aWriter);
    InitialActorValues.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, PlayerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Serialization::WriteBool(aWriter, IsDead);
    Serialization::WriteBool(aWriter, IsPlayer);
    Serialization::WriteBool(aWriter, IsWeaponDrawn);
    Serialization::WriteBool(aWriter, IsPlayerSummon);
    LeveledNpcPickId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter,LeveledGeneration);
}

void CharacterSpawnRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    ServerMessage::DeserializeRaw(aReader);

    if (!UInt32(aReader,ServerId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,FormId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,BaseId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,CellId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,WorldSpaceId)) return InvalidateDecode();
    { uint64_t packed{}; if (!Bits(aReader,packed,64)) return InvalidateDecode(); Position.Unpack(packed); }
    { uint32_t packed{}; if (!Bits(aReader,packed,32)) return InvalidateDecode(); Rotation.Unpack(packed); }

    if (!Bits(aReader,ChangeFlags,32)) return InvalidateDecode();

    if (!WireRead::String(aReader,AppearanceBuffer)) return InvalidateDecode();
    InventoryContent = {};
    if (!InventoryContent.Deserialize(aReader)) return InvalidateDecode();

    FactionsContent = {};
    if (!FactionsContent.Deserialize(aReader)) return InvalidateDecode();

    ActionsToReplay = {};
    if (!ActionsToReplay.Deserialize(aReader)) return InvalidateDecode();

    if (!FaceTints.Deserialize(aReader)) return InvalidateDecode();
    if (!InitialActorValues.Deserialize(aReader)) return InvalidateDecode();
    if (!UInt32(aReader,PlayerId)) return InvalidateDecode();
    if (!UInt32(aReader,OwnershipEpoch)) return InvalidateDecode();

    if (!Bits(aReader,IsDead,1)) return InvalidateDecode();
    if (!Bits(aReader,IsPlayer,1)) return InvalidateDecode();
    if (!Bits(aReader,IsWeaponDrawn,1)) return InvalidateDecode();
    if (!Bits(aReader,IsPlayerSummon,1)) return InvalidateDecode();
    if (!WireRead::Id(aReader,LeveledNpcPickId)) return InvalidateDecode();
    if (!UInt32(aReader,LeveledGeneration)) return InvalidateDecode();
}
