#include <Messages/ActivateRequest.h>
#include <Structs/WireRead.h>

void ActivateRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Id.Serialize(aWriter);
    CellId.Serialize(aWriter);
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

void ActivateRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    using namespace WireRead;
    const auto invalid=[&]{WorkbenchOp=0xff;};
    if (!WireRead::Id(aReader,Id)||!WireRead::Id(aReader,CellId)||
        !UInt32(aReader,ActivatorId)||!Bits(aReader,PreActivationOpenState,8)||
        !Bits(aReader,WorkbenchOp,8)||WorkbenchOp>PersonalReset||
        !UInt32(aReader,WorkbenchNonce)||!WireRead::Id(aReader,QuestId)) return invalid();
    QuestItem={};QuestAlias=PickupCount=0;QuestStage=0;
    if (QuestId)
    {
        if (!WireRead::Id(aReader,QuestItem)||!UInt32(aReader,QuestAlias)||
            !Bits(aReader,QuestStage,16)||!UInt32(aReader,PickupCount)) return invalid();
    }
}
