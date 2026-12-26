# ADR-0006: Native SDL_GPU Backend (`xrRender_SDLGPU`) and Unified Shader Pipeline

- **Status:** Accepted
- **Date:** 2026-12-26

## Context
Following `M4` (`v1.0.1`), `xrRender_GL` still relies on Apple's deprecated OpenGL 4.1 driver on macOS and lacks native Metal (Apple Silicon) and Vulkan (Linux/Lavapipe) paths. Meanwhile, `res/gamedata/shaders/gl/` carries 286 legacy GLSL 4.1 files (including 155+ `#define`/`#undef` wrapper stubs) coupled to OpenGL-specific state and unguarded `USE_OGL` `#else #error` preprocessor guards inside `backend_opengl/shared/` and `deferred/`.

## Decision
Adopt an incremental, oracle-verified migration to `SDL3` `SDL_GPU` (`RenderBackendKind::SdlGpu`) across `M5.A`:
1. **Multi-Renderer Selection & Window Flags:** Widen `CEngineAPI`, `CEngine`, `CApplication`, and `xr_3da` to accept `std::span<RendererModule* const>`, parse `-renderer <token>` before `-r*`/`user.ltx` (`renderer_allow_override = false`), propagate `SDL_WINDOW_METAL` / `SDL_WINDOW_VULKAN` (never `SDL_WINDOW_OPENGL` for `renderer_sdl_gpu`), and key `null_backend` on `RenderBackendKind::Null` with `desc.native_window = m_sdlWnd` for both windowed and offscreen `SDL_CreateGPUDevice` execution.
2. **Static Dual-Namespace Compilation:** Keep `xrRender_GL` (`renderer_r3`, `USE_OGL`) and `xrRender_SDLGPU` (`renderer_sdl_gpu`, `USE_SDL_GPU`) as static L2 libraries compiled from a shared `src/render/r_shared.cmake` manifest with isolated PCHs and `RENDER_NAMESPACE` (`render_gl` vs `render_sdlgpu`).
3. **Unified `#version 450` Corpus & `xrShaderCompiler`:** Replace `shaders/gl/` wrapper duplication with `res/gamedata/shaders/gpu/` + declarative `variants.ltx` (`#define` and `!UNDEF`) compiled by `xrShaderCompiler` (`glslang` + `SPIRV-Cross` -> SPIR-V 1.3 for Vulkan, MSL 2.4 `flip_vert_y = true` `main0` for Metal, dense `0..K-1` samplers, `std140` UBOs <= 32768 B, `.xsgc` cache). Zero regex GLSL rewriters and zero `stub_default` fallbacks.
4. **Side-by-Side Oracle Certification:** Retain `xrRender_GL` + `shaders/gl/` intact as the reference oracle until `xrRender_SDLGPU` passes headless Mesa Lavapipe QA (`hal9000`) and 5/5 Apple Silicon Metal golden parity (`mean FLIP <= 0.15`, `SSIM >= 0.98`, 100% `shader_census` equality, `>= 60 FPS` at `1080p` Release).

## Consequences
- **Gains:** Native Metal and Vulkan rendering behind the existing `IRenderBackend` seam, deterministic cross-backend perceptual + shader-census verification, and elimination of 155+ shader wrapper stubs.
- **Trade-offs:** Temporary dual maintenance of `xrRender_GL` and `xrRender_SDLGPU` until post-acceptance `M5.A-cleanup`; `glslang` + `SPIRV-Cross` added as static L2 compiler dependencies (`-w` isolated to 3P targets).
- **6-Month Maintenance Cost:** Low once `M5.A-cleanup` retires `backend_opengl/` and `shaders/gl/`; shared `r_shared.cmake` prevents R2/R3 scene code divergence during transition.
