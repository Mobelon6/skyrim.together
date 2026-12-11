#include <Messages/ServerTimeSettings.h>
#include <Structs/WireRead.h>

void ServerTimeSettings::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    timeModel.Serialize(aWriter);
    aWriter.WriteBits(Revision,32);aWriter.WriteBits(RestAdvance,1);
}

void ServerTimeSettings::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    if (!timeModel.Deserialize(aReader)||!WireRead::Bits(aReader,Revision,32)||
        !WireRead::Bits(aReader,RestAdvance,1)) return InvalidateDecode();
}
