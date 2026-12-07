#pragma once
#include <cstdint>
namespace NativeSave
{
bool Ready() noexcept;
bool WritePeriodic(uint64_t token) noexcept;
}
