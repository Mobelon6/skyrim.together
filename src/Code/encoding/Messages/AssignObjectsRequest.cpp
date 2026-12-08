#include <Messages/AssignObjectsRequest.h>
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
    aReader.ReadBits(count, 8);

    Objects.resize(count);

    for (auto i = 0u; i < count; ++i)
    {
        Objects[i].Deserialize(aReader);
    }
    HasVendorView=TiltedPhoques::Serialization::ReadBool(aReader);
    VendorView={};
    if(HasVendorView)VendorView.Deserialize(aReader);
}
