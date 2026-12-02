#pragma once

#include <algorithm>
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
    uint64_t Tick{};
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

// Never extrapolate native physics. Use the same render timeline as actors,
// and keep the latest authoritative pose when the buffer runs out.
inline Sample Blend(const Sample& from,const Sample& to,double renderTick) noexcept
{
    if (renderTick>=static_cast<double>(to.Tick) || to.Tick<=from.Tick) return to;
    const auto alpha=static_cast<float>(std::clamp(
        (renderTick-static_cast<double>(from.Tick))/static_cast<double>(to.Tick-from.Tick),0.,1.));
    Sample pose=from;
    constexpr float fullTurn=6.28318530718f;
    for (size_t i=0;i<pose.Position.size();++i)
    {
        pose.Position[i]=std::lerp(from.Position[i],to.Position[i],alpha);
        pose.Rotation[i]=from.Rotation[i]+std::remainder(to.Rotation[i]-from.Rotation[i],fullTurn)*alpha;
    }
    return pose;
}
}
