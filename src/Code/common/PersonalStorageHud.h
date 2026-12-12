#pragma once
#include <cstdint>
#include <cmath>

namespace PersonalStorageHud
{
enum Mode:uint32_t {Hidden,Common,Personal};
enum class AccessAction:uint8_t {Wait,Open,Busy,Cancel};
constexpr AccessAction DecideAccess(bool valid,bool online,uint32_t owner,uint32_t self,bool expired) noexcept
{
    if (!valid||expired) return AccessAction::Cancel;
    if (!online) return AccessAction::Open;
    if (!owner||!self) return AccessAction::Wait;
    return owner==self?AccessAction::Open:AccessAction::Busy;
}
// A proven individual rental supersedes a live manual claim, but only
// while the original bed ownership remains valid.
enum class MenuAccessAction:uint8_t {Normal,Rental,Expired,Busy};
constexpr MenuAccessAction MenuAccess(bool rented,bool rentalValid,bool occupied) noexcept
{
    if(rented)return rentalValid?MenuAccessAction::Rental:MenuAccessAction::Expired;
    return occupied?MenuAccessAction::Busy:MenuAccessAction::Normal;
}
// The claim must still belong to this player when the native close
// completes. "Not occupied by a peer" also includes a lost claim.
// Releasing an existing local designation needs no new claim.
constexpr bool SwitchAccess(bool wasAssigned,bool online,uint32_t owner,uint32_t self) noexcept
{
    if (!online) return true;
    return wasAssigned?(!owner||(self&&owner==self)):(self&&owner==self);
}
enum class SwitchPhase:uint8_t {Idle,Claiming,Closing,Opening};
enum class SwitchAction:uint8_t {Wait,Open,Complete,Cancel};
// Only the native menu lifecycle authorizes the next single open.
constexpr SwitchAction DecideSwitch(SwitchPhase phase,bool valid,bool menuOpen,
    uint32_t visible,uint32_t oldTarget,uint32_t newTarget,bool ready,bool expired) noexcept
{
    if (!valid||phase==SwitchPhase::Idle) return SwitchAction::Cancel;
    if (phase==SwitchPhase::Opening&&menuOpen&&visible==newTarget) return SwitchAction::Complete;
    if (expired) return SwitchAction::Cancel;
    if (menuOpen)
    {
        if (phase==SwitchPhase::Closing&&visible==oldTarget) return SwitchAction::Wait;
        // A different menu target must never be replaced by a stale click.
        return SwitchAction::Cancel;
    }
    return phase==SwitchPhase::Closing&&ready?SwitchAction::Open:SwitchAction::Wait;
}
inline constexpr float Left=.445f,Top=.914f,Right=.635f,Bottom=.961f;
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
        // A missing mouse-up must not turn a later unrelated press into
        // a click on an obsolete HUD generation.
        if (Captured&&Frame==frame) return true;
        if (Captured) *this={};
        if (!frame||!Hit(p)) return false;
        Frame=frame;Captured=true;return true;
    }
    bool Up(uint64_t frame,Point p,bool& toggle) noexcept
    {
        toggle=Captured&&frame&&Frame==frame&&Hit(p);
        if (!Captured) return false;
        *this={};return true;
    }
};
}
