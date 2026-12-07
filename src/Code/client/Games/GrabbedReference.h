#pragma once

#include <VersionDb.h>
#include <cstdint>
#include <cstring>

struct PlayerCharacter;

inline uint32_t GrabbedHandle(const PlayerCharacter& player) noexcept
{
    // CommonLibSSE-NG GetGrabbedRef: AE ObjectRefHandle at 0x8D0.
    if (VersionDb::Get().GetLoadedVersionString()!="1.6.1170.0") return 0;
    uint32_t handle{};
    std::memcpy(&handle,reinterpret_cast<const uint8_t*>(&player)+0x8D0,sizeof(handle));
    return handle;
}
