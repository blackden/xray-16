#pragma once

// L2 `render` (M3.3 #35, ADR-0003): shared render types and the narrow interfaces L3 implements
// so the render frontend never includes `xrEngine/*` or `xrScriptEngine/*`.
//
// Legacy contracts (`IRender_Light`, `IRender_Glow`, `IRender_ObjectSpecific`, `DeviceState`,
// `R__NUM_*`) stay in the global namespace: L3/L4 code uses them unqualified until M4.1.
// New contracts live in `xray::render`.

#include "xrCore/xrCore.h"
#include "xrCore/xr_resource.h"

#include <cstdint>

// Render context budget (was xrEngine/Engine.h).
#define R__NUM_SUN_CASCADES (3u) // csm/s.ligts
#define R__NUM_AUX_CONTEXTS (1u) // rain/s.lights
#define R__NUM_PARALLEL_CONTEXTS (R__NUM_SUN_CASCADES + R__NUM_AUX_CONTEXTS)
#define R__NUM_CONTEXTS (R__NUM_PARALLEL_CONTEXTS + 1 /* imm */)

struct lua_State;
class IRenderVisual;

enum class DeviceState
{
    Normal = 0,
    Lost,
    NeedReset
};

//////////////////////////////////////////////////////////////////////////
// definition (Dynamic Light)
class IRender_Light : public xr_resource
{
public:
    enum LT
    {
        DIRECT = 0,
        POINT = 1,
        SPOT = 2,
        OMNIPART = 3,
        REFLECTED = 4,
    };

public:
    virtual void set_type(LT type) = 0;
    virtual void set_active(bool) = 0;
    virtual bool get_active() = 0;
    virtual void set_shadow(bool) = 0;
    virtual void set_volumetric(bool) = 0;
    virtual void set_volumetric_quality(float) = 0;
    virtual void set_volumetric_intensity(float) = 0;
    virtual void set_volumetric_distance(float) = 0;
    virtual void set_indirect(bool) {};
    virtual void set_position(const Fvector& P) = 0;
    virtual void set_rotation(const Fvector& D, const Fvector& R) = 0;
    virtual void set_cone(float angle) = 0;
    virtual void set_range(float R) = 0;
    virtual void set_virtual_size(float R) = 0;
    virtual void set_texture(pcstr name) = 0;
    virtual void set_color(const Fcolor& C) = 0;
    virtual void set_color(float r, float g, float b) = 0;
    virtual void set_hud_mode(bool b) = 0;
    virtual bool get_hud_mode() = 0;
    virtual ~IRender_Light(); // defined by L3 (returns the light to the active renderer)
};
struct resptrcode_light : public resptr_base<IRender_Light>
{
    void destroy() { _set(NULL); }
};
typedef resptr_core<IRender_Light, resptrcode_light> ref_light;

//////////////////////////////////////////////////////////////////////////
// definition (Dynamic Glow)
class IRender_Glow : public xr_resource
{
public:
    virtual void set_active(bool) = 0;
    virtual bool get_active() = 0;
    virtual void set_position(const Fvector& P) = 0;
    virtual void set_direction(const Fvector& P) = 0;
    virtual void set_radius(float R) = 0;
    virtual void set_texture(pcstr name) = 0;
    virtual void set_color(const Fcolor& C) = 0;
    virtual void set_color(float r, float g, float b) = 0;
    virtual ~IRender_Glow(); // defined by L3 (returns the glow to the active renderer)
};
struct resptrcode_glow : public resptr_base<IRender_Glow>
{
    void destroy() { _set(NULL); }
};
typedef resptr_core<IRender_Glow, resptrcode_glow> ref_glow;

//////////////////////////////////////////////////////////////////////////
// definition (Per-object render-specific data)
class IRender_ObjectSpecific
{
public:
    enum mode
    {
        TRACE_LIGHTS = (1 << 0),
        TRACE_SUN = (1 << 1),
        TRACE_HEMI = (1 << 2),
        TRACE_ALL = (TRACE_LIGHTS | TRACE_SUN | TRACE_HEMI),
    };

public:
    virtual void force_mode(u32 mode) = 0;
    virtual float get_luminocity() = 0;
    virtual float get_luminocity_hemi() = 0;
    virtual float* get_luminocity_hemi_cube() = 0;

    virtual ~IRender_ObjectSpecific() {};
};

