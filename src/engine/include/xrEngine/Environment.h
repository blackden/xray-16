#pragma once

#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/EnvironmentRender.h"
#include "render/RenderEnvironment.hpp" // EnvDescriptorData, EnvMixerData, IEnvironmentSource (M3.4 #36)
#include "xrCore/_vector3d.h"
#include "xrCore/_quaternion.h"
#include "xrCommon/xr_vector.h"
#include "xrCommon/xr_map.h"
#include "xrSound/Sound.h"

#include <cmath>

namespace xray::devtools
{
class DevTool;
class IWeatherDebugSource;
struct WeatherGateSnapshot;
} // namespace xray::devtools

// refs
class IRender_Visual;
class CInifile;
class CEnvironment;

// refs - effects
class CEnvironment;
class CLensFlare;
class CEffect_Rain;
class CEffect_Thunderbolt;

class CPerlinNoise1D;

struct SThunderboltDesc;
struct SThunderboltCollection;
class CLensFlareDescriptor;

#define DAY_LENGTH 86400.f

// t-defs
class CEnvModifier
{
public:
    Fvector3 position{};
    float radius{};
    float power{};

    float far_plane{};
    Fvector3 fog_color{};
    float fog_density{};
    Fvector3 ambient{};
    Fvector3 sky_color{};
    Fvector3 hemi_color{};
    Flags16 use_flags{};

    void load(IReader* fs, u32 version);
    float sum(CEnvModifier& _another, Fvector3& view);
};

class CEnvAmbient
{
public:
    struct SEffect
    {
        u32 life_time;
        ref_sound sound;
        shared_str particles;
        Fvector offset;
        float wind_gust_factor;
        float wind_blast_in_time;
        float wind_blast_out_time;
        float wind_blast_strength;
        Fvector wind_blast_direction;
    };
    using EffectVec = xr_vector<SEffect*>;

    struct SSndChannel
    {
        shared_str m_load_section;
        Fvector2 m_sound_dist;
        Ivector4 m_sound_period;

        void load(const CInifile& config, pcstr sect, pcstr sectionToReadFrom = nullptr);

        [[nodiscard]]
        ref_sound& get_rnd_sound()
        {
            return m_sounds[Random.randI(m_sounds.size())];
        }

        [[nodiscard]]
        u32 get_rnd_sound_time() const
        {
            return (m_sound_period.z < m_sound_period.w) ? Random.randI(m_sound_period.z, m_sound_period.w) : 0;
        }

        [[nodiscard]]
        u32 get_rnd_sound_first_time() const
        {
            return (m_sound_period.x < m_sound_period.y) ? Random.randI(m_sound_period.x, m_sound_period.y) : 0;
        }

        [[nodiscard]]
        float get_rnd_sound_dist() const
        {
            return (m_sound_dist.x < m_sound_dist.y) ? Random.randF(m_sound_dist.x, m_sound_dist.y) : 0;
        }

        [[nodiscard]]
        auto& sounds()
        {
            return m_sounds;
        }

    protected:
        xr_vector<ref_sound> m_sounds;
    };
    using SSndChannelVec = xr_vector<SSndChannel*>;

protected:
    shared_str m_load_section;

    EffectVec m_effects;
    Ivector2 m_effect_period;

    SSndChannelVec m_sound_channels;
    shared_str m_ambients_config_filename;

public:
    const shared_str& name() { return m_load_section; }
    const shared_str& get_ambients_config_filename() { return m_ambients_config_filename; }
    virtual void load(const CInifile& ambients_config, const CInifile& sound_channels_config,
                      const CInifile& effects_config, const shared_str& section);
    SEffect* get_rnd_effect() { return effects().empty() ? 0 : effects()[Random.randI(effects().size())]; }
    u32 get_rnd_effect_time() { return Random.randI(m_effect_period.x, m_effect_period.y); }
    virtual SEffect* create_effect(const CInifile& config, pcstr id);
    virtual SSndChannel* create_sound_channel(const CInifile& config, pcstr id, pcstr sectionToReadFrom = nullptr);
    virtual ~CEnvAmbient();
    void destroy();
    virtual EffectVec& effects() { return m_effects; }
    virtual SSndChannelVec& get_snd_channels() { return m_sound_channels; }
};

