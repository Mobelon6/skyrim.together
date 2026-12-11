#include <Messages/AuthenticationRequest.h>
#include <Structs/WireRead.h>

void AuthenticationRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, DiscordId);
    Serialization::WriteBool(aWriter, SKSEActive);
    Serialization::WriteBool(aWriter, MO2Active);
    Serialization::WriteString(aWriter, Token);
    Serialization::WriteString(aWriter, Version);
    UserMods.Serialize(aWriter);
    Serialization::WriteString(aWriter, Username);
    WorldSpaceId.Serialize(aWriter);
    CellId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, Level);
    PlayerTime.Serialize(aWriter);
}

void AuthenticationRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    using namespace WireRead;
    uint32_t level{};
    if (!UInt64(aReader,DiscordId)||!Bits(aReader,SKSEActive,1)||!Bits(aReader,MO2Active,1)||
        !WireRead::String(aReader,Token)||!WireRead::String(aReader,Version)||
        !UserMods.Deserialize(aReader)||!WireRead::String(aReader,Username)||
        !WireRead::Id(aReader,WorldSpaceId)||!WireRead::Id(aReader,CellId)||
        !UInt32(aReader,level)||level>0xffffu||!PlayerTime.Deserialize(aReader)) return InvalidateDecode();
    Level=static_cast<uint16_t>(level);
}
