#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>

namespace FocusTiming
{
// Window messages can run outside the serialized world update. Even a
// loss/return pair between frames must retain its generation.
inline std::atomic<uint32_t> Events{};
inline void Notify(bool active) noexcept
{
    auto old=Events.load();
    while (!Events.compare_exchange_weak(old,((old+2u)&~1u)|unsigned(!active))) {}
}

struct Monitor
{
    uint32_t Seen{};
    unsigned Normal{}, Doubled{};
    bool Armed{};
    double Remaining{};
    bool Sample(uint32_t event,double wall,float game,float real,float scale,float target) noexcept
    {
        if (event!=Seen)
        {
            if (event&1u) Armed=Normal>=8;
            else
            {
                if (!(Seen&1u)) Armed=event-Seen>=4 && Normal>=8;
                Remaining=Armed?5.:0.;
            }
            Seen=event;
            Doubled=0;
        }
        if (event&1u) return false;
        if (!(wall>0 && wall<1.)) {Doubled=0;return false;}
        Remaining-=wall;
        const bool valid=real>0.f && real<.1f && game>0.f && game<.2f;
        const auto withinTolerance=[](float a,float b){return std::abs(a-b)<.01f;};
        if (valid && withinTolerance(scale,1.f) && withinTolerance(target,1.f) && withinTolerance(game/real,1.f))
        {
            if (Normal<8) ++Normal;
        }
        else Normal=0;
        // Never undo a slow-time effect, a transient long frame or an
        // acceleration that already existed before the focus transition.
        if (Remaining<=0 || !valid || !withinTolerance(scale,2.f) || !withinTolerance(target,2.f) ||
            !withinTolerance(game/real,2.f)) {Doubled=0;return false;}
        if (++Doubled<8) return false;
        Remaining=0;
        Armed=false;
        return true;
    }
};
}
