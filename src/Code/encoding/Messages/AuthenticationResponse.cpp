#include <Messages/AuthenticationResponse.h>

void AuthenticationResponse::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, static_cast<uint32_t>(Type));
    Serialization::WriteBool(aWriter, SKSEActive);
    Serialization::WriteBool(aWriter, MO2Active);
    Serialization::WriteString(aWriter, Version);
    UserMods.Serialize(aWriter);
    Settings.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, PlayerId);
    if (std::string_view(Version.data(),Version.size()).ends_with("-stm-auto6"))
    {
        Serialization::WriteBool(aWriter,HistoryAvailable);
        Serialization::WriteVarInt(aWriter,CampaignSave.Campaign);
        Serialization::WriteVarInt(aWriter,CampaignSave.Character);
        Serialization::WriteVarInt(aWriter,CampaignSave.Applied.Revision);
        Serialization::WriteVarInt(aWriter,CampaignSave.Applied.Tag);
        Serialization::WriteVarInt(aWriter,DropStatus.size());
        for (const auto& status:DropStatus)
        {
            Serialization::WriteVarInt(aWriter,status.Token);
            Serialization::WriteVarInt(aWriter,status.Remaining);
        }
    }
}

void AuthenticationResponse::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    Type = static_cast<ResponseType>(Serialization::ReadVarInt(aReader) & 0xFFFFFFFF);
    SKSEActive = Serialization::ReadBool(aReader);
    MO2Active = Serialization::ReadBool(aReader);
    Version = Serialization::ReadString(aReader);
    UserMods.Deserialize(aReader);
    Settings.Deserialize(aReader);
    PlayerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    if (std::string_view(Version.data(),Version.size()).ends_with("-stm-auto6"))
    {
        HistoryAvailable=Serialization::ReadBool(aReader);
        CampaignSave.Campaign=Serialization::ReadVarInt(aReader);
        CampaignSave.Character=Serialization::ReadVarInt(aReader);
        CampaignSave.Applied.Revision=Serialization::ReadVarInt(aReader)&0xffffffff;
        CampaignSave.Applied.Tag=Serialization::ReadVarInt(aReader);
        const auto count=Serialization::ReadVarInt(aReader);
        if (count>LiveDropRegistry::MaxRecoveryTokens) {Type=ResponseType::kCampaignUnavailable;return;}
        DropStatus.clear();
        for (uint64_t i=0;i<count;++i)
        {
            const auto token=Serialization::ReadVarInt(aReader);
            const auto remaining=Serialization::ReadVarInt(aReader);
            if (remaining>UINT32_MAX) {Type=ResponseType::kCampaignUnavailable;return;}
            DropStatus.push_back({token,static_cast<uint32_t>(remaining)});
        }
    }
}
