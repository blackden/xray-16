# Module: render (Layer L2)

## Purpose
Graphics seam of the engine (ADR-0003): API-independent orchestration
(`IRenderFrontend`) over one `IRenderBackend` per graphics API, plus the
particle simulation (PAPI). Lives in `src/render/` since M3.3 #35, which
replaced `src/Layers/xrRender/`, `src/Layers/xrRenderGL/`,
`src/Layers/xrRenderPC_GL/`, `src/Layers/xrRender_R2/`, `src/Include/xrRender/`
and `src/xrParticles/`. Everything except `backend_opengl` builds and runs
headless.

## Targets
| target             | dir                       | type   | depends on |
|--------------------|---------------------------|--------|------------|
| `xrParticles`      | `src/render/particles/`   | STATIC | L0: `xrCore`, `xrVfs`, `xrMiscMath` |
| `xrRenderFrontend` | `src/render/frontend/`    | STATIC | L0 + `xrParticles` |
| `xrRenderNull`     | `src/render/backend_null/`| STATIC | `xrRenderFrontend` |
| `xrRender_GL`      | `src/render/backend_opengl/` | default (`BUILD_SHARED_LIBS`) | frontend + legacy L3 (`xrEngine`, `xrAPI`, `xrScriptEngine`, `xrImGui`) — TODO(#36) |

`xrParticles`, `xrRenderFrontend` and `xrRenderNull` compile with
`-Wall -Wextra -Werror` and have no `${XRAY_SOURCE_DIR}/src` root include.

## Allowed Dependencies
- Lower layers: L0 `core`, `vfs`, `math` (`xrCore`, `xrVfs`, `xrMiscMath`).
- External libraries: none for particles/frontend/null; `backend_opengl` uses
  OpenGL 4.1 Core (glad) and the SDL3 window handed in as `void*`.
- Forbidden for particles/frontend/null: `xrEngine/*`, `xrScriptEngine/*`,
  `xrAPI`/`GEnv`, SDL/OpenGL/ImGui headers, peer L2 modules (`audio`,
  `physics`, ...). `backend_opengl` still reaches L3 until #36.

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
- `render/IRenderFrontend.hpp`: `IRenderFrontend` + `CreateRenderFrontend()` —
  binds a backend (non-owning), `TickFrame()` (replaces the `pureFrame`
  registration), scene/env frame data, console sink, shader script registrar.
- `render/RendererModule.hpp`: `RendererModule` (moved from
  `xrEngine/EngineAPI.h`) — `ObtainSupportedModes`, `CheckGameRequirements`,
  `SetupEnv`, `ClearEnv`, new `GetRenderBackend() noexcept` (pure virtual;
  GL and null modules return their backend).
- `render/RenderBackendNull.hpp`: `CreateNullRenderBackend()`,
  `GetNullRendererModule()` (`renderer_null`), `GetNullBackendStats()`.
- `render/vis_common.h`, `render/vis_object_data.h`: visibility data (moved
  from `xrEngine/`).
- `Include/xrRender/*.h`: legacy factory interfaces (`IRenderVisual`,
  `IKinematics`, `IUIShader`, `IImGuiRender`, ...) for L3/L4 until M4.1.

Frontend-internal headers shared with backends
(`frontend/include/render/frontend/`): `occRasterizer.h` (HOM software
occlusion), `R_light.h` (light records; replaces the old `Layers/xrRender/
R_light.h`), `SMAP_Allocator.h`.

## Backends
| name     | module mode     | target         | notes |
|----------|-----------------|----------------|-------|
| `opengl` | `renderer_r3`   | `xrRender_GL`  | deferred R2 path (`backend_opengl/deferred/`), legacy `IRender` via `SetupEnv` |
| `null`   | `renderer_null` | `xrRenderNull` | headless: no GL/SDL/shaders; resources are in-memory records, frames counted, ImGui is a no-op |

`sdl_gpu` is planned for M3.4.

## Engine Wiring (L3, `src/xrEngine/`)
1. `CEngine::Initialize()` creates the frontend (`CreateRenderFrontend()`),
   owns it (`m_renderFrontend`) and publishes it as
   `EngineContext::render_frontend`.
2. `CEngineAPI::SelectRenderer()`, after `SetupEnv()`, binds
   `selectedRenderer->GetRenderBackend()` into it.
3. `CEngine::OnFrame()` (`Device.seqFrame`, `REG_PRIORITY_HIGH + 1000`) calls
   `TickFrame()` first, then `Event.OnFrame()`. This is the slot of the old
   renderer `pureFrame` (`REG_PRIORITY_HIGH + 0x12345678`; nothing registers
   between). GL path: `RenderBackendGL::OnFrame()` → `CRender::OnFrame()` →
   `Models->DeleteQueue()`.
4. `CEngineAPI::Destroy()` unbinds the backend; `CEngine::Destroy()` clears
   the context and releases the frontend.

## Invariants & Ownership
- Handles: `RenderHandle` 0 (`INVALID_RENDER_HANDLE`) is never valid; one
  handle space for buffers, textures and render targets; stale or unknown
  handles are rejected (`UpdateBuffer` → `false`, `Destroy*` → no-op).
- Lifecycle: `Create` fails on zero size or when already created; `Destroy`
  releases every live resource and allows a new `Create`; `BeginFrame` fails
  without a device or inside an open frame; `Present` inside a frame is
  ignored.
- `IRenderFrontend::TickFrame()` is called by L3 once per frame and forwards
  `OnFrame()` only while the bound backend `IsCreated()`. For `opengl`,
  `IsCreated()` mirrors the legacy `CRender::create()`/`destroy()` window
  (`IsRendererCreated()`), whichever path created the device.
- Ownership: the frontend does not own the backend, console sink or script
  registrar; `GetNullRendererModule()` is a process-wide singleton that owns
  its backend. The renderer modules' backends live as long as the module.
- `IRender_Light` / `IRender_Glow` destructors are defined by L3 (they return
  the object to the active renderer); L2 only declares them.
- Threading: frontend/null backend are single-threaded (main thread);
  `PAPI::ParticleManager()` guards its effect and action-list tables with a
  lock.

## Status (M3.3 #35)
- Done: split into `src/render/`, `xrRender_R2` and the old `R_light.h`
  removed, `xrParticles` moved and made L0-only, contracts above, null
  backend.
- Done: L3 owns and ticks `IRenderFrontend` (see Engine Wiring).
- Not yet: device create/frame/present still go through legacy `IRender`
  (`GEnv.Render`), not `IRenderBackend` (#36/#39); `xrRender_GL` still links `xrEngine`/`xrAPI`/`xrScriptEngine` (#36);
  `xrEngine` exports `src/render/include` as `PUBLIC` (drop in #39).

## Verification
- Unit tests: `ctest -L render` (`render_null`, label `l2`; aggregate target
  `l2_tests`) — frontend frame data and tick forwarding, `renderer_null`
  module, null backend device/frame/resource lifecycle, ImGui no-op,
  `xrParticles` link + effect/action-list create/destroy.
- Build: `xr-dev build linux-headless-debug --target l2_tests --jobs 2`.
- Layering: `xr-dev graph render` (no root `src/`, no forbidden includes for
  `xrParticles`, `xrRenderFrontend`, `xrRenderNull`).
- Live oracle: golden scenes on air13 via `xr-dev verify` (GL backend only).
