// CTest `l2_audit_test` (L2 `render`):
// 1-to-1 regression tests for Wave B2-L2 fixes:
//  - light_Package::sort() NaN range SWO safety
//  - ConsistantKey::operator< NaN weight SWO safety
//  - CKinematics / CDetail / SGeometry default-ctor + destroy/Unload() member-init safety
//  - bone_map_P std::less pointer ordering + lower_bound

#include "common/xr_test.hpp"

#include "xrCore/xrCore.h"

namespace xray::render::render_sdlgpu
{
[[nodiscard]] bool VerifyL2RenderAudit();
[[nodiscard]] bool VerifyAnimationKeySortAudit();
} // namespace xray::render::render_sdlgpu

namespace
{
void test_l2_render_audit()
{
    Core.Initialize("l2_audit_test", "", /*init_fs=*/false, nullptr);
    CHECK(xray::render::render_sdlgpu::VerifyL2RenderAudit());
    CHECK(xray::render::render_sdlgpu::VerifyAnimationKeySortAudit());
    Core._destroy();
}
} // namespace

int main()
{
    test_l2_render_audit();
    return xr_test::finish("l2_audit_test");
}
