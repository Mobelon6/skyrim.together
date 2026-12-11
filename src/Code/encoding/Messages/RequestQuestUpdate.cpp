
#include <Messages/RequestQuestUpdate.h>
#include <Structs/WireRead.h>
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
    using namespace WireRead;
    const auto invalid=[&]{Status=0xff;};
    if (!WireRead::Id(aReader,Id)||!Bits(aReader,Stage,16)||
        !Bits(aReader,Status,8)||Status>QuestStateReport||
        !Bits(aReader,ClientQuestType,8)||!Bits(aReader,JournalQuest,1)||
        !Bits(aReader,Repeat,1)) return invalid();
    Instance=0;Targets.clear();
    if (Repeat&&!UInt32(aReader,Instance)) return invalid();
    if ((Repeat||Status==QuestStateReport)&&!WireRead::String(aReader,Targets)) return invalid();
    if (!Bits(aReader,RewardCandidate,1)||!Bits(aReader,LocalStage,1)) return invalid();
    RewardToken=RewardPlayer=0;RewardItem={};
    if (Status>Stopped&&Status<=RewardKept)
    {
        if (!UInt32(aReader,RewardToken)||!WireRead::Id(aReader,RewardItem)||
            !UInt32(aReader,RewardPlayer)) return invalid();
    }
    HomePart={};HomeIndex=0;
    if (Status==HomeStewardPiece||Status==HomeTrophyBuilt||Status==HomeStewardChanged||
        Status==HomeConstructionPiece||Status==HomeSavedConstructionPiece)
    {
        if (!WireRead::Id(aReader,HomePart)||!Bits(aReader,HomeIndex,16)) return invalid();
    }
    if (Status==HomeResidentPurchased)
    {
        if (!Bits(aReader,HomeIndex,16)||(!HomeIndex&&!WireRead::Id(aReader,HomePart)))
            return invalid();
    }
    HomeTicket=HomeSequence=HomeBalance=0;
    if (Status==HomeLumberReport||Status==HomeLumberDelta)
    {
        if (!UInt32(aReader,HomeTicket)||!UInt32(aReader,HomeSequence)||
            !UInt32(aReader,HomeBalance)) return invalid();
    }
}
