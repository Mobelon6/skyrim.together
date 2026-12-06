#include <Messages/DialogueRequest.h>

void DialogueRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteString(aWriter, SoundFilename);
    SceneId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, ScenePhase);
    aWriter.WriteBits(Interaction,2);
    if (Interaction)
    {
        Serialization::WriteVarInt(aWriter,ChoiceId);
        QuestId.Serialize(aWriter);
        TopicId.Serialize(aWriter);
        aWriter.WriteBits(Rank,3);
    }
}

void DialogueRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);

    ServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    SoundFilename = Serialization::ReadString(aReader);
    SceneId.Deserialize(aReader);
    ScenePhase = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    uint64_t kind{};
    aReader.ReadBits(kind,2);
    Interaction=static_cast<uint8_t>(kind);
    if (Interaction)
    {
        ChoiceId=Serialization::ReadVarInt(aReader)&0xffffffffu;
        QuestId.Deserialize(aReader);
        TopicId.Deserialize(aReader);
        uint64_t rank{};
        aReader.ReadBits(rank,3);
        Rank=static_cast<uint8_t>(rank);
    }
}
