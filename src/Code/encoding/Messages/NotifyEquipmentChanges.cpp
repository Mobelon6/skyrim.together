#include <Messages/NotifyEquipmentChanges.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void NotifyEquipmentChanges::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    ItemId.Serialize(aWriter);
    EquipSlotId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, Count);
    Serialization::WriteBool(aWriter, Unequip);
    Serialization::WriteBool(aWriter, IsSpell);
    Serialization::WriteBool(aWriter, IsShout);
}

void NotifyEquipmentChanges::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    ServerMessage::DeserializeRaw(aReader);

    if (!UInt32(aReader,ServerId)) return InvalidateDecode();
    if (!UInt32(aReader,OwnershipEpoch)) return InvalidateDecode();
    if (!WireRead::Id(aReader,ItemId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,EquipSlotId)) return InvalidateDecode();
    if (!UInt32(aReader,Count)) return InvalidateDecode();
    if (!Bits(aReader,Unequip,1)) return InvalidateDecode();
    if (!Bits(aReader,IsSpell,1)) return InvalidateDecode();
    if (!Bits(aReader,IsShout,1)) return InvalidateDecode();
}
