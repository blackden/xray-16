#include "stdafx.h"
#pragma hdrstop

#include "SdlGpuTextureUtils.hpp"

#include <algorithm>
#include <cstring>

namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
{
namespace
{
void WriteLe32(std::uint8_t* dst, std::uint32_t value) noexcept
{
    dst[0] = static_cast<std::uint8_t>(value & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
    dst[2] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
    dst[3] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
}
} // namespace

bool BuildGameSaveDdsThumbnail(const std::uint8_t* src_rgba, std::uint32_t src_w, std::uint32_t src_h, bool flip_y,
                               std::vector<std::uint8_t>& out_dds, std::uint32_t thumb_dim)
{
    if (!src_rgba || src_w == 0u || src_h == 0u || thumb_dim == 0u || thumb_dim > 4096u)
        return false;

    constexpr std::size_t kHeaderSize = 128u;
    const std::size_t pixel_bytes = static_cast<std::size_t>(thumb_dim) * thumb_dim * 4u;
    out_dds.assign(kHeaderSize + pixel_bytes, 0u);

    std::uint8_t* hdr = out_dds.data();
    std::memcpy(hdr + 0, "DDS ", 4);
    WriteLe32(hdr + 4, 124u);            // dwSize
    WriteLe32(hdr + 8, 0x0000100Fu);     // DDSD_CAPS | HEIGHT | WIDTH | PITCH | PIXELFORMAT
    WriteLe32(hdr + 12, thumb_dim);      // dwHeight
    WriteLe32(hdr + 16, thumb_dim);      // dwWidth
    WriteLe32(hdr + 20, thumb_dim * 4u); // dwPitchOrLinearSize
    WriteLe32(hdr + 28, 1u);             // dwMipMapCount
    WriteLe32(hdr + 76, 32u);            // ddspf.dwSize
    WriteLe32(hdr + 80, 0x00000041u);    // DDPF_ALPHAPIXELS | DDPF_RGB
    WriteLe32(hdr + 88, 32u);            // ddspf.dwRGBBitCount
    WriteLe32(hdr + 92, 0x000000FFu);    // R mask
    WriteLe32(hdr + 96, 0x0000FF00u);    // G mask
    WriteLe32(hdr + 100, 0x00FF0000u);   // B mask
    WriteLe32(hdr + 104, 0xFF000000u);   // A mask
    WriteLe32(hdr + 108, 0x00001000u);   // DDSCAPS_TEXTURE

    std::uint8_t* dst = out_dds.data() + kHeaderSize;
    for (std::uint32_t dy = 0; dy < thumb_dim; ++dy)
    {
        const std::uint32_t y0 = static_cast<std::uint32_t>((static_cast<std::uint64_t>(dy) * src_h) / thumb_dim);
        std::uint32_t y1 = static_cast<std::uint32_t>((static_cast<std::uint64_t>(dy + 1u) * src_h) / thumb_dim);
        y1 = std::min(src_h, std::max(y1, y0 + 1u));

        for (std::uint32_t dx = 0; dx < thumb_dim; ++dx)
        {
            const std::uint32_t x0 = static_cast<std::uint32_t>((static_cast<std::uint64_t>(dx) * src_w) / thumb_dim);
            std::uint32_t x1 = static_cast<std::uint32_t>((static_cast<std::uint64_t>(dx + 1u) * src_w) / thumb_dim);
            x1 = std::min(src_w, std::max(x1, x0 + 1u));

            std::uint64_t sum_r = 0;
            std::uint64_t sum_g = 0;
            std::uint64_t sum_b = 0;
            std::uint64_t count = 0;
            for (std::uint32_t sy = y0; sy < y1; ++sy)
            {
                const std::uint32_t row = flip_y ? (src_h - 1u - sy) : sy;
                const std::uint8_t* src_row = src_rgba + static_cast<std::size_t>(row) * src_w * 4u;
                for (std::uint32_t sx = x0; sx < x1; ++sx)
                {
                    const std::uint8_t* px = src_row + static_cast<std::size_t>(sx) * 4u;
                    sum_r += px[0];
                    sum_g += px[1];
                    sum_b += px[2];
                    ++count;
                }
            }

            const std::size_t di = (static_cast<std::size_t>(dy) * thumb_dim + dx) * 4u;
            dst[di + 0] = static_cast<std::uint8_t>(sum_r / count);
            dst[di + 1] = static_cast<std::uint8_t>(sum_g / count);
            dst[di + 2] = static_cast<std::uint8_t>(sum_b / count);
            dst[di + 3] = 0xFFu;
        }
    }
    return true;
}

SDL_GPUTextureFormat ConvertTextureFormat(D3DFORMAT dx9FMT)
{
    switch (dx9FMT)
    {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_A8B8G8R8:
    case D3DFMT_R5G6B5:
        return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    case D3DFMT_Q8W8V8U8:
        return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_SNORM;
    case D3DFMT_L8:
        return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    case D3DFMT_V8U8:
        return SDL_GPU_TEXTUREFORMAT_R8G8_SNORM;
    case D3DFMT_G16R16:
        return SDL_GPU_TEXTUREFORMAT_R16G16_UNORM;
    case D3DFMT_V16U16:
        return SDL_GPU_TEXTUREFORMAT_R16G16_SNORM;
    case D3DFMT_A16B16G16R16:
        return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM;
    case D3DFMT_R16F:
        return SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
    case D3DFMT_G16R16F:
        return SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
    case D3DFMT_A16B16G16R16F:
        return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    case D3DFMT_R32F:
        return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
    case D3DFMT_A32B32G32R32F:
        return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
    case D3DFMT_D24S8:
    case D3DFMT_D24X8:
        return HW.DepthStencilFormat();
    case D3DFMT_D16:
        return SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    default:
        return SDL_GPU_TEXTUREFORMAT_INVALID;
    }
}

bool IsDepthFormat(SDL_GPUTextureFormat fmt) noexcept
{
    switch (fmt)
    {
    case SDL_GPU_TEXTUREFORMAT_D16_UNORM:
    case SDL_GPU_TEXTUREFORMAT_D24_UNORM:
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT:
    case SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT:
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT:
        return true;
    default:
        return false;
    }
}
} // namespace xray::render::RENDER_NAMESPACE::SdlGpuTextureUtils
