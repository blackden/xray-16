# Module: render (Layer L2)

## Purpose
Graphics seam of the engine (ADR-0003, ADR-0006): API-independent orchestration
(`IRenderFrontend`) over `IRenderBackend`, plus particle simulation (PAPI).
Lives in `src/render/` since M3.3 #35. The legacy OpenGL 4.1 backend
(`backend_opengl` / `xrRender_GL` / `res/gamedata/shaders/gl/`) was retired in
M5.A-cleanup (#123), leaving `xrRender_SDLGPU` (`renderer_sdl_gpu`, Metal/Vulkan)
as the sole hardware renderer and `xrRenderNull` (`renderer_null`) for headless
CI/tests.

## Targets
| target             | dir                          | type   | depends on |
|--------------------|------------------------------|--------|------------|
| `xrParticles`      | `src/render/particles/`      | STATIC | L0: `xrCore`, `xrVfs`, `xrMiscMath` |
| `xrRenderFrontend` | `src/render/frontend/`       | STATIC | L0 + `xrParticles` |
| `xrRenderNull`     | `src/render/backend_null/`   | STATIC | `xrRenderFrontend` + L0 (`xrVfs`, `xrCDB`, `xrMaterialSystem`) |
| `xrShaderCompiler` | `src/render/shader_compiler/`| STATIC | L0 (`xrCore`, `xrVfs`), `glslang`, `SPIRV-Cross` |
| `xrRender_SDLGPU`  | `src/render/backend_sdl_gpu/`| STATIC | frontend + L0 + L1 `xrPlatform` + `xrShaderCompiler`, `xrLuabind`, `xrImGuiSDLGPU`, SDL3 |

All targets compile as C++20 with `-Wall -Wextra -Werror` and have no
`${XRAY_SOURCE_DIR}/src` root include.

## Allowed Dependencies
- Lower layers: L0 `core`, `vfs`, `math`, `cdb`, `materials`; L1 `platform`
  (`xrRender_SDLGPU`: pure window rules from `platform/DisplayMath.hpp`).
- External libraries: none for particles/frontend/null; `backend_sdl_gpu` uses
  SDL3 (`SDL_GPU`: Metal on macOS, Vulkan on Linux), ImGui, luabind, `gli`;
  `shader_compiler` uses `glslang` and `SPIRV-Cross`.
- Forbidden for all render targets: `xrEngine/*`, `xrScriptEngine/*`,
  `xrAPI`/`GEnv`, `Device`/`g_pGamePersistent` globals, L4 `xrGame/*`, peer L2
  modules (`audio`, `physics`, ...). `backend_sdl_gpu` reaches L3 only through
  `IRenderEngineHost` (`render/RenderEngineHost.hpp`), bound by L3 via
  `RendererModule::BindEngineHost()`; shader scripts run on an L3-owned Lua
  state passed in as `IShaderScriptRegistrar`.

## Public Contract (`src/render/include/`)
- `render/RenderTypes.hpp`: legacy contracts kept global until M4.1 —
  `IRender_Light` (+ `ref_light`), `IRender_Glow` (+ `ref_glow`),
  `IRender_ObjectSpecific`, `DeviceState`, `R__NUM_*` context budget. In
  `xray::render`: `RenderSceneView`, `RenderEnvFrame`, `RenderableData`,
  `RenderLoadStats`, and narrow L3-implemented interfaces.
- `render/IRenderBackend.hpp`: `IRenderBackend` — device lifecycle
  (`Create(RenderInitDesc)`, `Destroy`, `Reset`, `GetDeviceState`,
  `ValidateContextAfterWake`), frame (`BeginFrame`, `Clear`, `EndFrame`,
  `Present`, `OnFrame`), colour grading, resources by `RenderHandle`,
  `CreateImGuiRender()`. `RenderBackendKind`: `Null`, `OpenGL`, `SdlGpu`.
  - `SetColorGrading(gamma, brightness, contrast, balance)` /
    `GetColorGrading()` (`render/ColorGrading.hpp`): viewport grading in
    `combine_2*` (`shaders/gpu/color_grading.h`); defaults `(1, 1, 1, white)`
    skip the pass (exact identity, UI untouched).
  - `OnAppActivate()` / `OnAppDeactivate()`: main window focus, forwarded by
    `CRenderDevice::OnWindowActivate`.
- `render/RenderEngineHost.hpp`: `IRenderEngineHost` — device state, render
  phases, level/HUD/view entity, environment (`IEnvironmentSource`), spatial DB,
  console, shader scripts, video, fonts. Accessed via `RDevice()`, `RHost()`,
  `REnv()` (`backend_sdl_gpu/RenderHost.h`).
- `render/IRenderFrontend.hpp`: `IRenderFrontend` + `CreateRenderFrontend()`.
- `render/RendererModule.hpp`: `RendererModule` (`ObtainSupportedModes`,
  `CheckGameRequirements`, `SetupEnv`, `ClearEnv`, `GetRenderBackend()`,
  `BindEngineHost()`, `GetServices()`).
- `render/RenderBackendNull.hpp`: `CreateNullRenderBackend()`,
  `GetNullRendererModule()` (`renderer_null`), `GetNullBackendStats()`.
- `render/RenderBackendSdlGpu.hpp`: `RENDERER_SDL_GPU_MODE` (`renderer_sdl_gpu`),
  `GetSdlGpuRendererModule()` / `render_sdlgpu::GetRendererModule()`.
- `render/shader_compiler/ShaderCompiler.hpp`: `#version 450` GLSL -> SPIR-V 1.3
  / MSL 2.4 (`flip_vert_y_spirv`/`_msl`) + `variants.ltx` + `.xsgc` disk cache
  (`CACHE_SCHEMA_VERSION = 2`) + `CompileResult::{cache_read_ns, compile_ns}`.
- `render/vis_common.h`, `render/vis_object_data.h`: visibility data.
- `Include/xrRender/*.h`: legacy factory interfaces (`IRender::GetLoadStats()`,
  `ResetLoadStats()`, `FlushPendingIO()`).

Frontend-internal (`frontend/include/render/frontend/`): `occRasterizer.h`
(HOM), `R_light.h`, `SMAP_Allocator.h`.

## Backends
| name      | module mode        | target            | notes |
|-----------|--------------------|-------------------|-------|
| `sdl_gpu` | `renderer_sdl_gpu` | `xrRender_SDLGPU` | ADR-0006 (default): Metal/Vulkan via `SDL_GPU` + `xrShaderCompiler` |
| `null`    | `renderer_null`    | `xrRenderNull`    | headless: no GPU/SDL/shaders; no-op `IRender`/factory for QA |

## Engine Wiring (L3, `src/engine/`)
1. `CEngine::Initialize()` creates and owns `EngineContext::render_frontend`.
2. `CEngineAPI::SelectRenderer()`, after `SetupEnv()`, binds `GetRenderBackend()`.
   Legacy `-r1..-r4/-rgl` CLI flags map to `renderer_sdl_gpu`; unknown `renderer`
   tokens in old `user.ltx` files fall back to the first available module.
3. `CEngine::OnFrame()` (`seqFrame`, `REG_PRIORITY_HIGH + 1000`) calls `TickFrame()`.
4. `CEngineAPI::Destroy()` unbinds the backend; `CEngine::Destroy()` releases the frontend.

## Invariants & Ownership
- Handles: `RenderHandle` 0 is never valid; stale handles are rejected.
- `rt_Generic_0_r` is snapshotted into `rt_Generic` before `Forward_rendering`
  so SSR water shaders never sample an active color attachment (#120).
- `CBackend::set_Textures` clears all untouched slots including interior gaps;
  `SanitizeSampledTexture` guards against type mismatches and active attachment
  self-feedback (#120).
- Rain shadow occlusion (`r3_R_rain.cpp`, `rain_patch_normal*.ps`):
  `ComputeRainBoundingSphereRadius()` divides by `fASPECT` (`height/width`),
  `render_rain::m_has_valid_smap` guards stationary/cvar/dry transitions and
  gates `CRenderTarget::draw_rain()`, `set_CullModeOverride(CULL_NONE)` renders
  two-sided ceilings without clobbering `cull_mode`, and shaders clip
  `[0.002, 0.998]` shadow bounds with upward-weighted `normalOffset`.
- Validation: `SdlGpuHW::CreateDevice` enables SDL_GPU debug/validation layers
  when `debug_mode` is true (`DEBUG` builds) or `XR_SDL_GPU_VALIDATION=1` in
  `Release` (logged as `validation=1`).
- Ownership: the frontend owns neither backend, console sink nor script registrar.
- Threading: frontend/null backend are single-threaded (main thread);
  `PAPI::ParticleManager()` guards its tables with a lock.
  `CParticleEffect::ParticleRenderStream` writes disjoint vertex slices with
  thread-local trig state and a camera basis snapshot
  (`IRenderEngineHost::IsMtJobSystemEnabled()` gated, `count >= 128`, grain `64`,
  no global sprite lock).
  `CKinematics::CalculateBones` uses a per-instance `std::recursive_mutex` and
  atomic `UCalc_Time` (guards `DEBUG` `BasicStats.Animation` to worker `0`).
- Load acceleration & warm retention (#173, PR-4.5A):
  `SdlGpuCommandTape::{BeginUploadBatch, EndUploadBatch}` batches uploads into
  64 MiB CopyPass chunks; `CResourceManager::DeferredUpload()` decodes in 64-tex
  waves; `CModelPool::Prefetch()` parallelizes `.ogf` reads. `IRender` hooks
  (`level_SetNextName`, `level_ClearRetainedCache`, `SetMemoryBudgetBytes`,
  `level_IsNextLevelSame`) drive `CRender::RetainedLevelState` (retaining
  `Visuals`, `nVB`/`xVB`, `nIB`/`xIB`, `nDC`/`xDC`, `SWIs`, `rmPortals`,
  `largest_sector_id`, `m_fast_geom_loaded`, `Shaders`, `HOM`, `Details`,
  `Lights`, `sectors_data`/`portals_data` across verified same-level reloads
  with fresh `Wallmarks`/`dsgraph`/dynamic texture pinning -> `upload_cpu=0`).
  Cross-level transitions release `RetainedLevelState`, unload `$level$`
  textures, and enforce `Low8GiB` (`ClearPool`) or `1536 MiB` `CModelPool` LRU.
  `D3DXRenderBase::OnDeviceDestroy` clears retained state before `Resources`.
- PSO manifest & async thumbnails (PR-4.5B): `SdlGpuPsoCache` persists
  `$app_data_root$/shader_cache/pso_manifest.bin` (`'XRPM'` v1, CRC32, max 4096)
  and warms silently (`quiet_probe`, zero `[sdl][gpu][error]`); `SM_FOR_GAMESAVE`
  offloads `.dds` encoding/atomic rename onto `TaskScheduler` (`FlushPendingIO()`).

## Status
- M3.3 #35, M3.4 #36, M5.A-1..M5.A-8, #120, and M5.A-cleanup #123 done:
  single hardware renderer (`xrRender_SDLGPU` + `#version 450`
  `res/gamedata/shaders/gpu/`), zero OpenGL/`glad`/`shaders/gl` runtime code,
  85 dead DirectX/GameSpy assets removed.
- Remaining post-1.0: direct `IRenderBackend` frame loop (#39), drop `PUBLIC`
  `src/render/include` (#39).

## Verification
- Unit tests: `ctest -L render` (`render_null`, `render_color_grading`,
  `shader_compiler_unit_test`, `shader_corpus_parity_test`,
  `sdl_gpu_offscreen_test`, `shader_ab_oracle_test`, `render_load_accel`) and
  `xr-dev check`.
- Build: `xr-dev build <preset> --target xrRender_SDLGPU --jobs 2`.
- Layering: `xr-dev graph render` (`forbidden_includes_total: 0`).
- Live QA: `xr-dev hal qa --renderer renderer_sdl_gpu` (Lavapipe).
