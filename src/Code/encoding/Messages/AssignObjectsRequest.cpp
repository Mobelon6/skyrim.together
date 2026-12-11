#include <Messages/AssignObjectsRequest.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void AssignObjectsRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    aWriter.WriteBits(Objects.size() & 0xFF, 8);

    for (const auto& object : Objects)
    {
        object.Serialize(aWriter);
    }
    TiltedPhoques::Serialization::WriteBool(aWriter,HasVendorView);
    if(HasVendorView)VendorView.Serialize(aWriter);
}

void AssignObjectsRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);

    uint64_t count = 0;
    if (!aReader.ReadBits(count,8)) return InvalidateDecode();

    Objects.resize(count);

    for (auto i = 0u; i < count; ++i)
    {
        if (!Objects[i].Deserialize(aReader)) return InvalidateDecode();
    }
    if (!WireRead::Bits(aReader,HasVendorView,1)) return InvalidateDecode();
    VendorView={};
    if(HasVendorView&&!WireRead::Id(aReader,VendorView)) return InvalidateDecode();
}
