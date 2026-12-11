#include <Messages/NotifyFactionsChanges.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>
#include <cassert>

static const uint64_t kMaxChangeCount = 0x400;

void NotifyFactionsChanges::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    assert(Changes.size() < 0x400);

    Serialization::WriteVarInt(aWriter, Changes.size());

    for (auto& change : Changes)
    {
        Serialization::WriteVarInt(aWriter, change.first);
        change.second.Serialize(aWriter);
    }
}

void NotifyFactionsChanges::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);
    uint32_t count{};
    if (!WireRead::UInt32(aReader,count)||count>=kMaxChangeCount) return InvalidateDecode();
    Changes.clear();
    for (uint32_t i=0;i<count;++i)
    {
        uint32_t id{};
        if (!WireRead::UInt32(aReader,id)||Changes.find(id)!=Changes.end()||
            !Changes[id].Deserialize(aReader)) return InvalidateDecode();
    }
}
