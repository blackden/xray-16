#pragma once

// L2 `render` (M3.4 #36): the weather/environment state a render backend reads, owned by L3.
//
// L3 `CEnvDescriptor` derives from EnvDescriptorData and `CEnvDescriptorMixer` adds EnvMixerData,
// so the fields stay where L3/L4 (and the weather editor) already write them; the backend reads
// them through IEnvironmentSource (implemented by L3 `CEnvironment`) and never sees the L3 types.

#include "xrCore/xrCore.h"
#include "xrCore/_vector3d.h"
#include "xrCore/_vector4.h"

namespace xray::render
{
// One weather key frame (the render-visible part of `CEnvDescriptor`).
struct EnvDescriptorData
{
    shared_str sky_texture_name;
    shared_str sky_texture_env_name;
    shared_str clouds_texture_name;

    Fvector4 clouds_color{1.0f, 1.0f, 1.0f, 1.0f};
    float clouds_rotation{};
    Fvector3 sky_color{1.0f, 1.0f, 1.0f};
    float sky_rotation{};

    float far_plane{400.0f};

    Fvector3 fog_color{1.0f, 1.0f, 1.0f};
    float fog_density{};
    float fog_distance{400.0f};

    float rain_density{};
    Fvector3 rain_color{};

    float bolt_period{};
    float bolt_duration{};

    float wind_velocity{};
    float wind_direction{};

    Fvector3 ambient{};
    Fvector4 hemi_color{1.0f, 1.0f, 1.0f, 1.0f}; // w = R2 correction
    Fvector3 sun_color{1.0f, 1.0f, 1.0f};
    Fvector3 sun_dir{0.0f, -1.0f, 0.0f};
    float sun_azimuth{}; // for dynamic sun dir
    bool use_dynamic_sun_dir{true};

    float m_fSunShaftsIntensity{};
    float m_fWaterIntensity{1.0f};

    // SkyLoader: trees wave
    float m_fTreeAmplitude{0.005f};
    float m_fTreeSpeed{1.00f};
    float m_fTreeRotation{10.0f};
    Fvector3 m_fTreeWave{0.1f, 0.01f, 0.11f};
};

// What the blend of two key frames adds (the render-visible part of `CEnvDescriptorMixer`).
struct EnvMixerData
{
    float weight{};
    float modif_power{};
    float fog_near{};
    float fog_far{};
    Fvector4 env_color{};
};

// The current environment as the backend sees it (implemented by L3 `CEnvironment`).
class XR_NOVTABLE IEnvironmentSource
{
public:
    virtual ~IEnvironmentSource() = default;

    // Blended frame (`CEnvironment::CurrentEnv`)
    [[nodiscard]] virtual const EnvDescriptorData& CurrentDesc() const = 0;
    [[nodiscard]] virtual const EnvMixerData& CurrentMix() const = 0;
    [[nodiscard]] virtual float WindStrengthFactor() const = 0;

    // Cloud dome mesh, built by L3 on load
    [[nodiscard]] virtual const xr_vector<Fvector>& CloudsVerts() const = 0;
    [[nodiscard]] virtual const xr_vector<u16>& CloudsIndices() const = 0;

    // Render passes owned by L3 effects; each ends up back in this backend's render objects.
    virtual void RenderSky() = 0;
    virtual void RenderClouds() = 0;
    virtual void RenderFlares() = 0;   // lens flares
    virtual void RenderLast() = 0;     // rain and thunderbolts
    virtual void RenderSunFlare() = 0; // the sun disc of the lens flare, inside the sky pass
};
} // namespace xray::render
