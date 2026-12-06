#include <Messages/PlayerRespawnRequest.h>

void PlayerRespawnRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteBool(aWriter,InPlace);
}

void PlayerRespawnRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    InPlace=Serialization::ReadBool(aReader);
}
