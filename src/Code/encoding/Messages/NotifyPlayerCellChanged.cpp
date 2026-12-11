#include <Messages/NotifyPlayerCellChanged.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void NotifyPlayerCellChanged::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, PlayerId);
    WorldSpaceId.Serialize(aWriter);
    CellId.Serialize(aWriter);
    Serialization::WriteBool(aWriter,HasPosition);
    if (HasPosition) Position.Serialize(aWriter);
}

void NotifyPlayerCellChanged::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    ServerMessage::DeserializeRaw(aReader);

    if (!UInt32(aReader,PlayerId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,WorldSpaceId)) return InvalidateDecode();
    if (!WireRead::Id(aReader,CellId)) return InvalidateDecode();
    if (!Bits(aReader,HasPosition,1)) return InvalidateDecode();
    Position=glm::vec3{};
    if (HasPosition)
    {
        uint64_t packed{};
        if (!Bits(aReader,packed,64)) return InvalidateDecode();
        Position.Unpack(packed);
    }
}
