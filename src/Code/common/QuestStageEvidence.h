#pragma once
#include <cstdint>

namespace QuestStageEvidence
{
// Stage bits and elapsed time are not proof that its native log fragments
// finished. The policy is deliberately limited to the currently observed run.
struct Observation
{
    uint32_t Expected{},Done{};
    bool Started{},Geometry{},Travel{},Ambiguous{};
    bool Confirmed() const noexcept {return Started&&Done>=Expected;}
    void Finish() noexcept {if (Done<Expected) ++Done;}
    bool RequiresLocal() const noexcept
    {return !Confirmed()||Ambiguous||(Geometry&&!Travel);}
};
}