// Render-visible fields live in xray::render::EnvDescriptorData (L2 render contract, M3.4 #36).
class CEnvDescriptor : public xray::render::EnvDescriptorData
{
public:
    bool dont_save{}; // oh

    float exec_time{};
    float exec_time_loaded{};

    FactoryPtr<IEnvDescriptorRender> m_pDescriptor;

    CLensFlareDescriptor* lens_flare{};
    SThunderboltCollection* thunderbolt{};

    CEnvAmbient* env_ambient{};

    CEnvDescriptor(const shared_str& identifier) : m_identifier(identifier) {}

    void load(CEnvironment& environment, const CInifile& config, pcstr section = nullptr);
    void save(CInifile& config, pcstr section = nullptr) const;
    void copy(const CEnvDescriptor& src)
    {
        float tm0 = exec_time;
        float tm1 = exec_time_loaded;
        *this = src;
        exec_time = tm0;
        exec_time_loaded = tm1;
    }

    void ed_show_params(const CEnvironment& env); // ImGui editor

    void on_device_create();
    void on_device_destroy();

    shared_str m_identifier;
};

// weight, modif_power, fog_near, fog_far, env_color: xray::render::EnvMixerData (M3.4 #36).
class CEnvDescriptorMixer : public CEnvDescriptor, public xray::render::EnvMixerData
{
public:
    bool soc_style;

public:
    CEnvDescriptorMixer();

    virtual void lerp(CEnvironment& parent, CEnvDescriptor& A, CEnvDescriptor& B, float f, CEnvModifier& M,
                      float m_power);

    static std::pair<Fvector3, float> calculate_dynamic_sun_dir(float fGameTime, float azimuth);

    void ed_show_params(const CEnvironment& env); // ImGui editor
};

// Owns the "Weather Editor" dev tool (registered with Device.editor() on construction) and feeds
// the "Weather Gate" panel (M3.6 #38). Both through a private adapter (Environment_editor.cpp):
// this header is read by the render backend, which must not see `devtools/` headers.
class CEnvironment : public xray::render::IEnvironmentSource
{
    struct str_pred
    {
        bool operator()(const shared_str& x, const shared_str& y) const { return xr_strcmp(x, y) < 0; }
    };

public:
    struct EnvVec : xr_vector<CEnvDescriptor*>
    {
        bool soc_style{};
    };
    using EnvsMap = xr_map<shared_str, EnvVec, str_pred>;
    using EnvAmbVec = xr_vector<CEnvAmbient*>;

private:
    // clouds
    xr_vector<Fvector> CloudsVerts_;
    xr_vector<u16> CloudsIndices_;

    float NormalizeTime(float tm);
    float TimeDiff(float prev, float cur);
    float TimeWeight(float val, float min_t, float max_t);
    void SelectEnvs(EnvVec* envs, CEnvDescriptor*& e0, CEnvDescriptor*& e1, float tm);
    void SelectEnv(EnvVec* envs, CEnvDescriptor*& e, float tm);

public:
    static bool float_less_nan_safe(float a, float b) noexcept
    {
        if (std::isnan(a))
            return !std::isnan(b);
        if (std::isnan(b))
            return false;
        return a < b;
    }
    static bool sort_env_pred(const CEnvDescriptor* x, const CEnvDescriptor* y)
    {
        return float_less_nan_safe(x->exec_time, y->exec_time);
    }
    static bool sort_env_etl_pred(const CEnvDescriptor* x, const CEnvDescriptor* y)
    {
        return float_less_nan_safe(x->exec_time_loaded, y->exec_time_loaded);
    }

protected:
    CPerlinNoise1D* PerlinNoise1D;

    float fGameTime{};

public:
    FactoryPtr<IEnvironmentRender> m_pRender;

    float wind_strength_factor{};
    float wind_gust_factor{};

    // wind blast params
    float wind_blast_strength{};
    Fvector wind_blast_direction{};
    Fquaternion wind_blast_start_time{};
    Fquaternion wind_blast_stop_time{};
    float wind_blast_strength_start_value{};
    float wind_blast_strength_stop_value{};
    Fquaternion wind_blast_current{};

