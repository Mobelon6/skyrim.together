#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace LiveDropMotion
{
enum class Phase : uint8_t { None, Held, Settling, Released, Invalid };
struct Sample
{
    Phase State{};
    std::array<float,3> Position{}, Rotation{};
    bool operator==(const Sample&) const = default;

    bool Valid() const noexcept
    {
        if (State<Phase::Held || State>Phase::Released) return false;
        for (auto value : Position)
            if (!std::isfinite(value) || std::abs(value)>8388608.f) return false;
        for (auto angle : Rotation)
            if (!std::isfinite(angle) || std::abs(angle)>6.284f) return false;
        return true;
    }

    bool Near(float x,float y,float z,float distance) const noexcept
    {
        const auto dx=Position[0]-x,dy=Position[1]-y,dz=Position[2]-z;
        return dx*dx+dy*dy+dz*dz<=distance*distance;
    }
};
}
