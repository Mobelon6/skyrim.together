
#include <Messages/RequestQuestUpdate.h>
#include <TiltedCore/Serialization.hpp>

void RequestQuestUpdate::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Id.Serialize(aWriter);
    aWriter.WriteBits(Stage, 16);
    aWriter.WriteBits(Status, 8);
    aWriter.WriteBits(ClientQuestType, 8);
    aWriter.WriteBits(JournalQuest,1);
    aWriter.WriteBits(Repeat,1);
    if (Repeat)
        TiltedPhoques::Serialization::WriteVarInt(aWriter,Instance);
    if (Repeat||Status==QuestStateReport)
        TiltedPhoques::Serialization::WriteString(aWriter,Targets);
    aWriter.WriteBits(RewardCandidate,1);
    aWriter.WriteBits(LocalStage,1);
    if (Status>Stopped&&Status!=HomePurchased&&Status!=HomeFurnished&&Status!=HomePlotPurchased&&Status!=HomeRoomChanged&&Status!=HomeStewardOrdered&&Status!=HomeStewardPiece&&Status!=HomeStewardCompleted&&Status!=HomeTrophyBuilt&&Status!=HomeResidentPurchased&&Status!=HomeStewardChanged&&Status!=HomeLumberReport&&Status!=HomeLumberDelta&&Status!=HomeConstructionPiece&&Status!=HomeStateRequest&&Status!=HomeStateReport&&Status!=HomeSavedConstructionPiece&&Status!=QuestStateReport)
    {
        TiltedPhoques::Serialization::WriteVarInt(aWriter,RewardToken);
        RewardItem.Serialize(aWriter);
        TiltedPhoques::Serialization::WriteVarInt(aWriter,RewardPlayer);
    }
    if (Status==HomeStewardPiece||Status==HomeTrophyBuilt||Status==HomeStewardChanged||Status==HomeConstructionPiece||Status==HomeSavedConstructionPiece)
    {
        HomePart.Serialize(aWriter);
        aWriter.WriteBits(HomeIndex,16);
    }
    if (Status==HomeResidentPurchased)
    {
        aWriter.WriteBits(HomeIndex,16);
        if(!HomeIndex)HomePart.Serialize(aWriter); // exact live dismissal actor
    }
    if (Status==HomeLumberReport||Status==HomeLumberDelta)
    {
        TiltedPhoques::Serialization::WriteVarInt(aWriter,HomeTicket);
        TiltedPhoques::Serialization::WriteVarInt(aWriter,HomeSequence);
        TiltedPhoques::Serialization::WriteVarInt(aWriter,HomeBalance);
    }
}

void RequestQuestUpdate::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    Id.Deserialize(aReader);

    uint64_t tmp;
    aReader.ReadBits(tmp, 16);
    Stage = tmp & 0xFFFF;

    aReader.ReadBits(tmp, 8);
    Status = tmp & 0xFF;

    aReader.ReadBits(tmp, 8);
    ClientQuestType = tmp & 0xFF;
    aReader.ReadBits(tmp,1);
    JournalQuest=tmp!=0;
    aReader.ReadBits(tmp,1);
    Repeat=tmp!=0;
    Instance=0;
    Targets.clear();
    if (Repeat)
        Instance=TiltedPhoques::Serialization::ReadVarInt(aReader)&0xffffffffu;
    if (Repeat||Status==QuestStateReport)
        Targets=TiltedPhoques::Serialization::ReadString(aReader);
    aReader.ReadBits(tmp,1);
    RewardCandidate=tmp!=0;
    aReader.ReadBits(tmp,1);
    LocalStage=tmp!=0;
    RewardToken=RewardPlayer=0; RewardItem={};
    if (Status>Stopped&&Status!=HomePurchased&&Status!=HomeFurnished&&Status!=HomePlotPurchased&&Status!=HomeRoomChanged&&Status!=HomeStewardOrdered&&Status!=HomeStewardPiece&&Status!=HomeStewardCompleted&&Status!=HomeTrophyBuilt&&Status!=HomeResidentPurchased&&Status!=HomeStewardChanged&&Status!=HomeLumberReport&&Status!=HomeLumberDelta&&Status!=HomeConstructionPiece&&Status!=HomeStateRequest&&Status!=HomeStateReport&&Status!=HomeSavedConstructionPiece&&Status!=QuestStateReport)
    {
        RewardToken=TiltedPhoques::Serialization::ReadVarInt(aReader)&0xffffffffu;
        RewardItem.Deserialize(aReader);
        RewardPlayer=TiltedPhoques::Serialization::ReadVarInt(aReader)&0xffffffffu;
    }
    HomePart={}; HomeIndex=0;
    if (Status==HomeStewardPiece||Status==HomeTrophyBuilt||Status==HomeStewardChanged||Status==HomeConstructionPiece||Status==HomeSavedConstructionPiece)
    {
        HomePart.Deserialize(aReader);
        aReader.ReadBits(tmp,16); HomeIndex=tmp&0xffff;
    }
    if (Status==HomeResidentPurchased)
    {
        aReader.ReadBits(tmp,16); HomeIndex=tmp&0xffff;
        if(!HomeIndex)HomePart.Deserialize(aReader);
    }
    HomeTicket=HomeSequence=HomeBalance=0;
    if (Status==HomeLumberReport||Status==HomeLumberDelta)
    {
        HomeTicket=TiltedPhoques::Serialization::ReadVarInt(aReader)&0xffffffffu;
        HomeSequence=TiltedPhoques::Serialization::ReadVarInt(aReader)&0xffffffffu;
        HomeBalance=TiltedPhoques::Serialization::ReadVarInt(aReader)&0xffffffffu;
    }
}
