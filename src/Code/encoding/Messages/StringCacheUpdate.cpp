#include <Messages/StringCacheUpdate.h>
#include <Structs/WireRead.h>

void StringCacheUpdate::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, StartId);
    Serialization::WriteVarInt(aWriter, Values.size() & 0xFFFF);
    for (const auto& value : Values)
    {
        Serialization::WriteString(aWriter, value);
    }
}

void StringCacheUpdate::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    uint32_t start{},count{};
    if (!WireRead::UInt32(aReader,start)||!WireRead::UInt32(aReader,count)||
        start>0xffffu||count>0xffffu-start) return InvalidateDecode();

    TiltedPhoques::Vector<TiltedPhoques::String> decoded;
    for (uint32_t i=0;i<count;++i)
    {
        TiltedPhoques::String value;
        if (!WireRead::String(aReader,value)) return InvalidateDecode();
        decoded.push_back(std::move(value));
    }
    StartId=static_cast<uint16_t>(start);
    Values=std::move(decoded);
}