namespace xray::render
{
using ::DeviceState;

struct RenderLoadStats
{
    double shader_cache_read_ms{0.0};   // .xsgc disk cache hit reads
    double shader_compile_ms{0.0};      // GLSL->SPIR-V/MSL compile + .xsgc write (misses)
    double deferred_upload_cpu_ms{0.0}; // Parallel CPU VFS read + LZO/lzokay + DDS/GLI parse/convert
    double deferred_upload_gpu_ms{0.0}; // Main-thread SDL_CreateGPUTexture + batched CopyPass + fence
    u32 shader_cache_hits{0};
    u32 shader_cache_misses{0};
    u32 textures_uploaded{0};
};

// Camera and timing for one frame, written by L3 (replaces reads of `Device.*` camera state).
struct RenderSceneView
{
    Fvector camera_position{};
    Fvector camera_direction{0.f, 0.f, 1.f};
    Fvector camera_top{0.f, 1.f, 0.f};
    Fvector camera_right{1.f, 0.f, 0.f};
    Fmatrix view{};
    Fmatrix projection{};
    Fmatrix full_transform{};
    float fov_deg{90.f};
    float aspect{1.f};
    float near_plane{0.2f};
    float far_plane{100.f};
    uint32_t frame{};
    float time_delta{};
    float time_global{};
};

// Environment state for one frame, written by L3 from `CEnvironment` (replaces
// `g_pGamePersistent->Environment()` reads).
struct RenderEnvFrame
{
    Fvector sun_direction{0.f, -1.f, 0.f};
    Fvector sun_color{};
    Fvector hemi_color{};
    Fvector ambient{};
    Fvector fog_color{};
    Fvector sky_color{};
    float fog_near{};
    float fog_far{};
    float fog_density{};
    float far_plane{};
    float rain_density{};
    float wind_velocity{};
    float wind_direction{};
    float sky_rotation{};
    bool main_menu_active{}; // `MainMenuActiveOrLevelNotExist()`
};

// What the scene graph needs from one renderable (replaces `IRenderable` / `xr_object` includes).
struct RenderableData
{
    const Fmatrix* xform{};
    IRenderVisual* visual{};
    bool hud{};
    bool shadow_caster{true};
    bool shadow_receiver{true};
};

class XR_NOVTABLE IRenderableSource
{
public:
    virtual ~IRenderableSource() = default;
    virtual bool GetRenderableData(RenderableData& out) const = 0;
    virtual void OnRender(uint32_t context_id) = 0;
    virtual IRender_ObjectSpecific* GetObjectSpecific() = 0;
};

// Video texture decoder (L3 `CTheoraSurface`), created through IRenderEngineHost::CreateVideoSource()
// (replaces `xrTheora_Surface.h` in the texture code).
class XR_NOVTABLE IRenderVideoSource
{
public:
    virtual ~IRenderVideoSource() = default;
    virtual bool Load(const char* file_name) = 0;
    virtual bool Valid() = 0;
    // Real size: the decoded frame; otherwise the size of the texture to allocate.
    virtual u32 Width(bool real_size) = 0;
    virtual u32 Height(bool real_size) = 0;
    // True when a new frame is ready for DecompressFrame().
    virtual bool Update(u32 time_ms) = 0;
    virtual void DecompressFrame(u32* dst, u32 width, int& count) = 0;
    virtual void Play(bool looped, u32 time_ms) = 0;
    virtual void Pause(bool paused) = 0;
    virtual void Stop() = 0;
    virtual bool IsPlaying() = 0;
};

// Console access for render code (replaces `XR_IOConsole.h` / `xr_ioc_cmd.h` includes).
class XR_NOVTABLE IRenderConsoleSink
{
public:
    virtual ~IRenderConsoleSink() = default;
    virtual void Execute(const char* command) = 0;
    virtual void PrintLine(const char* text) = 0;
};

// Shader script host implemented by L3 over its script engine (replaces
// `xrScriptEngine/script_engine.hpp` in the shader resource manager).
class XR_NOVTABLE IShaderScriptRegistrar
{
public:
    using Exporter = void (*)(lua_State* state);

    virtual ~IShaderScriptRegistrar() = default;
    // Create the shader script state and run `exporter` to register render bindings.
    virtual bool Initialize(Exporter exporter) = 0;
    virtual void Shutdown() = 0;
    virtual void LoadFileIntoNamespace(const char* file_name, const char* name_space) = 0;
    virtual bool HasFunction(const char* name_space, const char* function_name) = 0;
    virtual const char* GlobalNamespace() const = 0;
    virtual lua_State* GetLuaState() = 0;
};
} // namespace xray::render
