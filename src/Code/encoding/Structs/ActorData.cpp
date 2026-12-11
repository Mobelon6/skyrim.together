#include <Structs/ActorData.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

using TiltedPhoques::Serialization;

void ActorData::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    InitialActorValues.Serialize(aWriter);
    InitialInventory.Serialize(aWriter);
    Serialization::WriteBool(aWriter, IsDead);
    Serialization::WriteBool(aWriter, IsWeaponDrawn);
}

bool ActorData::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    InitialActorValues.Deserialize(aReader);
    return InitialInventory.Deserialize(aReader)&&WireRead::Bits(aReader,IsDead,1)&&
        WireRead::Bits(aReader,IsWeaponDrawn,1);
}
