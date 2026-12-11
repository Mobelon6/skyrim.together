#include <Structs/ObjectData.h>
#include <Structs/WireRead.h>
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

bool ObjectData::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    return UInt32(aReader,ServerId)&&WireRead::Id(aReader,Id)&&
        WireRead::Id(aReader,CellId)&&WireRead::Id(aReader,WorldSpaceId)&&
        Int32(aReader,CurrentCoords.X)&&Int32(aReader,CurrentCoords.Y)&&
        Bits(aReader,CurrentLockData.IsLocked,1)&&Bits(aReader,CurrentLockData.LockLevel,8)&&
        Bits(aReader,HasLockState,1)&&CurrentInventory.Deserialize(aReader)&&
        Bits(aReader,IsSenderFirst,1)&&Bits(aReader,HasInventory,1)&&
        UInt32(aReader,InventoryGeneration)&&Bits(aReader,NativeReset,1)&&
        Bits(aReader,InventoryOnly,1)&&Bits(aReader,VendorInventory,1)&&
        Bits(aReader,InventoryBasis,8)&&InventoryBasis<=LiveInventory;
}
