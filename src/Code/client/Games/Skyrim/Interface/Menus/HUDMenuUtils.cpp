
#include <Games/Skyrim/Interface/Menus/HUDMenuUtils.h>
#include <Games/Skyrim/NetImmerse/NiCamera.h>
#include <algorithm>
#include <cmath>

namespace HUDMenuUtils
{
static float (*CameraWorldToCam)[4][4] = nullptr;
static const NiRect<float>* CameraPort = nullptr;

bool WorldPtToScreenPt3(const NiPoint3& aWorldPt, NiPoint3& aScreenPt)
{
    return NiCamera::WorldPtToScreenPt3(reinterpret_cast<float*>(CameraWorldToCam), CameraPort, &aWorldPt, &aScreenPt.x, &aScreenPt.y, &aScreenPt.z, 1e-5f);
}
bool ProjectPeerHud(const NiPoint3& p,NiPoint3& uv,bool& front) noexcept
{
    if (!CameraWorldToCam||!CameraPort) return false;
    const auto& m=*CameraWorldToCam;
    const auto component=[&](int i){return m[i][0]*p.x+m[i][1]*p.y+m[i][2]*p.z+m[i][3];};
    const float w=component(3);
    if (!std::isfinite(w)) return false;
    front=w>1e-5f;
    if (front)
    {
        if (!WorldPtToScreenPt3(p,uv)) return false;
    }
    else
    {
        // Homogeneous x/y bearing, with positive divisor so turning past
        // the camera plane does not flip the arrow to the opposite side.
        const float d=std::max(std::abs(w),1e-5f);
        const float x=std::clamp(component(0)/d,-1e4f,1e4f);
        const float y=std::clamp(component(1)/d,-1e4f,1e4f);
        uv.x=.5f+.5f*x; uv.y=.5f+.5f*y; uv.z=-1.f;
    }
    return std::isfinite(uv.x)&&std::isfinite(uv.y);
}
} // namespace HUDMenuUtils

static TiltedPhoques::Initializer s_Init(
    []()
    {
        POINTER_SKYRIMSE(float[4][4], s_matrix, 406126);
        POINTER_SKYRIMSE(NiRect<float>, s_port, 406160);

        HUDMenuUtils::CameraWorldToCam = s_matrix.Get();
        HUDMenuUtils::CameraPort = s_port.Get();
    });
