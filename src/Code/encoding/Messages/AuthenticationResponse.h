#pragma once

#include "Message.h"
#include <common/CampaignIdentity.h>
#include <common/LiveDropRegistry.h>
#include <Structs/Mods.h>
#include <Structs/ServerSettings.h>

struct AuthenticationResponse final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kAuthenticationResponse;

    enum class ResponseType : uint8_t
    {
        kAccepted,
        kWrongVersion,
        kModsMismatch,
        kClientModsDisallowed,
        kWrongPassword,
        kServerFull,
        kCampaignUnavailable
    };

    AuthenticationResponse()
        : ServerMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const AuthenticationResponse& achRhs) const noexcept { return GetOpcode() == achRhs.GetOpcode() && Type == achRhs.Type && UserMods == achRhs.UserMods && Settings == achRhs.Settings && PlayerId == achRhs.PlayerId && CampaignSave==achRhs.CampaignSave && DropStatus==achRhs.DropStatus && HistoryAvailable==achRhs.HistoryAvailable; }

    ResponseType Type{ResponseType::kAccepted};
    bool SKSEActive{false};
    bool MO2Active{false};
    String Version;
    Mods UserMods{};
    ServerSettings Settings{};
    uint32_t PlayerId{};
    CampaignIdentity::Stamp CampaignSave{};
    std::vector<LiveDropRegistry::Status> DropStatus{};
    bool HistoryAvailable{};
};
