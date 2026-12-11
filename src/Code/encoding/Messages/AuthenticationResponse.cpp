#include <Messages/AuthenticationResponse.h>
#include <Structs/WireRead.h>

void AuthenticationResponse::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, static_cast<uint32_t>(Type));
    Serialization::WriteBool(aWriter, SKSEActive);
    Serialization::WriteBool(aWriter, MO2Active);
    Serialization::WriteString(aWriter, Version);
    UserMods.Serialize(aWriter);
    Settings.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, PlayerId);
}

void AuthenticationResponse::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    uint32_t type{};
    if (!UInt32(aReader,type)||type>static_cast<uint32_t>(ResponseType::kServerFull)||
        !Bits(aReader,SKSEActive,1)||!Bits(aReader,MO2Active,1)||
        !WireRead::String(aReader,Version)||!UserMods.Deserialize(aReader)||
        !Settings.Deserialize(aReader)||!UInt32(aReader,PlayerId)) return InvalidateDecode();
    Type=static_cast<ResponseType>(type);
}
