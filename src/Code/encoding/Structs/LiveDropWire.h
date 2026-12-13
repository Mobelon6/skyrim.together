#pragma once
#include <Structs/GameId.h>
#include <Structs/WireRead.h>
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
    enum Phase : uint8_t { None, Held, Settling, Released, Restore, PlacedHeld, PlacedSettling, PlacedReleased };
    // Placed phases use the mapped REFR identity, never a drop binding.
    bool IsPlaced() const noexcept {return Motion>=PlacedHeld && Motion<=PlacedReleased;}
    GameId PlacedId() const noexcept {return {uint32_t(Token>>32),uint32_t(Token)};}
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
    bool Deserialize(TiltedPhoques::Buffer::Reader& r) noexcept
    {
        using namespace WireRead;
        *this={};Position=glm::vec3{};
        if (!UInt64(r,Token)) return false;
        if (!Token) return true;
        uint64_t packed{};uint32_t phase{};
        if (!Id(r,Cell)||!Id(r,World)||!Bits(r,packed,64)||
            !Float(r,X)||!Float(r,Y)||!Float(r,Z)||
            !UInt32(r,Remaining)||!UInt32(r,phase)||phase>PlacedReleased||
            !UInt32(r,PreviousRemaining)) return false;
        Position.Unpack(packed);Motion=static_cast<uint8_t>(phase);
        return true;
    }
};