    // Environments
    CEnvDescriptorMixer CurrentEnv;
    CEnvDescriptor* Current[2]{};

    bool bWFX{};
    float wfx_time{};
    CEnvDescriptor* WFX_end_desc[2]{};

    EnvVec* CurrentWeather{};
    shared_str CurrentWeatherName;
    shared_str CurrentCycleName;

    EnvsMap WeatherCycles;
    EnvsMap WeatherFXs;
    xr_vector<CEnvModifier> Modifiers;
    EnvAmbVec Ambients;

    CEffect_Rain* eff_Rain{};
    CLensFlare* eff_LensFlare{};
    CEffect_Thunderbolt* eff_Thunderbolt{};

    float fTimeFactor{};

    void SelectEnvs(float gt);

    void UpdateAmbient();
    virtual CEnvAmbient* AppendEnvAmb(const shared_str& sect, CInifile const* pIni = nullptr);

    void Invalidate();

public:
    CEnvironment();

    virtual ~CEnvironment();

    virtual void load();
    virtual void unload();
    void save() const;

    void mods_load();
    void mods_unload();

    void OnFrame();
    void on_tool_frame(); // "Weather Editor" window (Environment_editor.cpp)
    void lerp();

    void RenderSky() override;
    void RenderClouds() override;
    void RenderFlares() override;
    void RenderLast() override;

    // xray::render::IEnvironmentSource (what render backends read, M3.4 #36)
    [[nodiscard]] const xray::render::EnvDescriptorData& CurrentDesc() const override { return CurrentEnv; }
    [[nodiscard]] const xray::render::EnvMixerData& CurrentMix() const override { return CurrentEnv; }
    [[nodiscard]] float WindStrengthFactor() const override { return wind_strength_factor; }
    [[nodiscard]] const xr_vector<Fvector>& CloudsVerts() const override { return CloudsVerts_; }
    [[nodiscard]] const xr_vector<u16>& CloudsIndices() const override { return CloudsIndices_; }
    void RenderSunFlare() override;

    bool SetWeatherFX(shared_str name);
    bool StartWeatherFXFromTime(shared_str name, float time);
    bool IsWFXPlaying() { return bWFX; }
    void StopWFX();

    void SetWeather(shared_str name, bool forced = false);
    shared_str GetWeather() { return CurrentWeatherName; }
    void ChangeGameTime(float game_time);
    void SetGameTime(float game_time, float time_factor);

    void OnDeviceCreate();
    void OnDeviceDestroy();

    float GetGameTime() { return fGameTime; }
    void GetGameTime(u32& hours, u32& minutes, u32& seconds) const { SplitTime(fGameTime, hours, minutes, seconds); }

    void SplitTime(float time, u32& hours, u32& minutes, u32& seconds) const;

    // editor-related
    void ED_Reload();

    // "Weather Gate" data (Environment_editor.cpp); false: no level / rain effect.
    bool GetWeatherGateSnapshot(xray::devtools::WeatherGateSnapshot& out) const;
    void ResetWeatherGateCounters();
    [[nodiscard]] xray::devtools::IWeatherDebugSource& GetWeatherDebugSource() const;

    CInifile* m_ambients_config{};
    CInifile* m_sound_channels_config{};
    CInifile* m_effects_config{};

protected:
    virtual CEnvDescriptor* create_descriptor(shared_str const& identifier, CInifile const* config,
                                              pcstr section = nullptr);
    virtual void load_weathers();
    virtual void load_weather_effects();

    void load_level_specific_ambients();

    void save_weathers(CInifile* environment_config = nullptr) const;
    void save_weather_effects(CInifile* environment_config = nullptr) const;

private:
    class EditorTool;            // DevTool + IWeatherDebugSource adapter (Environment_editor.cpp)
    EditorTool* m_editor_tool{}; // owned: Create/DestroyEditorTool (complete type lives there)
    void CreateEditorTool();
    void DestroyEditorTool();
};

extern Flags32 psEnvFlags;
extern float psVisDistance;
