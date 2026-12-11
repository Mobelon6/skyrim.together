#include <Messages/ScriptAnimationRequest.h>
#include <Structs/WireRead.h>

void ScriptAnimationRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, FormID);
    Animation.Serialize(aWriter);
    EventName.Serialize(aWriter);
}

void ScriptAnimationRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    if (!WireRead::UInt32(aReader,FormID)||!Animation.Deserialize(aReader)||
        !EventName.Deserialize(aReader)) return InvalidateDecode();
}
