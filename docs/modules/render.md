# Module: render (Layer L2)

## Purpose
Graphics seam of the engine (ADR-0003): API-independent orchestration
(`IRenderFrontend`) over one `IRenderBackend` per graphics API, plus the
particle simulation (PAPI). Lives in `src/render/` since M3.3 #35 (replaced
`src/Layers/xrRender*/`, `src/Include/xrRender/`, `src/xrParticles/`).
Everything except `backend_opengl` builds and runs headless.

## Targets
| target             | dir                       | type   | depends on |
|--------------------|---------------------------|--------|------------|
| `xrParticles`      | `src/render/particles/`   | STATIC | L0: `xrCore`, `xrVfs`, `xrMiscMath` |
| `xrRenderFrontend` | `src/render/frontend/`    | STATIC | L0 + `xrParticles` |
| `xrRenderNull`     | `src/render/backend_null/`| STATIC | `xrRenderFrontend` + L0 (`xrVfs`, `xrCDB`, `xrMaterialSystem`) |
| `xrRender_GL`      | `src/render/backend_opengl/` | default (`BUILD_SHARED_LIBS`) | frontend + L0 (`xrCore`, `xrCDB`, `xrVfs`, `xrMaterialSystem`) + L1 `xrPlatform` + `xrLuabind`, `xrImGui`, SDL3 |

