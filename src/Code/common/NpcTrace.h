#pragma once

#include <Messages/CharacterSpawnRequest.h>
#include <spdlog/spdlog.h>
#include <cstdint>
#include <string_view>

namespace NpcTrace
{
inline void Record(uint32_t actor, uint32_t epoch, uint32_t player,
    std::string_view stage, std::string_view reason, uint32_t localForm = 0)
{
    spdlog::info("STM npc trace: replica actor {:X}, epoch {}, player {}, stage {}, local {:X}, reason {}",
        actor, epoch, player, stage, localForm, reason);
}

inline void Snapshot(const CharacterSpawnRequest& snapshot, uint32_t player,
    std::string_view stage, std::string_view reason, uint32_t localForm = 0, uint32_t localPick = 0)
{
    if (snapshot.IsPlayer || snapshot.IsPlayerSummon) return;

    spdlog::info("STM npc trace: replica actor {:X}, epoch {}, player {}, stage {}, local {:X}, reason {}, "
                 "form {:X}, cell {:X}, world {:X}, base {:X}, pick {:X}, dead {}, local pick {:X}",
        snapshot.ServerId, snapshot.OwnershipEpoch, player, stage, localForm, reason,
        snapshot.FormId.LogFormat(), snapshot.CellId.LogFormat(), snapshot.WorldSpaceId.LogFormat(),
        snapshot.BaseId.LogFormat(), snapshot.LeveledNpcPickId.LogFormat(), snapshot.IsDead, localPick);
}
}
