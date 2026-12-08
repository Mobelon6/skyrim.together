#pragma once
#include <cstdint>
#include <cstddef>
#include <string_view>

namespace QuestRecovery
{
inline constexpr std::size_t MaxPrefix=4096;
inline constexpr std::size_t MaxTargets=2048;
// A report describes one currently reached stage and its exact native
// predecessor set/aliases. It is not a request to execute old quest history.
constexpr bool ValidReport(uint16_t stage,std::string_view prefix,bool repeat,
    bool local,bool reward) noexcept
{
    return stage&&!prefix.empty()&&prefix.size()<=MaxPrefix&&!repeat&&!local&&!reward;
}
// Only an existing matching incomplete run may receive a missing simple
// stage. Native stage numbers are not a timeline, and no new quest is started.
constexpr bool CanRestore(bool active,bool reached,bool hasItems,bool matches,
    bool localBarrier) noexcept
{
    return active&&!reached&&!hasItems&&matches&&!localBarrier;
}
// A known target tuple may appear or change during the same native
// repeatable instance. An empty tuple invalidates eligibility, but
// does not erase the local run identity. Never adopt a different
// instance merely because a late stage packet arrived.
constexpr bool RefreshRepeatTargets(uint32_t registered,uint32_t observed,
    std::string_view targets) noexcept
{
    return registered==observed&&targets.size()<=MaxTargets;
}
constexpr bool MatchingRepeatTargets(std::string_view local,std::string_view peer) noexcept
{
    return !local.empty()&&local.size()<=MaxTargets&&local==peer;
}
// Duplicate actual live notices may be delivered again. The native
// receiver checks IsStageReached, but an old reward round is not restarted.
constexpr bool StartRewardRound(bool first,bool local,bool candidate,uint16_t stage) noexcept
{
    return first&&!local&&candidate&&stage;
}
}
