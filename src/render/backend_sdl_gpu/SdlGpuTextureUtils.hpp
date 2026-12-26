#pragma once

#include <SDL3/SDL_gpu.h>

namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
{
SDL_GPUTextureFormat ConvertTextureFormat(D3DFORMAT dx9FMT);
bool IsDepthFormat(SDL_GPUTextureFormat fmt) noexcept;
} // namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
