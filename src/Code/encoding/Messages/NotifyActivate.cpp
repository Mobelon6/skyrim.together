#include <Messages/NotifyActivate.h>

void NotifyActivate::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Id.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, ActivatorId);
    aWriter.WriteBits(PreActivationOpenState, 8);
    aWriter.WriteBits(WorkbenchOp,8);
    Serialization::WriteVarInt(aWriter,WorkbenchNonce);
    QuestId.Serialize(aWriter);
    if (QuestId)
    {
        QuestItem.Serialize(aWriter);
        Serialization::WriteVarInt(aWriter,QuestAlias);
        aWriter.WriteBits(QuestStage,16);
        Serialization::WriteVarInt(aWriter,PickupCount);
    }
}

void NotifyActivate::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);

    Id.Deserialize(aReader);
    ActivatorId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    uint64_t preActivationOpenState = 0;
    aReader.ReadBits(preActivationOpenState, 8);
    PreActivationOpenState = preActivationOpenState & 0xFF;
    uint64_t op{};aReader.ReadBits(op,8);
    WorkbenchOp=static_cast<uint8_t>(op);
    WorkbenchNonce=Serialization::ReadVarInt(aReader)&0xffffffffu;
    QuestId.Deserialize(aReader);
    QuestItem={}; QuestAlias=PickupCount=0; QuestStage=0;
    if (QuestId)
    {
        QuestItem.Deserialize(aReader);
        QuestAlias=Serialization::ReadVarInt(aReader)&0xffffffffu;
        uint64_t stage{};
        aReader.ReadBits(stage,16);
        QuestStage=static_cast<uint16_t>(stage);
        PickupCount=Serialization::ReadVarInt(aReader)&0xffffffffu;
    }
}
