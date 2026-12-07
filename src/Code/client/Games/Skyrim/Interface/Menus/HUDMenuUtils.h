#pragma once

namespace HUDMenuUtils
{
bool WorldPtToScreenPt3(const NiPoint3& aWorldPt, NiPoint3& aScreenPt);
// Same native HUD matrix; a behind-camera point supplies a bearing, not a visible projection.
bool ProjectPeerHud(const NiPoint3& point,NiPoint3& uv,bool& front) noexcept;
}
