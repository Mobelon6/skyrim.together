#pragma once
#include <Structs/GameId.h>
#include <Structs/Vector3_NetQuantize.h>
#include <TiltedCore/Serialization.hpp>
#include <cmath>

// Only the current physical stack, not a persistent item history.
struct LiveDropWire
{
    uint64_t Token{};
    GameId Cell{},World{};
    Vector3_NetQuantize Position{};
    float X{},Y{},Z{}; // actual native rotation in radians
    uint32_t Remaining{}; // server status; zero is a consumed stack
    uint32_t PreviousRemaining{}; // actual pre-pickup count in status only
    enum Phase : uint8_t { None, Held, Settling, Released, Restore };
    uint8_t Motion{}; // zero for inventory/drop/pickup events
    bool operator==(const LiveDropWire& rhs) const noexcept
    {
        return Token==rhs.Token&&(!Token||(Cell==rhs.Cell&&World==rhs.World&&Position==rhs.Position&&
            X==rhs.X&&Y==rhs.Y&&Z==rhs.Z&&Remaining==rhs.Remaining&&PreviousRemaining==rhs.PreviousRemaining&&Motion==rhs.Motion));
    }
    bool ValidPlacement() const noexcept
    {
        return Token&&Cell&&std::isfinite(Position.x)&&std::isfinite(Position.y)&&std::isfinite(Position.z)&&
            std::abs(Position.x)<1048576.f&&std::abs(Position.y)<1048576.f&&std::abs(Position.z)<1048576.f&&
            std::isfinite(X)&&std::isfinite(Y)&&std::isfinite(Z);
    }
    void Serialize(TiltedPhoques::Buffer::Writer& w) const noexcept
    {
        TiltedPhoques::Serialization::WriteVarInt(w,Token);
        if (!Token) return;
        Cell.Serialize(w);World.Serialize(w);Position.Serialize(w);
        TiltedPhoques::Serialization::WriteFloat(w,X);
        TiltedPhoques::Serialization::WriteFloat(w,Y);
        TiltedPhoques::Serialization::WriteFloat(w,Z);
        TiltedPhoques::Serialization::WriteVarInt(w,Remaining);
        TiltedPhoques::Serialization::WriteVarInt(w,Motion);
        TiltedPhoques::Serialization::WriteVarInt(w,PreviousRemaining);
    }
    void Deserialize(TiltedPhoques::Buffer::Reader& r) noexcept
    {
        *this={};Position=glm::vec3{};
        Token=TiltedPhoques::Serialization::ReadVarInt(r);
        if (!Token) return;
        Cell.Deserialize(r);World.Deserialize(r);Position.Deserialize(r);
        X=TiltedPhoques::Serialization::ReadFloat(r);
        Y=TiltedPhoques::Serialization::ReadFloat(r);
        Z=TiltedPhoques::Serialization::ReadFloat(r);
        Remaining=TiltedPhoques::Serialization::ReadVarInt(r)&0xffffffffu;
        const auto phase=TiltedPhoques::Serialization::ReadVarInt(r);
        Motion=phase<=Restore?static_cast<uint8_t>(phase):0xff;
        PreviousRemaining=TiltedPhoques::Serialization::ReadVarInt(r)&0xffffffffu;
    }
};
