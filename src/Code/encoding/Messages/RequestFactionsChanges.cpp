#include <Messages/RequestFactionsChanges.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>
#include <cassert>

void RequestFactionsChanges::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    assert(Changes.size() < 0x100);

    aWriter.WriteBits(Changes.size() & 0xFF, 8);

    for (auto& change : Changes)
    {
        Serialization::WriteVarInt(aWriter, change.first);
        change.second.Serialize(aWriter);
    }
}

void RequestFactionsChanges::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    uint32_t count{};
    if (!WireRead::Bits(aReader,count,8)) return InvalidateDecode();
    Changes.clear();
    for (uint32_t i=0;i<count;++i)
    {
        uint32_t id{};
        if (!WireRead::UInt32(aReader,id)||Changes.find(id)!=Changes.end()||
            !Changes[id].Deserialize(aReader)) return InvalidateDecode();
    }
}
