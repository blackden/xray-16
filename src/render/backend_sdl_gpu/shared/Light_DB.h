#pragma once

#include "light.h"
#include "Light_Package.h"

namespace xray::render::RENDER_NAMESPACE
{
class CLight_DB
{
private:
    xr_vector<ref_light> v_static;
    xr_vector<ref_light> v_hemi;

public:
    ref_light sun;
    light_Package package;

public:
    void add_light(light* L, IRender_Sector::sector_id_t sector_id = IRender_Sector::INVALID_SECTOR_ID);

    void Load(IReader* fs);
#if RENDER != R_R1
    void LoadHemi();
#endif
    void Unload();
    void DetachForRetain();
    void ReattachRetained();
    [[nodiscard]] bool HasRetainedLights() const noexcept
    {
        return sun != nullptr || !v_static.empty() || !v_hemi.empty();
    }

    light* Create();
    void Update();

    CLight_DB();
    ~CLight_DB();
};
} // namespace xray::render::RENDER_NAMESPACE
