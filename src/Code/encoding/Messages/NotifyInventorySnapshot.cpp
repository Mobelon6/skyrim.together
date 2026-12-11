#include <Messages/NotifyInventorySnapshot.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void NotifyInventorySnapshot::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    CurrentInventory.Serialize(aWriter);
    Serialization::WriteBool(aWriter,CorpseRecovery);
    if(CorpseRecovery)
    {
        CorpseReference.Serialize(aWriter);CorpseCell.Serialize(aWriter);CorpsePick.Serialize(aWriter);
        Serialization::WriteVarInt(aWriter,CorpseGeneration);
        aWriter.WriteBits(CorpseBasis,8);
    }
}

void NotifyInventorySnapshot::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);
    using namespace WireRead;
    if (!UInt32(aReader,ServerId)||!UInt32(aReader,OwnershipEpoch)||
        !CurrentInventory.Deserialize(aReader)||!Bits(aReader,CorpseRecovery,1)) return InvalidateDecode();
    CorpseReference={};CorpseCell={};CorpsePick={};CorpseGeneration=0;CorpseBasis=0;
    if(CorpseRecovery&&(!Id(aReader,CorpseReference)||!Id(aReader,CorpseCell)||
        !Id(aReader,CorpsePick)||!UInt32(aReader,CorpseGeneration)||!Bits(aReader,CorpseBasis,8)))
        return InvalidateDecode();
}
