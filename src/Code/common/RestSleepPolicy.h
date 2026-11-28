#pragma once
#include <cmath>
#include <cstdint>

namespace RestSleepPolicy
{
template<class T,class Days> bool Valid(const T& date,Days days) noexcept
{
    return std::isfinite(date.Time)&&date.Time>=0&&date.Time<24&&
        date.Month<12&&date.Day&&date.Day<=days(date.Month)&&date.Year<=9999;
}
template<class T,class Days> uint8_t Duration(const T& start,const T& end,Days days) noexcept
{
    if(!Valid(start,days)||!Valid(end,days))return 0;
    const auto index=[&](const T& date){
        int64_t result=int64_t(date.Year)*365+date.Day;
        for(unsigned m=0;m<date.Month;++m)result+=days(m);
        return result;
    };
    const double hours=(index(end)-index(start))*24.0+end.Time-start.Time;
    const double rounded=std::round(hours);
    return rounded>=1&&rounded<=24&&std::abs(hours-rounded)<=0.05?
        static_cast<uint8_t>(rounded):0;
}
enum class Mode : uint8_t {Unavailable,Vanilla,Survival};
inline Mode Select(bool pluginLoaded,bool validGlobal,float enabled) noexcept
{
    if(!pluginLoaded)return Mode::Vanilla;
    if(!validGlobal)return Mode::Unavailable;
    if(enabled==0.f)return Mode::Vanilla;
    return enabled==1.f?Mode::Survival:Mode::Unavailable;
}
inline bool RestoreAmount(uint8_t hours,float rate,float& amount) noexcept
{
    if(!hours||hours>24||!std::isfinite(rate)||rate<0.f)return false;
    amount=hours*rate;
    return std::isfinite(amount);
}
}
