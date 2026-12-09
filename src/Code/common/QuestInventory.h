#pragma once
#include <Structs/Inventory.h>
#include <algorithm>

namespace QuestInventory
{
// Native base-only removal cannot identify one of two same-base stacks.
// Preserve the entire affected base when either snapshot proves that a
// protected alias exists; ordinary unrelated bases remain synchronizable.
inline Vector<GameId> ProtectedBases(const Inventory& current,const Inventory* source=nullptr)
{
    Vector<GameId> result{};
    const auto collect=[&](const Inventory& inventory)
    {
        for(const auto& entry:inventory.Entries)
            if(entry.IsQuestItem&&entry.BaseId&&
                std::find(result.begin(),result.end(),entry.BaseId)==result.end())
                result.push_back(entry.BaseId);
    };
    collect(current);
    if(source)collect(*source);
    return result;
}
inline bool ProtectedBase(const Vector<GameId>& bases,const GameId& id) noexcept
{
    return std::find(bases.begin(),bases.end(),id)!=bases.end();
}
}
