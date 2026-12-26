#pragma once

// L2 `render` (M3.4 #36): what a render backend needs from the L3 engine, injected by L3 through
// RendererModule::BindEngineHost() instead of being read from the `Device`, `g_pGameLevel`,
// `g_pGamePersistent`, `Console` and `GEnv` singletons. Implemented by L3 (xrEngine/RenderEngineHost.cpp).
//
// RenderDeviceState holds live references to the L3 device fields: the backend reads and writes
// them in place (HUD mode, SetNearer, the second viewport and L3 all change the camera matrices
// within a frame), so there is no per-frame copy to go stale.

#include "xrCore/xrCore.h"
#include "Include/xrRender/DeviceFlags.h"

class CObjectSpace;        // L0 `cdb` (cdb/xr_area.h)
class ISpatial_DB;         // L0 `cdb` (cdb/ISpatial.h)
class IGameObject;         // L3, opaque here (ray-query ignore object)
class IRenderable;         // Include/xrRender/IRenderable.h
class ISpatial;            // L0 `cdb` (cdb/ISpatial.h)
class ShadersExternalData; // Include/xrRender/ShadersExternalData.h
class IGameFont;           // Include/xrRender/IGameFont.hpp

namespace xray::render
{
class IEnvironmentSource;     // render/RenderEnvironment.hpp
class IRenderConsoleCommand;  // render/RenderConsole.hpp
class IShaderScriptRegistrar; // render/RenderTypes.hpp
class IRenderVideoSource;     // render/RenderTypes.hpp

struct RenderDeviceState
{
    // Render target size in physical pixels
    u32& dwWidth;
    u32& dwHeight;

    // Frame flow and timing
    u32& dwFrame;
    u32& dwTimeGlobal;
    u32& dwTimeContinual;
    float& fTimeDelta;
    float& fTimeGlobal;
    bool& b_is_Ready;

    // Camera and projection
    Fvector& vCameraPosition;
    Fvector& vCameraDirection;
    Fvector& vCameraTop;
    Fvector& vCameraRight;
    Fvector& vCameraPositionSaved;
    Fvector& vCameraDirectionSaved;
    Fmatrix& mView;
    Fmatrix& mInvView;
    Fmatrix& mProject;
    Fmatrix& mFullTransform;
    Fmatrix& mInvFullTransform;
    float& fFOV;
    float& fASPECT;

    // Engine settings the backend honours (console variables owned by L3)
    Flags32& device_flags;         // psDeviceFlags (rs* bits, Include/xrRender/DeviceFlags.h)
    const DeviceMode& device_mode; // psDeviceMode
    int& texture_lod;              // psTextureLOD
    float& vis_distance;           // psVisDistance
    Flags32& hud_flags;            // psHUD_Flags (HUD_* bits, Include/xrRender/DeviceFlags.h)
    bool& is_rendering;            // g_bRendering: inside the frame's render section
};

// A render-phase hook (the old `Device.seqRender` registration of HOM, sectors and debug draw).
class XR_NOVTABLE IRenderPhaseCallback
{
public:
    virtual ~IRenderPhaseCallback() = default;
    virtual void OnRenderPhase() = 0;
};

// The level HUD as the scene graph drives it (implemented by L3 `CCustomHUD`).
class XR_NOVTABLE IRenderHud
{
public:
    virtual ~IRenderHud() = default;
    virtual void Render_First(u32 context_id) = 0;
    virtual void Render_Last(u32 context_id) = 0;
    virtual void RenderActiveItemUI() = 0;
    virtual bool RenderActiveItemUIQuery() = 0;
};

class XR_NOVTABLE IRenderEngineHost
{
public:
    virtual ~IRenderEngineHost() = default;

    // Device
    [[nodiscard]] virtual RenderDeviceState& State() = 0;
    virtual void SetNearer(bool enabled) = 0;
    virtual bool RenderBegin() = 0;
    virtual void RenderEnd() = 0;
    [[nodiscard]] virtual float GetRenderTotalMs() const = 0;
    // Lower priority runs later; same scale as the L3 registrators (REG_PRIORITY_*).
    virtual void AddRenderPhaseCallback(IRenderPhaseCallback* callback, int priority) = 0;
    virtual void RemoveRenderPhaseCallback(IRenderPhaseCallback* callback) = 0;
    [[nodiscard]] virtual bool IsDebugMode() const = 0;          // `bDebug` (always false outside DEBUG)
    [[nodiscard]] virtual bool IsMtJobSystemEnabled() const = 0; // `mt_job_system` cvar

    // Level (all null / empty while no level is loaded)
    [[nodiscard]] virtual bool IsLevelLoaded() const = 0;
    [[nodiscard]] virtual CObjectSpace& ObjectSpace() = 0; // only while IsLevelLoaded()
    [[nodiscard]] virtual IRenderHud* HUD() = 0;
    // The camera owner: its scene-graph and spatial faces (both null without a view entity)
    [[nodiscard]] virtual IRenderable* ViewEntityRenderable() = 0;
    [[nodiscard]] virtual ISpatial* ViewEntitySpatial() = 0;
    // Same object as a ray-query ignore handle (`dynamic_cast` done by L3); null if not an object
    [[nodiscard]] virtual IGameObject* AsGameObject(IRenderable* renderable) = 0;
    [[nodiscard]] virtual shared_str LevelName() const = 0;

    // Game session (`g_pGamePersistent`)
    [[nodiscard]] virtual IEnvironmentSource& Environment() = 0;
    [[nodiscard]] virtual ISpatial_DB& SpatialSpace() = 0;
    [[nodiscard]] virtual ShadersExternalData& ShaderConstants() = 0;
    [[nodiscard]] virtual pcstr GameTypeName() const = 0; // m_game_params.m_game_type
    virtual void LoadBegin() = 0;
    virtual void LoadTitle(pcstr string_table_id) = 0;
    virtual void LoadEnd() = 0;
    virtual void OnSectorChanged(int sector_id) = 0;
    // Post-process UI (main menu drawn over the scene)
    [[nodiscard]] virtual bool MainMenuCanSkipScene() const = 0;
    [[nodiscard]] virtual bool MainMenuActiveOrLevelNotExist() const = 0;
    [[nodiscard]] virtual bool OnRenderPPUI_query() = 0;
    virtual void OnRenderPPUI_main() = 0;
    virtual void OnRenderPPUI_PP() = 0;
    virtual void GetCurrentDof(Fvector3& dof) = 0;
    virtual void SetBaseDof(const Fvector3& dof) = 0;

    // Console
    virtual void ExecuteConsole(pcstr command) = 0;
    virtual void AddConsoleCommand(IRenderConsoleCommand* command) = 0;
    virtual void RemoveConsoleCommand(IRenderConsoleCommand* command) = 0;

    // Services
    [[nodiscard]] virtual IShaderScriptRegistrar& ShaderScripts() = 0;
    // Theora (.ogm) video texture decoder; release with DestroyVideoSource().
    [[nodiscard]] virtual IRenderVideoSource* CreateVideoSource() = 0;
    virtual void DestroyVideoSource(IRenderVideoSource*& source) = 0;
    // Engine font of a `[section]` in the font config (debug text); release with DestroyGameFont().
    [[nodiscard]] virtual IGameFont* CreateGameFont(pcstr section) = 0;
    virtual void DestroyGameFont(IGameFont*& font) = 0;
};
} // namespace xray::render
