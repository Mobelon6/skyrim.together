#include <Structs/Movement.h>
#include <bit>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

using TiltedPhoques::Serialization;

bool Movement::operator==(const Movement& acRhs) const noexcept
{
    return Furniture == acRhs.Furniture && OwnershipEpoch == acRhs.OwnershipEpoch && CombatMode == acRhs.CombatMode && BleedingOut == acRhs.BleedingOut && Drawn == acRhs.Drawn && ConfirmedDead == acRhs.ConfirmedDead && NativeBrawl == acRhs.NativeBrawl && NativeFollower == acRhs.NativeFollower && NativeGuard == acRhs.NativeGuard && CellId == acRhs.CellId && WorldSpaceId == acRhs.WorldSpaceId && Position == acRhs.Position && Rotation == acRhs.Rotation && Variables == acRhs.Variables && Direction == acRhs.Direction && HasLookAt == acRhs.HasLookAt && LookOffset == acRhs.LookOffset;
}

bool Movement::operator!=(const Movement& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void Movement::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    CellId.Serialize(aWriter);
    WorldSpaceId.Serialize(aWriter);
    Serialization::WriteBool(aWriter,static_cast<bool>(Furniture));
    if (Furniture) Furniture.Serialize(aWriter);
    Position.Serialize(aWriter);
    Rotation.Serialize(aWriter);
    Variables.GenerateDiff(AnimationVariables{}, aWriter);
    aWriter.WriteBits(*reinterpret_cast<const uint32_t*>(&Direction), 32);

    aWriter.WriteBits(CombatMode,2);
    Serialization::WriteBool(aWriter,BleedingOut);
    Serialization::WriteBool(aWriter,Drawn);
    Serialization::WriteBool(aWriter,ConfirmedDead);
    Serialization::WriteBool(aWriter,NativeBrawl);
    Serialization::WriteBool(aWriter,NativeFollower);
    Serialization::WriteBool(aWriter,NativeGuard);
    Serialization::WriteBool(aWriter, HasLookAt);
    if (HasLookAt)
        LookOffset.Serialize(aWriter);
}

bool Movement::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    uint64_t position{};
    uint32_t rotation{},direction{};
    bool occupied{};
    Furniture={};
    if (!UInt32(aReader,OwnershipEpoch)||!Id(aReader,CellId)||!Id(aReader,WorldSpaceId)||
        !Bits(aReader,occupied,1)||(occupied&&(!Id(aReader,Furniture)||!Furniture))||
        !Bits(aReader,position,64)||!Bits(aReader,rotation,32)) return false;
    Position.Unpack(position);Rotation.Unpack(rotation);
    Variables=AnimationVariables{};
    if (!Variables.ApplyDiff(aReader)||!Bits(aReader,direction,32)||
        !Bits(aReader,CombatMode,2)||!Bits(aReader,BleedingOut,1)||!Bits(aReader,Drawn,1)||!Bits(aReader,ConfirmedDead,1)||
        !Bits(aReader,NativeBrawl,1)||!Bits(aReader,NativeFollower,1)||
        !Bits(aReader,NativeGuard,1)||!Bits(aReader,HasLookAt,1)) return false;
    Direction=std::bit_cast<float>(direction);
    LookOffset=glm::vec3{};
    if (HasLookAt)
    {
        if (!Bits(aReader,position,64)) return false;
        LookOffset.Unpack(position);
    }
    return true;
}
