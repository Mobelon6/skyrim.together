#include <Messages/ServerTimeSettings.h>

void ServerTimeSettings::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    timeModel.Serialize(aWriter);
    aWriter.WriteBits(Revision,32);aWriter.WriteBits(RestAdvance,1);
}

void ServerTimeSettings::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    timeModel.Deserialize(aReader);
    uint64_t revision{},rest{};aReader.ReadBits(revision,32);aReader.ReadBits(rest,1);
    Revision=static_cast<uint32_t>(revision);RestAdvance=rest!=0;
}
