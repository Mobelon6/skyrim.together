#pragma once
#include <cstdint>
#include <string_view>

namespace QuestRecovery
{
inline constexpr size_t MaxPrefix=4096;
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
// Duplicate actual live notices may be delivered again. The native
// receiver checks IsStageReached, but an old reward round is not restarted.
constexpr bool StartRewardRound(bool first,bool local,bool candidate,uint16_t stage) noexcept
{
    return first&&!local&&candidate&&stage;
}
}
