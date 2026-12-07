#include <Structs/ObjectData.h>
#include <TiltedCore/Serialization.hpp>

using TiltedPhoques::Serialization;

bool ObjectData::operator==(const ObjectData& acRhs) const noexcept
{
    return ServerId == acRhs.ServerId && Id == acRhs.Id && CellId == acRhs.CellId && WorldSpaceId == acRhs.WorldSpaceId && CurrentCoords == acRhs.CurrentCoords && CurrentLockData == acRhs.CurrentLockData && HasLockState == acRhs.HasLockState && CurrentInventory == acRhs.CurrentInventory && IsSenderFirst == acRhs.IsSenderFirst && HasInventory == acRhs.HasInventory && InventoryGeneration == acRhs.InventoryGeneration && NativeReset == acRhs.NativeReset && InventoryOnly == acRhs.InventoryOnly && VendorInventory == acRhs.VendorInventory && InventoryBasis==acRhs.InventoryBasis;
}

bool ObjectData::operator!=(const ObjectData& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void ObjectData::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Id.Serialize(aWriter);
    CellId.Serialize(aWriter);
    WorldSpaceId.Serialize(aWriter);
    CurrentCoords.Serialize(aWriter);
    CurrentLockData.Serialize(aWriter);
    Serialization::WriteBool(aWriter,HasLockState);
    CurrentInventory.Serialize(aWriter);
    Serialization::WriteBool(aWriter, IsSenderFirst);
    Serialization::WriteBool(aWriter, HasInventory);
    Serialization::WriteVarInt(aWriter, InventoryGeneration);
    Serialization::WriteBool(aWriter, NativeReset);
    Serialization::WriteBool(aWriter, InventoryOnly);
    Serialization::WriteBool(aWriter,VendorInventory);
    aWriter.WriteBits(InventoryBasis,8);
}

void ObjectData::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    Id.Deserialize(aReader);
    CellId.Deserialize(aReader);
    WorldSpaceId.Deserialize(aReader);
    CurrentCoords.Deserialize(aReader);
    CurrentLockData.Deserialize(aReader);
    HasLockState=Serialization::ReadBool(aReader);
    CurrentInventory.Deserialize(aReader);
    IsSenderFirst = Serialization::ReadBool(aReader);
    HasInventory = Serialization::ReadBool(aReader);
    InventoryGeneration = Serialization::ReadVarInt(aReader) & 0xFFFFFFFFu;
    NativeReset = Serialization::ReadBool(aReader);
    InventoryOnly = Serialization::ReadBool(aReader);
    VendorInventory=Serialization::ReadBool(aReader);
    uint64_t basis{};aReader.ReadBits(basis,8);
    InventoryBasis=static_cast<uint8_t>(basis);
}
