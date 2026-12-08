#include <Messages/NotifyInventorySnapshot.h>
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

    ServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    OwnershipEpoch = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    CurrentInventory.Deserialize(aReader);
    CorpseRecovery=Serialization::ReadBool(aReader);
    CorpseReference={};CorpseCell={};CorpsePick={};CorpseGeneration=0;CorpseBasis=0;
    if(CorpseRecovery)
    {
        CorpseReference.Deserialize(aReader);CorpseCell.Deserialize(aReader);CorpsePick.Deserialize(aReader);
        CorpseGeneration=Serialization::ReadVarInt(aReader)&0xffffffffu;
        uint64_t basis{};aReader.ReadBits(basis,8);CorpseBasis=static_cast<uint8_t>(basis);
    }
}
