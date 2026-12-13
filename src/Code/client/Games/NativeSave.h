#pragma once
#include <cstdint>
namespace NativeSave
{
void Poll() noexcept;
bool Ready() noexcept;
bool WritePeriodic(uint64_t token) noexcept;
void RotatePeriodic(uint64_t token) noexcept;
bool QuickReady() noexcept;
bool WriteQuick(uint64_t token) noexcept;
bool HasQuick(uint64_t token) noexcept;
void RotateQuick(uint64_t token) noexcept;
void ResetEvidence() noexcept;
}
