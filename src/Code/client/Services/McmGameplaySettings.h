#pragma once
#include <cstdint>
struct ServerSettings;
namespace McmGameplaySettings
{
void Publish(const ServerSettings&) noexcept;
void Reset() noexcept;
int32_t Read(int32_t key) noexcept; // key 0: offline/guest/admin = 0/1/2; key 11: admin with confirmed duo
int32_t Submit(int32_t key,int32_t value) noexcept; // queued, not server acceptance
}
