#pragma once
#include <cstdint>
struct Actor;

// See development/coop-dialogue-recovery, ReplicaPose. Only synchronous
// engine actions of the selected replica may pass the remote AI filter.
struct ScopedReplicaTransition
{
    inline static thread_local const Actor* Current{};
    const Actor* Previous;
    explicit ScopedReplicaTransition(const Actor* actor) noexcept : Previous(Current){ Current=actor; }
    ~ScopedReplicaTransition(){ Current=Previous; }
    ScopedReplicaTransition(const ScopedReplicaTransition&)=delete;
    ScopedReplicaTransition& operator=(const ScopedReplicaTransition&)=delete;
};

namespace ReplicaTransition
{
    // Skyrim.esm AACTs. Native death and bleedout are authoritative. Old
    // knockdown/get-up actions may not undo a subsequent recovery.
    constexpr bool RejectAction(uint32_t id,uint64_t tick,uint64_t barrier) noexcept
    {
        if(id==0x489ED || id==0x5DD59 || id==0x13EC9 || id==0x13ECA)return true;
        return barrier && tick<=barrier && (id==0x9BB4E || id==0xD1FDC || id==0xD1FDD);
    }
    constexpr uint32_t MergeState(uint32_t current,uint32_t sample,bool stale) noexcept
    {
        // A pre-action sit/sleep flag cannot bind a local furniture handle.
        // Leave the native entry/exit (including mounting) in charge of it.
        const auto mask=(0xFu<<14) | (0xFu<<21) | (stale?(7u<<25):0u);
        return (current&mask)|(sample&~mask);
    }
}
