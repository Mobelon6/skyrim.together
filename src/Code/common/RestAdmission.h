#pragma once
#include <chrono>
#include <cstdint>

// The server already has one authoritative calendar. Keep only a temporary
// admission for its next native rest; do not persist a second calendar.
namespace RestAdmission
{
inline uint64_t Now() noexcept
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
constexpr uint64_t ServerLifetime=60000, ClientLifetime=15000, RenewInterval=2000;
struct Lease
{
    uint32_t Owner{},Ticket{};
    uint64_t Connection{},Expires{};
    bool Live(uint64_t now) const noexcept {return Ticket&&now<Expires;}
    bool Matches(uint32_t owner,uint64_t connection,uint32_t ticket) const noexcept
    {return Ticket&&Ticket==ticket&&Owner==owner&&Connection==connection;}
    bool Acquire(uint64_t now,uint32_t owner,uint64_t connection,uint32_t ticket) noexcept
    {
        if(!ticket||(Live(now)&&!Matches(owner,connection,ticket)))return false;
        *this={owner,ticket,connection,now+ServerLifetime};return true;
    }
};
inline bool CanConfirm(uint64_t now,uint32_t ticket,uint64_t until,uint32_t startGeneration,
    uint32_t currentGeneration,bool confirmed) noexcept
{return ticket&&now<until&&startGeneration==currentGeneration&&!confirmed;}
}
