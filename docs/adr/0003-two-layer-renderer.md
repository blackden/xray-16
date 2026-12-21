# ADR-0003: Two-Layer Modular Renderer (`RenderFrontend` + `IRenderBackend`)

- **Status:** Accepted
- **Date:** 2026-12-21

## Context
Legacy OpenXRay maintained overlapping `xrRender_R1`–`R4`, `xrRenderDX11`, `xrRenderPC_R4`, and `xrRenderGL` implementations, with `xrRender_GL` directly compiling ~30 deferred `.cpp` files from `src/Layers/xrRender_R2` and mixing scene/visibility logic with raw OpenGL state calls. Running engine tests on headless Linux servers (`forge`, `ubuntu-latest` CI) was impossible without a GPU context.

## Decision
Delete legacy DirectX renderers (`xrRenderDX11`, `xrRenderPC_R4`) in `M1.1`, absorb the shared `xrRender_R2` deferred pipeline files and `R_light.h` into `src/render/` in `M3.3`, and split Layer 2 `render` into two strict halves:
1. **`RenderFrontend`:** Scene graph, HOM/occlusion visibility, lights, weather, and particles (`xrParticles` upward `xrEngine` link severed) with **zero GPU API headers**.
2. **`IRenderBackend`:** Narrow backend interface with three implementations:
   - `backend/opengl`: Cleaned OpenGL 4.1 backend for v1.0 (steady 60 FPS on M4 Air + Linux parity, ported Apple GL fixes, post-process gamma).
   - `backend/null`: Headless stub for fast automated engine/level smoke tests on `forge` and CI without a GPU.
   - `backend/sdl_gpu` (post-1.0 `M5.A`): Native Metal (macOS), Vulkan (Linux), and DX12 (Windows) over `SDL3` `SDL_GPU`, using `backend/opengl` as a side-by-side frame oracle.

## Consequences
- **Gains:** Unlocks headless Linux engine tests (`backend/null`), removes DirectX dead code, and isolates future Metal/Vulkan work strictly inside `src/render/backend_sdl_gpu/`.
- **Trade-offs:** `src/Layers/xrRender_R2` and `R_light.h` must remain temporarily through `M1`–`M3.2` until `M3.3` absorbs them into `src/render/`; v1.0 still relies on Apple's deprecated OpenGL 4.1 driver.
- **6-Month Maintenance Cost:** Moderate during M3 split, low thereafter — `IRenderBackend` boundaries keep backend churn localized and testable against `backend/opengl`.
