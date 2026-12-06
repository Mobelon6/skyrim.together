
#include <Messages/NotifyQuestUpdate.h>
#include <TiltedCore/Serialization.hpp>
#include <algorithm>

void NotifyQuestUpdate::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Id.Serialize(aWriter);
    aWriter.WriteBits(Stage, 16);
    aWriter.WriteBits(Status, 8);
    aWriter.WriteBits(ClientQuestType, 8);
    TiltedPhoques::Serialization::WriteVarInt(aWriter, SharedRun);
    TiltedPhoques::Serialization::WriteVarInt(aWriter, Speaker);
    TiltedPhoques::Serialization::WriteVarInt(aWriter, Encounter);
    if (Encounter) Subject.Serialize(aWriter);
    TiltedPhoques::Serialization::WriteString(aWriter, Targets);
    aWriter.WriteBits(CheckInstance,1);
    TiltedPhoques::Serialization::WriteVarInt(aWriter,ExpectedInstance);
    TiltedPhoques::Serialization::WriteString(aWriter,RecoveryWitness);
    aWriter.WriteBits(static_cast<uint8_t>(Delivery),2);
    TiltedPhoques::Serialization::WriteVarInt(aWriter,RewardToken);
    if (RewardToken) TiltedPhoques::Serialization::WriteString(aWriter,RewardState);
    const auto count=std::min<size_t>(RequiredLocalStages.size(),255);
    aWriter.WriteBits(count,8);
    for (size_t i=0;i<count;++i) aWriter.WriteBits(RequiredLocalStages[i],16);
}

void NotifyQuestUpdate::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);
    Id.Deserialize(aReader);

    uint64_t tmp;
    aReader.ReadBits(tmp, 16);
    Stage = tmp & 0xFFFF;

    aReader.ReadBits(tmp, 8);
    Status = tmp & 0xFF;

    aReader.ReadBits(tmp, 8);
    ClientQuestType = tmp & 0xFF;
    SharedRun = static_cast<uint32_t>(TiltedPhoques::Serialization::ReadVarInt(aReader));
    Speaker = static_cast<uint32_t>(TiltedPhoques::Serialization::ReadVarInt(aReader));
    Encounter = static_cast<uint32_t>(TiltedPhoques::Serialization::ReadVarInt(aReader));
    if (Encounter) Subject.Deserialize(aReader);
    Targets = TiltedPhoques::Serialization::ReadString(aReader);
    aReader.ReadBits(tmp,1);
    CheckInstance=tmp!=0;
    ExpectedInstance=static_cast<uint32_t>(TiltedPhoques::Serialization::ReadVarInt(aReader));
    RecoveryWitness=TiltedPhoques::Serialization::ReadString(aReader);
    aReader.ReadBits(tmp,2);
    Delivery=static_cast<DeliveryKind>(tmp);
    RewardToken=TiltedPhoques::Serialization::ReadVarInt(aReader);
    RewardState.clear();
    if (RewardToken) RewardState=TiltedPhoques::Serialization::ReadString(aReader);
    aReader.ReadBits(tmp,8);
    const auto count=tmp;
    RequiredLocalStages.clear();
    for (size_t i=0;i<count;++i)
    {
        aReader.ReadBits(tmp,16);
        RequiredLocalStages.push_back(static_cast<uint16_t>(tmp));
    }
}
