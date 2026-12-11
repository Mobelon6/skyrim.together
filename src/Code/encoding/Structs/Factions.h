#pragma once

#include "Faction.h"

using TiltedPhoques::Vector;

struct Factions
{
    Factions() = default;
    ~Factions() = default;

    bool operator==(const Factions& acRhs) const noexcept;
    bool operator!=(const Factions& acRhs) const noexcept;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    bool Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;

    Vector<Faction> NpcFactions;
    Vector<Faction> ExtraFactions;
};
