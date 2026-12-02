#pragma once
#include <cstdint>

namespace EstateDoor
{
// This field used to carry only Skyrim's pre-activation open state (0–4).
// These values carry the observed result for ordinary estate doors.
enum State : uint8_t { Closed=5, Open=6 };
constexpr bool Result(uint8_t state) noexcept {return state==Closed || state==Open;}
}
