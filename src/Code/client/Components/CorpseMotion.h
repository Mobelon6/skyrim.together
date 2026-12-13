#pragma once
#include <cmath>
#include <cstdint>

// Wait for a stationary owner sample. Never extrapolate a ragdoll or
// repeatedly warp a body that Havok cannot place at the requested point.
struct CorpseMotion
{
    float x{},y{},z{};
    uint64_t since{};
    bool tracking{},settled{};

    bool Observe(uint64_t now,float a,float b,float c) noexcept
    {
        if (!std::isfinite(a)||!std::isfinite(b)||!std::isfinite(c))
        { tracking=false;return false; }
        const float dx=a-x,dy=b-y,dz=c-z;
        if (!tracking || now<since || dx*dx+dy*dy+dz*dz>64.f)
        {
            x=a;y=b;z=c;since=now;tracking=true;settled=false;
            return false;
        }
        if (settled || now-since<350) return false;
        settled=true;
        return true;
    }
};
