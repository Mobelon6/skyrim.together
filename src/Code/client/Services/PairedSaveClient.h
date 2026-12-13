#pragma once
#include <cstdint>
struct NotifyPairedSave;
namespace PairedSaveClient
{
void OnMessage(const NotifyPairedSave&) noexcept;
void WriteFinished(uint64_t token,bool ok) noexcept;
void Reset() noexcept;
// Cancel only the paired round, not local save evidence or token ordering.
void PartyChanged() noexcept;
uint64_t NextQuickToken() noexcept;
bool RequestQuick(uint64_t token,bool filesMissing=false) noexcept;
}
