#include <Structs/CharacterData.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

using TiltedPhoques::Serialization;

void CharacterData::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    ReferenceId.Serialize(aWriter);
    FormId.Serialize(aWriter);
    CellId.Serialize(aWriter);
    WorldSpaceId.Serialize(aWriter);
    Position.Serialize(aWriter);
    Rotation.Serialize(aWriter);
    aWriter.WriteBits(ChangeFlags, 32);
    Serialization::WriteString(aWriter, AppearanceBuffer);
    InventoryContent.Serialize(aWriter);
    FactionsContent.Serialize(aWriter);
    LatestAction.GenerateDifferential(ActionEvent{}, aWriter);
    QuestContent.Serialize(aWriter);
    FaceTints.Serialize(aWriter);
    AllActorValues.Serialize(aWriter);
    Serialization::WriteBool(aWriter, IsDead);
    Serialization::WriteBool(aWriter, IsWeaponDrawn);
}

bool CharacterData::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    if (!WireRead::Id(aReader,ReferenceId)) return false;
    if (!WireRead::Id(aReader,FormId)) return false;
    if (!WireRead::Id(aReader,CellId)) return false;
    if (!WireRead::Id(aReader,WorldSpaceId)) return false;
    { uint64_t packed{}; if (!Bits(aReader,packed,64)) return false; Position.Unpack(packed); }
    { uint32_t packed{}; if (!Bits(aReader,packed,32)) return false; Rotation.Unpack(packed); }

    if (!Bits(aReader,ChangeFlags,32)) return false;

    if (!WireRead::String(aReader,AppearanceBuffer)) return false;
    InventoryContent = {};
    if (!InventoryContent.Deserialize(aReader)) return false;

    FactionsContent = {};
    if (!FactionsContent.Deserialize(aReader)) return false;

    LatestAction = ActionEvent{};
    if (!LatestAction.ApplyDifferential(aReader)) return false;

    if (!QuestContent.Deserialize(aReader)) return false;
    if (!FaceTints.Deserialize(aReader)) return false;
    if (!AllActorValues.Deserialize(aReader)) return false;

    if (!Bits(aReader,IsDead,1)) return false;
    if (!Bits(aReader,IsWeaponDrawn,1)) return false;
    return true;
}
