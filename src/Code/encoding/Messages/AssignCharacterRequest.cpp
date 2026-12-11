#include <Messages/AssignCharacterRequest.h>
#include <Structs/WireRead.h>

void AssignCharacterRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Cookie);
    ReferenceId.Serialize(aWriter);
    FormId.Serialize(aWriter);
    CellId.Serialize(aWriter);
    WorldSpaceId.Serialize(aWriter);
    Position.Serialize(aWriter);
    Rotation.Serialize(aWriter);
    aWriter.WriteBits(ChangeFlags, 32);
    Serialization::WriteString(aWriter, AppearanceBuffer);
    FactionsContent.Serialize(aWriter);
    LatestAction.GenerateDifferential(ActionEvent{}, aWriter);
    QuestContent.Serialize(aWriter);
    FaceTints.Serialize(aWriter);
    Serialization::WriteBool(aWriter, IsDragon);
    Serialization::WriteBool(aWriter, IsMount);
    Serialization::WriteBool(aWriter, IsPlayerSummon);
    CurrentActorData.Serialize(aWriter);
    LeveledNpcPickId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter,ResetLeveledGeneration);
    Serialization::WriteBool(aWriter,HasNativeInventory);
    Serialization::WriteBool(aWriter,HasSavedCorpseInventory);
}

void AssignCharacterRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    ClientMessage::DeserializeRaw(aReader);

    if (!UInt32(aReader,Cookie)) return InvalidateDecode();
    if (!WireRead::Id(aReader,ReferenceId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,FormId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,CellId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,WorldSpaceId)) return InvalidateDecode();
    { uint64_t packed{}; if (!Bits(aReader,packed,64)) return InvalidateDecode(); Position.Unpack(packed); }
    { uint32_t packed{}; if (!Bits(aReader,packed,32)) return InvalidateDecode(); Rotation.Unpack(packed); }

    if (!Bits(aReader,ChangeFlags,32)) return InvalidateDecode();

    if (!WireRead::String(aReader,AppearanceBuffer)) return InvalidateDecode();

    FactionsContent = {};
    if (!FactionsContent.Deserialize(aReader)) return InvalidateDecode();

    LatestAction = ActionEvent{};
    if (!LatestAction.ApplyDifferential(aReader)) return InvalidateDecode();

    if (!QuestContent.Deserialize(aReader)) return InvalidateDecode();
    if (!FaceTints.Deserialize(aReader)) return InvalidateDecode();

    if (!Bits(aReader,IsDragon,1)) return InvalidateDecode();
    if (!Bits(aReader,IsMount,1)) return InvalidateDecode();
    if (!Bits(aReader,IsPlayerSummon,1)) return InvalidateDecode();

    if (!CurrentActorData.Deserialize(aReader)) return InvalidateDecode();
    if (!WireRead::Id(aReader,LeveledNpcPickId)) return InvalidateDecode();
    if (!UInt32(aReader,ResetLeveledGeneration)) return InvalidateDecode();
    if (!Bits(aReader,HasNativeInventory,1)) return InvalidateDecode();
    if (!Bits(aReader,HasSavedCorpseInventory,1)) return InvalidateDecode();
}
