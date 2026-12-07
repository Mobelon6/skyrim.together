#pragma once
struct NotifyPairedSave;
namespace PairedSaveClient
{
void OnMessage(const NotifyPairedSave&) noexcept;
void Reset() noexcept;
}
