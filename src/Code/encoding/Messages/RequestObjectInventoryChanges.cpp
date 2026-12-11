#include <Messages/RequestObjectInventoryChanges.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void RequestObjectInventoryChanges::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Changes.size());

    for (auto& change : Changes)
    {
        change.first.Serialize(aWriter);
        change.second.Serialize(aWriter);
    }
}

void RequestObjectInventoryChanges::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    uint32_t count{};
    if (!WireRead::UInt32(aReader,count)) return InvalidateDecode();
    Changes.clear();
    for (uint32_t i=0;i<count;++i)
    {
        GameId id{};
        if (!WireRead::Id(aReader,id)||Changes.find(id)!=Changes.end()) return InvalidateDecode();
        if (!Changes[id].Deserialize(aReader)) return InvalidateDecode();
    }
}
