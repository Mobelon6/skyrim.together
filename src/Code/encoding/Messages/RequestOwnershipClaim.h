#pragma once

#include "Message.h"

struct RequestOwnershipClaim final : ClientMessage
{
    static constexpr uint32_t ReplicaOnly=0;
    static constexpr ClientOpcode Opcode = kRequestOwnershipClaim;

    RequestOwnershipClaim()
        : ClientMessage(Opcode)
    {
    }

    virtual ~RequestOwnershipClaim() = default;

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const RequestOwnershipClaim& achRhs) const noexcept { return ServerId == achRhs.ServerId && ExpectedOwnershipEpoch == achRhs.ExpectedOwnershipEpoch && NativeBrawl == achRhs.NativeBrawl && NativeFollower == achRhs.NativeFollower && NativeGuard == achRhs.NativeGuard && GetOpcode() == achRhs.GetOpcode(); }

    uint32_t ServerId{};
    uint32_t ExpectedOwnershipEpoch{};
    bool NativeBrawl{};
    bool NativeFollower{};
    bool NativeGuard{};
};
