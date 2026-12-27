#pragma once

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <vector>

namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
{
SDL_GPUTextureFormat ConvertTextureFormat(D3DFORMAT dx9FMT);
bool IsDepthFormat(SDL_GPUTextureFormat fmt) noexcept;
// Builds an uncompressed 32-bit RGBA8 DDS thumbnail (default 128x128, 65 664 bytes) via box-area
// downsampling with opaque alpha for save-game previews (SM_FOR_GAMESAVE).
bool BuildGameSaveDdsThumbnail(const std::uint8_t* src_rgba, std::uint32_t src_w, std::uint32_t src_h, bool flip_y,
                               std::vector<std::uint8_t>& out_dds, std::uint32_t thumb_dim = 128u);
// Regression check: loads an odd-aligned (+1) synthetic DDS buffer via aligned gli::load.
bool VerifyAlignedGliDdsLoad();
// Regression check: verifies A8, BGRA8, R8, RG8, and BGR8_PACK32 swizzle & conversion paths.
bool VerifySdlGpuTextureConversions();
// Regression check: verifies BuildGameSaveDdsThumbnail dimensions, flip_y orientation, alpha, and gli round-trip.
bool VerifyGameSaveDdsThumbnail();
} // namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
