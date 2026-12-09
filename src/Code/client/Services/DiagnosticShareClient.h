#pragma once
#include <filesystem>
#include <cstdint>
struct World;
struct NotifyDiagnosticTransfer;
namespace DiagnosticShareClient
{
enum class State:int { Idle, Preparing, Awaiting, Sending, Receiving, Building, Complete, Failed };
State GetState() noexcept;
std::filesystem::path Path();
void Start(World&,bool receive) noexcept;
void Cancel(World&) noexcept;
void Update(World&) noexcept;
void OnMessage(World&,const NotifyDiagnosticTransfer&) noexcept;
}
