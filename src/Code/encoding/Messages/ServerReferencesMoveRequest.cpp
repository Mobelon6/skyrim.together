#include <Messages/ServerReferencesMoveRequest.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void ServerReferencesMoveRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Tick);
    Serialization::WriteVarInt(aWriter, Updates.size());

    for (const auto& kvp : Updates)
    {
        Serialization::WriteVarInt(aWriter, kvp.first);
        kvp.second.Serialize(aWriter);
    }
}

void ServerReferencesMoveRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);
    using namespace WireRead;
    uint32_t count{};
    if (!UInt64(aReader,Tick)||!UInt32(aReader,count)) return InvalidateDecode();
    Updates.clear();
    for (uint32_t i=0;i<count;++i)
    {
        uint32_t id{};
        if (!UInt32(aReader,id)||Updates.find(id)!=Updates.end()||
            !Updates[id].Deserialize(aReader)) return InvalidateDecode();
    }
}
