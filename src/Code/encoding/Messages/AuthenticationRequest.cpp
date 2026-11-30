#include <Messages/AuthenticationRequest.h>

void AuthenticationRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, DiscordId);
    Serialization::WriteBool(aWriter, SKSEActive);
    Serialization::WriteBool(aWriter, MO2Active);
    Serialization::WriteString(aWriter, Token);
    Serialization::WriteString(aWriter, Version);
    UserMods.Serialize(aWriter);
    Serialization::WriteString(aWriter, Username);
    WorldSpaceId.Serialize(aWriter);
    CellId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, Level);
    PlayerTime.Serialize(aWriter);
    if (std::string_view(Version.data(),Version.size()).ends_with("-stm-auto2"))
    {
        Serialization::WriteVarInt(aWriter,CampaignSave.Campaign);
        Serialization::WriteVarInt(aWriter,CampaignSave.Character);
        Serialization::WriteVarInt(aWriter,CampaignSave.Applied.Revision);
        Serialization::WriteVarInt(aWriter,CampaignSave.Applied.Tag);
        Serialization::WriteString(aWriter,CampaignSecret);
    }
}

void AuthenticationRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);

    DiscordId = Serialization::ReadVarInt(aReader);
    SKSEActive = Serialization::ReadBool(aReader);
    MO2Active = Serialization::ReadBool(aReader);
    Token = Serialization::ReadString(aReader);
    Version = Serialization::ReadString(aReader);
    UserMods.Deserialize(aReader);
    Username = Serialization::ReadString(aReader);
    WorldSpaceId.Deserialize(aReader);
    CellId.Deserialize(aReader);
    Level = Serialization::ReadVarInt(aReader) & 0xFFFF;
    PlayerTime.Deserialize(aReader);
    if (std::string_view(Version.data(),Version.size()).ends_with("-stm-auto2"))
    {
        CampaignSave.Campaign=Serialization::ReadVarInt(aReader);
        CampaignSave.Character=Serialization::ReadVarInt(aReader);
        CampaignSave.Applied.Revision=Serialization::ReadVarInt(aReader)&0xffffffff;
        CampaignSave.Applied.Tag=Serialization::ReadVarInt(aReader);
        CampaignSecret=Serialization::ReadString(aReader);
    }
}
