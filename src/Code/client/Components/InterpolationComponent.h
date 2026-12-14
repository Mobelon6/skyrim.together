#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Structs/AnimationVariables.h>
#include <Systems/PlaybackClock.h>

struct InterpolationComponent
{
    struct TimePoint
    {
        // The owner's capture tick
        uint64_t Tick{};
        uint32_t Furniture{};
        glm::vec3 Position{};
        glm::vec3 Rotation{};
        AnimationVariables Variables{};
        float Direction{};
        bool HasLookAt{};
        glm::vec3 LookOffset{};

        TimePoint() = default;
    };

    List<TimePoint> TimePoints;
    // Last displayed position
    glm::vec3 Position;

    PlaybackClock Clock;
    uint32_t Interior{}, Space{};
    bool OutsideArea{};
    uint64_t PreviousAreaTick{};

    bool Matches(uint32_t cell,uint32_t world) const noexcept
    {
        return !OutsideArea && (world ? Space==world : !Space && cell && Interior==cell);
    }

    // Left over from correcting an extrapolation, decays over a few frames instead of popping the actor into place
    glm::vec3 PositionError{};
    bool IsExtrapolating{false};
    bool HasNewTimePoint{false};
};
