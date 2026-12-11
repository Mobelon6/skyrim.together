#include <Messages/NotifyActorTeleport.h>
#include <Structs/WireRead.h>

void NotifyActorTeleport::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    FormId.Serialize(aWriter);
    WorldSpaceId.Serialize(aWriter);
    CellId.Serialize(aWriter);
    Position.Serialize(aWriter);
}

void NotifyActorTeleport::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    ServerMessage::DeserializeRaw(aReader);

    if (!UInt32(aReader,ServerId)) return InvalidateDecode();
    if (!UInt32(aReader,OwnershipEpoch)) return InvalidateDecode();
    if (!WireRead::Id(aReader,FormId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,WorldSpaceId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,CellId)) return InvalidateDecode();
    uint64_t packed{};
    if (!Bits(aReader,packed,64)) return InvalidateDecode();
    Position.Unpack(packed);
}
