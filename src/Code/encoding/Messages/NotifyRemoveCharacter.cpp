#include <Messages/NotifyRemoveCharacter.h>
#include <Structs/WireRead.h>

void NotifyRemoveCharacter::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteBool(aWriter, OutOfRange);
}

void NotifyRemoveCharacter::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    ServerMessage::DeserializeRaw(aReader);

    if (!UInt32(aReader,ServerId)) return InvalidateDecode();
    if (!Bits(aReader,OutOfRange,1)) return InvalidateDecode();
}
