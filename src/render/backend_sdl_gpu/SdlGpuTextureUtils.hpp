#pragma once

#include <SDL3/SDL_gpu.h>
#include <gli/gli.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
{
struct FormatSupportCache
{
    static constexpr size_t kNumTextureTypes = 5;
    static constexpr size_t kNumFormats = 18;

    std::array<std::array<bool, kNumFormats>, kNumTextureTypes> sampler_supported{};

    [[nodiscard]] bool IsSupported(SDL_GPUTextureType type, SDL_GPUTextureFormat fmt) const noexcept;
};

struct TextureDecodeConfig
{
    xr_vector<xr_string> reduce_lod_prefixes;
    int texture_lod{0};
    FormatSupportCache format_support{};
};

struct PreparedMipUpload
{
    u32 width{};
    u32 height{};
    u32 depth{1};
    u32 mip_level{};
    u32 upload_layer{};
    const void* data_ptr{};
    u32 size_bytes{};
    xr_vector<u8> owned_bytes;
};

struct PreparedTextureCpu
{
    bool valid{false};
    string_path resolved_fn{};
    xr_string debug_name;
    xr_vector<xr_string> warnings;
    gli::texture texture;
    SDL_GPUTextureType target{SDL_GPU_TEXTURETYPE_2D};
    SDL_GPUTextureFormat gpu_fmt{SDL_GPU_TEXTUREFORMAT_INVALID};
    u32 width{};
    u32 height{};
    u32 layer_count_or_depth{1};
    u32 num_levels{1};
    u32 mem_usage{0};
    xr_vector<PreparedMipUpload> mips;
};

[[nodiscard]] TextureDecodeConfig BuildTextureDecodeConfig(SDL_GPUDevice* dev);
[[nodiscard]] PreparedTextureCpu PrepareTextureCpu(pcstr fRName, const TextureDecodeConfig& cfg);
[[nodiscard]] SDL_GPUTexture* UploadPreparedTextureGpu(const PreparedTextureCpu& prepared, u32& ret_msize,
                                                       SDL_GPUTextureType& ret_desc, u32& ret_width, u32& ret_height);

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
