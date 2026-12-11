#include <Messages/AssignObjectsResponse.h>
#include <Structs/WireRead.h>

void AssignObjectsResponse::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    aWriter.WriteBits(Objects.size() & 0xFF, 8);

    for (const auto& object : Objects)
    {
        object.Serialize(aWriter);
    }
}

void AssignObjectsResponse::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);

    uint64_t count = 0;
    if (!aReader.ReadBits(count,8)) return InvalidateDecode();

    Objects.resize(count);

    for (auto i = 0u; i < count; ++i)
    {
        if (!Objects[i].Deserialize(aReader)) return InvalidateDecode();
    }
}
