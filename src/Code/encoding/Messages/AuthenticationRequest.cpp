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
    if (std::string_view(Version.data(),Version.size()).ends_with("-stm-auto6"))
    {
        Serialization::WriteVarInt(aWriter,CampaignSave.Campaign);
        Serialization::WriteVarInt(aWriter,CampaignSave.Character);
        Serialization::WriteVarInt(aWriter,CampaignSave.Applied.Revision);
        Serialization::WriteVarInt(aWriter,CampaignSave.Applied.Tag);
        Serialization::WriteString(aWriter,CampaignSecret);
        Serialization::WriteVarInt(aWriter,DropTokens.size());
        for (const auto token:DropTokens) Serialization::WriteVarInt(aWriter,token);
        Serialization::WriteVarInt(aWriter,DropOriginalTokens.size());
        for (const auto token:DropOriginalTokens) Serialization::WriteVarInt(aWriter,token);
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
    if (std::string_view(Version.data(),Version.size()).ends_with("-stm-auto6"))
    {
        CampaignSave.Campaign=Serialization::ReadVarInt(aReader);
        CampaignSave.Character=Serialization::ReadVarInt(aReader);
        CampaignSave.Applied.Revision=Serialization::ReadVarInt(aReader)&0xffffffff;
        CampaignSave.Applied.Tag=Serialization::ReadVarInt(aReader);
        CampaignSecret=Serialization::ReadString(aReader);
        const auto count=Serialization::ReadVarInt(aReader);
        if (count>LiveDropRegistry::MaxRecoveryTokens) {CampaignSecret.clear();return;}
        DropTokens.clear();
        for (uint64_t i=0;i<count;++i) DropTokens.push_back(Serialization::ReadVarInt(aReader));
        const auto originalCount=Serialization::ReadVarInt(aReader);
        if (originalCount>count) {CampaignSecret.clear();return;}
        DropOriginalTokens.clear();
        for (uint64_t i=0;i<originalCount;++i) DropOriginalTokens.push_back(Serialization::ReadVarInt(aReader));
    }
}
