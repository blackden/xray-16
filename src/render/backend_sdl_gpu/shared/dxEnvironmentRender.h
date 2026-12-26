#pragma once

#include "Include/xrRender/EnvironmentRender.h"
#include "render/RenderEnvironment.hpp"

namespace xray::render::RENDER_NAMESPACE
{
class dxEnvironmentRender;

class dxEnvDescriptorRender : public IEnvDescriptorRender
{
    friend class dxEnvironmentRender;

public:
    void OnDeviceCreate(const EnvDescriptorData& owner) override;
    virtual void OnDeviceDestroy();

    virtual void Copy(IEnvDescriptorRender& _in);

private:
    ref_texture sky_texture;
    ref_texture sky_texture_env;
    ref_texture clouds_texture;
};

class dxEnvironmentRender : public IEnvironmentRender
{
public:
    dxEnvironmentRender();
    virtual void Copy(IEnvironmentRender& _in);

    void RenderSky(IEnvironmentSource& env) override;
    void RenderClouds(IEnvironmentSource& env) override;
    virtual void OnDeviceCreate();
    virtual void OnDeviceDestroy();
    virtual void Clear();
    void lerp(IEnvDescriptorRender* inA, IEnvDescriptorRender* inB) override;
    virtual particles_systems::library_interface const& particles_systems_library();

private:
    STextureList sky_r_textures;
    STextureList clouds_r_textures;

    ref_shader sh_2sky;
    ref_geom sh_2geom;

    ref_shader clouds_sh;
    ref_geom clouds_geom;

    u32 tsky0_tstage{};
    u32 tsky1_tstage{};
    u32 tclouds0_tstage{};
    u32 tclouds1_tstage{};

    ref_texture tsky0, tsky1;
    ref_texture t_envmap_0, t_envmap_1;

    ref_texture tonemap;
    u32 tonemap_tstage_2sky{u32(-1)};
    u32 tonemap_tstage_clouds{u32(-1)};
};
} // namespace xray::render::RENDER_NAMESPACE
