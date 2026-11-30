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
    if (std::string_view(Version.data(),Version.size()).ends_with("-stm-auto2"))
    {
        Serialization::WriteVarInt(aWriter,CampaignSave.Campaign);
        Serialization::WriteVarInt(aWriter,CampaignSave.Character);
        Serialization::WriteVarInt(aWriter,CampaignSave.Applied.Revision);
        Serialization::WriteVarInt(aWriter,CampaignSave.Applied.Tag);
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
    if (std::string_view(Version.data(),Version.size()).ends_with("-stm-auto2"))
    {
        CampaignSave.Campaign=Serialization::ReadVarInt(aReader);
        CampaignSave.Character=Serialization::ReadVarInt(aReader);
        CampaignSave.Applied.Revision=Serialization::ReadVarInt(aReader)&0xffffffff;
        CampaignSave.Applied.Tag=Serialization::ReadVarInt(aReader);
    }
}
