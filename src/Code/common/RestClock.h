#pragma once
#include <cmath>
#include <cstdint>

namespace RestClock
{
template<class Model,class MonthDays>
bool Valid(const Model& t,MonthDays days) noexcept
{
    return t.Year<=9999&&t.Month<12&&t.Day&&t.Day<=days(t.Month)&&
        std::isfinite(t.Time)&&t.Time>=0.f&&t.Time<24.f;
}
template<class Model,class MonthDays>
double HoursBetween(const Model& start,const Model& end,MonthDays days) noexcept
{
    const auto index=[&](const Model& t){
        int64_t n=int64_t(t.Year)*365+t.Day;
        for(uint32_t m=0;m<t.Month;++m)n+=days(m);
        return n;
    };
    return double(index(end)-index(start))*24.0+double(end.Time)-start.Time;
}
// Measure native elapsed time, not the selected slider value. A cancelled
// chooser is not a rest. Do not invent extra hours for a partially ended wait.
inline bool ActualDuration(float hours) noexcept
{return std::isfinite(hours)&&hours>=.5f&&hours<=24.5f;}

template<class Model,class MonthDays>
bool Accept(const Model& start,const Model& arrival,const Model& current,MonthDays days) noexcept
{
    if(!Valid(start,days)||!Valid(arrival,days)||!Valid(current,days))return false;
    const auto duration=HoursBetween(start,arrival,days);
    const auto age=HoursBetween(start,current,days);
    // Allow ordinary transport/tick skew, but not a remote future starting
    // clock or a report older than a complete native rest.
    return ActualDuration(static_cast<float>(duration))&&age>=-.25&&age<=25.0&&
        HoursBetween(current,arrival,days)>0.0;
}
}
