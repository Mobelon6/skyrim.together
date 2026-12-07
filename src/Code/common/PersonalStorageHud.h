#pragma once
#include <cstdint>
#include <cmath>

namespace PersonalStorageHud
{
enum Mode:uint32_t {Hidden,Common,Personal};
inline constexpr float Left=.815f,Top=.937f,Right=.985f,Bottom=.982f;
struct Point {float X{},Y{};};
inline bool Valid(Point p) noexcept
{return std::isfinite(p.X)&&std::isfinite(p.Y)&&p.X>=0&&p.X<=1&&p.Y>=0&&p.Y<=1;}
inline bool Hit(Point p) noexcept
{return Valid(p)&&p.X>=Left&&p.X<Right&&p.Y>=Top&&p.Y<Bottom;}
struct Press
{
    uint64_t Frame{};
    bool Captured{};
    bool Down(uint64_t frame,Point p) noexcept
    {
        if (Captured) return true;
        if (!frame||!Hit(p)) return false;
        Frame=frame;Captured=true;return true;
    }
    bool Up(uint64_t frame,Point p,bool& toggle) noexcept
    {
        toggle=Captured&&Frame==frame&&Hit(p);
        if (!Captured) return false;
        *this={};return true;
    }
};
}
