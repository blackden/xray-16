#pragma once

// L2 `render` / backend_sdl_gpu (M5.A, ADR-0006): SDL_GPU renderer module (`renderer_sdl_gpu`).
// Implemented by xrRender_SDLGPU (Wave 2/3); declaration-only contract in M5.A-1.

#include "render/RendererModule.hpp"

namespace xray::render
{
inline constexpr pcstr RENDERER_SDL_GPU_MODE = "renderer_sdl_gpu";

[[nodiscard]] RendererModule* GetSdlGpuRendererModule();

namespace render_sdlgpu
{
[[nodiscard]] RendererModule* GetRendererModule();
} // namespace render_sdlgpu
} // namespace xray::render
