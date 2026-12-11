#include <Messages/RequestEquipmentChanges.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void RequestEquipmentChanges::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    ItemId.Serialize(aWriter);
    EquipSlotId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, Count);
    Serialization::WriteBool(aWriter, Unequip);
    Serialization::WriteBool(aWriter, IsSpell);
    Serialization::WriteBool(aWriter, IsShout);
    Serialization::WriteBool(aWriter, IsAmmo);
    CurrentInventory.Serialize(aWriter);
}

void RequestEquipmentChanges::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    ClientMessage::DeserializeRaw(aReader);

    if (!UInt32(aReader,ServerId)) return InvalidateDecode();
    if (!UInt32(aReader,OwnershipEpoch)) return InvalidateDecode();
    if (!WireRead::Id(aReader,ItemId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,EquipSlotId)) return InvalidateDecode();
    if (!UInt32(aReader,Count)) return InvalidateDecode();
    if (!Bits(aReader,Unequip,1)) return InvalidateDecode();
    if (!Bits(aReader,IsSpell,1)) return InvalidateDecode();
    if (!Bits(aReader,IsShout,1)) return InvalidateDecode();
    if (!Bits(aReader,IsAmmo,1)) return InvalidateDecode();
    if (!CurrentInventory.Deserialize(aReader)) return InvalidateDecode();
}
