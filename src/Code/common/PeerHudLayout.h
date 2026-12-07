#pragma once
#include <algorithm>
#include <cmath>

namespace PeerHudLayout
{
struct Point {float X{},Y{};};
struct Placement {Point Center{},Direction{};bool Edge{};};
inline Placement Place(float width,float height,float scale,Point target,bool front) noexcept
{
    const float margin=std::min(36.f*scale,std::min(width,height)*.24f);
    const Point mid{width*.5f,height*.5f};
    const bool visible=front&&target.X>=margin&&target.X<=width-margin&&
        target.Y>=margin&&target.Y<=height-margin;
    if (visible) return {target,{},false};
    float x=target.X-mid.X,y=target.Y-mid.Y;
    float length=std::hypot(x,y);
    if (!std::isfinite(length)||length<.001f) {x=0.f;y=1.f;length=1.f;}
    const float factor=std::max(std::abs(x)/std::max(1.f,mid.X-margin),
                                std::abs(y)/std::max(1.f,mid.Y-margin));
    return {{mid.X+x/factor,mid.Y+y/factor},{x/length,y/length},true};
}
inline float ReplyAlpha(float secondsSinceClose) noexcept
{
    return std::clamp((5.5f-secondsSinceClose)/1.5f,0.f,1.f);
}
}