All four targets compile as C++20 with `-Wall -Wextra -Werror` and have no
`${XRAY_SOURCE_DIR}/src` root include (since M3.4 #36 for `xrRender_GL`).

## Allowed Dependencies
- Lower layers: L0 `core`, `vfs`, `math`, `cdb`, `materials`; L1 `platform`
  (only `xrRender_GL`: pure window rules from `platform/DisplayMath.hpp`).
- External libraries: none for particles/frontend/null; `backend_opengl` uses
  OpenGL 4.1 Core (glad, PRIVATE), SDL3 (window/GL context), ImGui, luabind.
- Forbidden for all render targets: `xrEngine/*`, `xrScriptEngine/*`,
  `xrAPI`/`GEnv`, `Device`/`g_pGamePersistent` globals, L4 `xrGame/*`, peer L2
  modules (`audio`, `physics`, ...). `backend_opengl` reaches L3 only through
  `IRenderEngineHost` (`render/RenderEngineHost.hpp`), bound by L3 via
  `RendererModule::BindEngineHost()`; shader scripts run on an L3-owned Lua
  state passed in as `IShaderScriptRegistrar`.

## Public Contract (`src/render/include/`)
- `render/RenderTypes.hpp`: legacy contracts kept global until M4.1 —
  `IRender_Light` (+ `ref_light`), `IRender_Glow` (+ `ref_glow`),
  `IRender_ObjectSpecific`, `DeviceState`, `R__NUM_*` context budget (moved
  from `xrEngine/Engine.h`). In `xray::render`: per-frame data
  `RenderSceneView` (camera, matrices, timing), `RenderEnvFrame` (sun, fog,
  sky, rain, wind), `RenderableData`; narrow L3-implemented interfaces
  `IRenderableSource`, `IRenderVideoSource`, `IRenderConsoleSink`,
  `IShaderScriptRegistrar`.
- `render/IRenderBackend.hpp`: `IRenderBackend` — device lifecycle
  (`Create(RenderInitDesc)`, `Destroy`, `Reset`, `GetDeviceState`,
  `ValidateContextAfterWake`), frame (`BeginFrame`, `Clear`, `EndFrame`,
  `Present`, `OnFrame`), colour grading, resources by `RenderHandle`
  (`CreateBuffer`/`UpdateBuffer`/`DestroyBuffer`, `CreateTexture`,
  `CreateRenderTarget`), `CreateImGuiRender()`. `RenderBackendKind`:
  `Null`, `OpenGL`.
  - `SetColorGrading(gamma, brightness, contrast, balance)` /
    `GetColorGrading()` (`render/ColorGrading.hpp`, #214): viewport grading as
    a post-process in `combine_2*` (`shaders/gl/color_grading.h`), not the OS
    gamma ramp; `MakeColorGradingUniforms()` packs it, defaults
    `(1, 1, 1, white)` disable the pass (exact identity, UI untouched).
  - `ValidateContextAfterWake()` (`render/ContextValidation.hpp`, #168): GL
    fills a `ContextWakeProbe` (context present/current, reset status,
    framebuffer, `pFB`/default VAO alive); `IsContextUsableAfterWake()`
    decides; on `false` L3 (`device.cpp`) calls `Device.Reset()` (at most 2
    resets until a validation passes; `CHW::Reset()` re-binds the context and
    recreates a lost default VAO).
  - `OnAppActivate()` / `OnAppDeactivate()`: main window focus, forwarded by
    `CRenderDevice::OnWindowActivate`; GL restores/minimizes its window
    (`CHW`, #99/#116/#48) instead of joining `seqAppActivate`.
- `render/RenderEngineHost.hpp`: `IRenderEngineHost` — device state
  (`RenderDeviceState`), render phases, level/HUD/view entity, environment
  (`IEnvironmentSource`, `render/RenderEnvironment.hpp`), spatial DB, console
  (`render/RenderConsole.hpp`), shader scripts, video, fonts. Backend code
  reads it via `RDevice()`, `RHost()`, `REnv()` (`backend_opengl/RenderHost.h`).
- `render/IRenderFrontend.hpp`: `IRenderFrontend` + `CreateRenderFrontend()` —
  binds a backend (non-owning), `TickFrame()` (replaces the `pureFrame`
  registration), scene/env frame data, console sink, shader script registrar.
- `render/RendererModule.hpp`: `RendererModule` (moved from
  `xrEngine/EngineAPI.h`) — `ObtainSupportedModes`, `CheckGameRequirements`,
  `SetupEnv`, `ClearEnv`, `GetRenderBackend() noexcept`,
  `BindEngineHost(IRenderEngineHost*)`, `GetServices()` →
  `RendererModuleServices` (legacy `IRender`/factory/UI/debug pointers L3
  publishes to `GEnv`; the module never writes globals). All pure virtual.
- `render/RenderBackendNull.hpp`: `CreateNullRenderBackend()`,
  `GetNullRendererModule()` (`renderer_null`), `GetNullBackendStats()`.
- `render/vis_common.h`, `render/vis_object_data.h`: visibility data.
- `Include/xrRender/*.h`: legacy factory interfaces (`IRenderVisual`,
  `IKinematics`, `IUIShader`, `IImGuiRender`, ...) for L3/L4 until M4.1.

Frontend-internal (`frontend/include/render/frontend/`): `occRasterizer.h`
(HOM), `R_light.h`, `SMAP_Allocator.h`.

## Backends
| name     | module mode     | target         | notes |
|----------|-----------------|----------------|-------|
| `opengl` | `renderer_r3`   | `xrRender_GL`  | deferred R2 path (`backend_opengl/deferred/`), legacy `IRender` via `SetupEnv` |
| `null`   | `renderer_null` | `xrRenderNull` | headless: no GL/SDL/shaders; no-op `IRender`/factory + `.ogf`/`.omf` kinematics for QA |

## Engine Wiring (L3, `src/xrEngine/`)
1. `CEngine::Initialize()` creates and owns the frontend, published as
   `EngineContext::render_frontend`.
2. `CEngineAPI::SelectRenderer()`, after `SetupEnv()`, binds
   `GetRenderBackend()` into it.
3. `CEngine::OnFrame()` (`seqFrame`, `REG_PRIORITY_HIGH + 1000`, the old
   renderer `pureFrame` slot) calls `TickFrame()`, then `Event.OnFrame()`;
   GL: `CRender::OnFrame()` → `Models->DeleteQueue()`.
4. `CEngineAPI::Destroy()` unbinds the backend; `CEngine::Destroy()` releases
   the frontend.

## Invariants & Ownership
- Handles: `RenderHandle` 0 is never valid; one handle space for buffers,
  textures, render targets; stale handles are rejected.
- Lifecycle: `Create` fails on zero size or when created; `Destroy` frees
  all resources; `BeginFrame` fails without a device or inside a frame.
- `TickFrame()` forwards `OnFrame()` only while the backend `IsCreated()`
  (GL: mirrors `CRender::create()`/`destroy()`).
- Ownership: the frontend owns neither backend, console sink nor script
  registrar; module backends live as long as their module.
- `IRender_Light` / `IRender_Glow` destructors are defined by L3 (they return
  the object to the active renderer); L2 only declares them.
- Threading: frontend/null backend are single-threaded (main thread);
  `PAPI::ParticleManager()` guards its effect and action-list tables with a
  lock.

## Status
- M3.3 #35 done: split into `src/render/`, `xrRender_R2` and old `R_light.h`
  removed, `xrParticles` L0-only, null backend; L3 owns and ticks
  `IRenderFrontend`.
- M3.4 #36 (code done, live checks pending): `xrRender_GL` isolated — no
  L3/L4 or peer-L2 includes, no root `src/`, no `Device`/`GEnv` globals,
  C++20 `-Wall -Wextra -Werror`; `IRenderEngineHost` bound by
  `CEngineAPI::CreateRendererList` (`xrEngine/RenderEngineHost.{h,cpp}`).
  Apple GL 4.1 fixes: persistent `m_defaultVAO` (no `0x502`, upstream #46),
  compressed 3D textures (`water_sbumpvolume.dds`, #194) decoded on the CPU
  to RGBA8 on every platform (no compressed 3D upload left),
  `*_QUALITY` macros always defined (`SSR`, `SUN_SHAFTS`, `SSAO`, `SUN`; `0`
  = off, shaders test `== 0`, not `#ifdef`), post-process grading (#214),
  wake validation (#168). `Rain.cpp` (#36): a drop is rejected when a static
  ray from camera height + 0.1 m back up its path to the spawn point (40 m)
  hits cover; open sky past a door/awning still rains; ray-probe rain audio.
  Near sun map (#37): identity-based texel snap applied in clip space.
  Startup: host calls survive a missing `g_pGamePersistent`/`Console`
  (`r2_dof` from `user.ltx`).
- Pending for #36 DoD: air13 golden 5/5 with zero GL errors; Owner live check
  on a Mac (sliders, interior rain, lid sleep/wake).
- Not yet: device create/frame/present still go through legacy `IRender`
  (`GEnv.Render`), not `IRenderBackend` (#39); `xrEngine` exports
  `src/render/include` as `PUBLIC` (drop in #39).

## Verification
- Unit tests: `ctest -L render` (`render_null`, `render_color_grading`;
  target `l2_tests`) — frontend tick, null backend lifecycle, ImGui no-op,
  `xrParticles` link, grading uniforms/identity, wake-probe decision.
- Build: `xr-dev build linux-headless-debug --target xrRender_GL --jobs 2`.
- Layering: `xr-dev graph render` (`forbidden_includes_total: 0`, no root
  `src/`, no singleton refs).
- Live oracle: golden scenes on air13 via `xr-dev verify` (GL backend only).
