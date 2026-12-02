#pragma once

#include "Message.h"
#include <Structs/GameId.h>
#include <Structs/Vector3_NetQuantize.h>

using TiltedPhoques::String;

struct EnterInteriorCellRequest final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kEnterInteriorCellRequest;

    EnterInteriorCellRequest()
        : ClientMessage(Opcode)
    {
    }

    virtual ~EnterInteriorCellRequest() = default;

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const EnterInteriorCellRequest& acRhs) const noexcept { return CellId == acRhs.CellId && Position == acRhs.Position && GetOpcode() == acRhs.GetOpcode(); }

    GameId CellId{};
    Vector3_NetQuantize Position{};
};
