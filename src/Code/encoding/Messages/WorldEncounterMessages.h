#pragma once

#include "Message.h"
#include <Structs/GameId.h>
#include <Structs/GridCellCoords.h>

namespace WorldEncounter
{
enum class Request : uint8_t { Ready, Start, Entered, Cancel, Rearm };
enum class Reply : uint8_t { Enabled, Granted, Denied };
}

struct RequestWorldEncounter final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kRequestWorldEncounter;
    RequestWorldEncounter() : ClientMessage(Opcode) {}

    WorldEncounter::Request Kind{};
    GameId Trigger{}, Cell{}, WorldSpace{};
    GridCellCoords Grid{};
    uint64_t Nonce{}, LocationEpoch{};

    void SerializeRaw(TiltedPhoques::Buffer::Writer& writer) const noexcept override
    {
        writer.WriteBits(static_cast<uint8_t>(Kind), 3);
        Trigger.Serialize(writer);
        Cell.Serialize(writer);
        WorldSpace.Serialize(writer);
        Grid.Serialize(writer);
        Serialization::WriteVarInt(writer, Nonce);
        Serialization::WriteVarInt(writer, LocationEpoch);
    }

    void DeserializeRaw(TiltedPhoques::Buffer::Reader& reader) noexcept override
    {
        ClientMessage::DeserializeRaw(reader);
        uint64_t kind{};
        reader.ReadBits(kind, 3);
        Kind = static_cast<WorldEncounter::Request>(kind);
        Trigger.Deserialize(reader);
        Cell.Deserialize(reader);
        WorldSpace.Deserialize(reader);
        Grid.Deserialize(reader);
        Nonce = Serialization::ReadVarInt(reader);
        LocationEpoch = Serialization::ReadVarInt(reader);
    }
};

struct NotifyWorldEncounter final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kNotifyWorldEncounter;
    NotifyWorldEncounter() : ServerMessage(Opcode) {}

    WorldEncounter::Reply Kind{};
    GameId Trigger{};
    uint64_t Nonce{};

    void SerializeRaw(TiltedPhoques::Buffer::Writer& writer) const noexcept override
    {
        writer.WriteBits(static_cast<uint8_t>(Kind), 2);
        Trigger.Serialize(writer);
        Serialization::WriteVarInt(writer, Nonce);
    }

    void DeserializeRaw(TiltedPhoques::Buffer::Reader& reader) noexcept override
    {
        ServerMessage::DeserializeRaw(reader);
        uint64_t kind{};
        reader.ReadBits(kind, 2);
        Kind = static_cast<WorldEncounter::Reply>(kind);
        Trigger.Deserialize(reader);
        Nonce = Serialization::ReadVarInt(reader);
    }
};
