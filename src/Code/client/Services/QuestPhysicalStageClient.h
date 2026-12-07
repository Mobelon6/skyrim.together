#pragma once
#include <cstdint>
// Read-only observation of an actual native call in a quest fragment.
// Never invokes a fragment, changes an alias or prevents the original call.
void ObserveNativeQuestGeometry(uint32_t quest,uint32_t instance,uint16_t stage,bool travel) noexcept;
