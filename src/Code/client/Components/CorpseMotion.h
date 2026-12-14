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
    uintptr_t model{};
    uint64_t missingSince{};
    bool missing{},attempted{};

    // Require repeated observations on the same loaded model. A naturally
    // sleeping ragdoll must not get woken every time a new position arrives.
    bool RepairDue(uint64_t now,uintptr_t node,bool absent) noexcept
    {
        if (node!=model)
        {
            model=node;
            missing=attempted=false;
        }
        if (!node || !tracking || !settled || !absent || attempted)
        {
            missing=false;
            return false;
        }
        if (!missing || now<missingSince)
        {
            missing=true;
            missingSince=now;
            return false;
        }
        if (now-missingSince<1500) return false;
        attempted=true;
        return true;
    }

    bool Observe(uint64_t now,float a,float b,float c) noexcept
    {
        if (!std::isfinite(a)||!std::isfinite(b)||!std::isfinite(c))
        { missing=tracking=settled=false;return false; }
        const float dx=a-x,dy=b-y,dz=c-z;
        if (!tracking || now<since || dx*dx+dy*dy+dz*dz>64.f)
        {
            x=a;y=b;z=c;since=now;tracking=true;missing=settled=false;
            return false;
        }
        if (settled || now-since<350) return false;
        settled=true;
        return true;
    }
};
