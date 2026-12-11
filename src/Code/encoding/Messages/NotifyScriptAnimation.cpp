#include <Messages/NotifyScriptAnimation.h>
#include <Structs/WireRead.h>

void NotifyScriptAnimation::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, FormID);
    Animation.Serialize(aWriter);
    EventName.Serialize(aWriter);
}

void NotifyScriptAnimation::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);
    if (!WireRead::UInt32(aReader,FormID)||!Animation.Deserialize(aReader)||
        !EventName.Deserialize(aReader)) return InvalidateDecode();
}
