#include <Messages/PlayerRespawnRequest.h>
#include <Structs/WireRead.h>

void PlayerRespawnRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteBool(aWriter,InPlace);
}

void PlayerRespawnRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    ClientMessage::DeserializeRaw(aReader);
    if (!Bits(aReader,InPlace,1)) return InvalidateDecode();
}
