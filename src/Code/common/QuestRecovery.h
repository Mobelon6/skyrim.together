#pragma once
#include <cstdint>
#include <cstddef>
#include <string_view>

namespace QuestRecovery
{
inline constexpr std::size_t MaxPrefix=4096;
inline constexpr std::size_t MaxTargets=2048;
// Exact original MG02 scripts, not a generic numeric-stage or geometry rule.
// MG02AmuletTriggerScript.OnActivate (local Game.GetPlayer) takes the
// amulet, enables the collision and sets 40. MG02VisionScene ends by
// setting 50 then disabling its own collision plane. The later original
// journal stages depend on that local passage and vision.
inline constexpr uint32_t Saarthal=0x1F252;
constexpr bool LocalPassageStage(uint32_t quest,uint16_t stage) noexcept
{
    return quest==Saarthal&&(stage==40||stage==50);
}
constexpr bool RequiresLocalPassage(uint32_t quest,uint16_t stage) noexcept
{
    return quest==Saarthal&&(stage==60||stage==70||stage==200);
}
// Waiting for the player's own required actions is not a stalled native
// fragment. Keep the bounded live queue until the prerequisite is reached
// (or its existing quest/session lifetime ends).
constexpr bool AwaitingLocalPassage(uint32_t quest,uint16_t stage,bool reached,
    bool fragmentPending,bool amuletStage,bool visionStage) noexcept
{
    return RequiresLocalPassage(quest,stage)&&!reached&&!fragmentPending&&
        (!amuletStage||!visionStage);
}
constexpr bool PassageReady(bool amuletStage,bool visionStage,bool visionEntered,
    bool collisionKnown,bool collisionDisabled) noexcept
{
    return amuletStage&&visionStage&&visionEntered&&collisionKnown&&collisionDisabled;
}
constexpr bool CanMirrorPassage(uint32_t quest,uint16_t stage,bool ready) noexcept
{
    return !LocalPassageStage(quest,stage)&&(!RequiresLocalPassage(quest,stage)||ready);
}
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
// A native optional reference may be truly empty. A non-null handle
// that currently cannot resolve is unknown, not an empty target.
constexpr bool CanOmitAlias(bool optional,bool assigned) noexcept
{
    return optional&&!assigned;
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
