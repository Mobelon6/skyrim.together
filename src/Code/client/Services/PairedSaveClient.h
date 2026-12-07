#pragma once
#include <cstdint>
struct NotifyPairedSave;
namespace PairedSaveClient
{
void OnMessage(const NotifyPairedSave&) noexcept;
void Reset() noexcept;
uint64_t NextQuickToken() noexcept;
bool RequestQuick(uint64_t token) noexcept;
}
