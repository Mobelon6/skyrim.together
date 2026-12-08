#pragma once

#include "Message.h"
#include <Structs/ObjectData.h>

using TiltedPhoques::Vector;

struct AssignObjectsRequest final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kAssignObjectsRequest;

    AssignObjectsRequest()
        : ClientMessage(Opcode)
    {
    }

    virtual ~AssignObjectsRequest() = default;

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const AssignObjectsRequest& acRhs) const noexcept { return Objects == acRhs.Objects && GetOpcode() == acRhs.GetOpcode() && HasVendorView==acRhs.HasVendorView && VendorView==acRhs.VendorView; }

    Vector<ObjectData> Objects{};
    // Current native barter target only. Empty ID with HasVendorView closes it.
    bool HasVendorView{};
    GameId VendorView{};
};
