#pragma once

#include <SDL3/SDL_gpu.h>

namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
{
SDL_GPUTextureFormat ConvertTextureFormat(D3DFORMAT dx9FMT);
bool IsDepthFormat(SDL_GPUTextureFormat fmt) noexcept;
// Regression check: loads an odd-aligned (+1) synthetic DDS buffer via aligned gli::load.
bool VerifyAlignedGliDdsLoad();
// Regression check: verifies A8, BGRA8, R8, RG8, and BGR8_PACK32 swizzle & conversion paths.
bool VerifySdlGpuTextureConversions();
} // namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
