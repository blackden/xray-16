#pragma once

#include <SDL3/SDL_gpu.h>

namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
{
SDL_GPUTextureFormat ConvertTextureFormat(D3DFORMAT dx9FMT);
bool IsDepthFormat(SDL_GPUTextureFormat fmt) noexcept;
// Regression check: loads an odd-aligned (+1) synthetic DDS buffer via aligned gli::load.
bool VerifyAlignedGliDdsLoad();
} // namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
