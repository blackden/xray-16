#include "stdafx.h"
#pragma hdrstop

#include "SdlGpuTextureUtils.hpp"

#include <gli/gli.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace xray::render::RENDER_NAMESPACE
{
void fix_texture_name(pstr fn)
{
    pstr _ext = strext(fn);
    if (_ext && (0 == xr_stricmp(_ext, ".tga") || 0 == xr_stricmp(_ext, ".dds") || 0 == xr_stricmp(_ext, ".bmp") ||
                 0 == xr_stricmp(_ext, ".ogm")))
        *_ext = 0;
}

int get_texture_load_lod(LPCSTR fn)
{
    CInifile::Sect& sect = pSettings->r_section("reduce_lod_texture_list");

    for (const auto& item : sect.Data)
    {
        if (strstr(fn, item.first.c_str()))
        {
            if (RDevice().texture_lod < 1)
                return 0;
            if (RDevice().texture_lod < 3)
                return 1;
            return 2;
        }
    }

    if (RDevice().texture_lod < 2)
        return 0;
    if (RDevice().texture_lod < 4)
        return 1;
    return 2;
}

u32 calc_texture_size(int lod, u32 mip_cnt, size_t orig_size)
{
    if (1 == mip_cnt)
        return static_cast<u32>(orig_size);

    int _lod = lod;
    float res = float(orig_size);
    while (_lod > 0)
    {
        --_lod;
        res -= res / 1.333f;
    }
    return iFloor(res);
}

namespace
{
SDL_GPUTextureType TranslateTarget(gli::target t) noexcept
{
    switch (t)
    {
    case gli::TARGET_3D:
        return SDL_GPU_TEXTURETYPE_3D;
    case gli::TARGET_CUBE:
        return SDL_GPU_TEXTURETYPE_CUBE;
    case gli::TARGET_CUBE_ARRAY:
        return SDL_GPU_TEXTURETYPE_CUBE_ARRAY;
    case gli::TARGET_2D_ARRAY:
        return SDL_GPU_TEXTURETYPE_2D_ARRAY;
    case gli::TARGET_2D:
    default:
        return SDL_GPU_TEXTURETYPE_2D;
    }
}

SDL_GPUTextureFormat TranslateGliFormat(gli::format fmt) noexcept
{
    switch (fmt)
    {
    case gli::FORMAT_RGBA_DXT1_UNORM_BLOCK8:
    case gli::FORMAT_RGB_DXT1_UNORM_BLOCK8:
        return SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
    case gli::FORMAT_RGBA_DXT1_SRGB_BLOCK8:
    case gli::FORMAT_RGB_DXT1_SRGB_BLOCK8:
        return SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB;
    case gli::FORMAT_RGBA_DXT3_UNORM_BLOCK16:
        return SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM;
    case gli::FORMAT_RGBA_DXT3_SRGB_BLOCK16:
        return SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM_SRGB;
    case gli::FORMAT_RGBA_DXT5_UNORM_BLOCK16:
        return SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
    case gli::FORMAT_RGBA_DXT5_SRGB_BLOCK16:
        return SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM_SRGB;
    case gli::FORMAT_R_ATI1N_UNORM_BLOCK8:
        return SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM;
    case gli::FORMAT_RG_ATI2N_UNORM_BLOCK16:
        return SDL_GPU_TEXTUREFORMAT_BC5_RG_UNORM;
    case gli::FORMAT_RGBA_BP_UNORM_BLOCK16:
        return SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM;
    case gli::FORMAT_RGBA_BP_SRGB_BLOCK16:
        return SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB;
    case gli::FORMAT_RGBA8_UNORM_PACK8:
        return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    case gli::FORMAT_RGBA8_SRGB_PACK8:
        return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
    case gli::FORMAT_BGRA8_UNORM_PACK8:
        return SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    case gli::FORMAT_BGRA8_SRGB_PACK8:
        return SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
    case gli::FORMAT_R8_UNORM_PACK8:
        return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    case gli::FORMAT_RG8_UNORM_PACK8:
        return SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
    case gli::FORMAT_RGBA16_SFLOAT_PACK16:
        return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    case gli::FORMAT_RGBA32_SFLOAT_PACK32:
        return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
    default:
        return SDL_GPU_TEXTUREFORMAT_INVALID;
    }
}

bool HasSwizzleRemap(const gli::texture& tex) noexcept
{
    const auto s = tex.swizzles();
    return s.r != gli::SWIZZLE_RED || s.g != gli::SWIZZLE_GREEN || s.b != gli::SWIZZLE_BLUE ||
           s.a != gli::SWIZZLE_ALPHA;
}

bool ConvertUncompressedToRGBA8(gli::format fmt, const u8* src, u32 texels, xr_vector<u8>& dst)
{
    dst.resize(size_t(texels) * 4u);
    switch (fmt)
    {
    case gli::FORMAT_L8_UNORM_PACK8:
        for (u32 i = 0; i < texels; ++i)
        {
            const u8 v = src[i];
            dst[i * 4 + 0] = v;
            dst[i * 4 + 1] = v;
            dst[i * 4 + 2] = v;
            dst[i * 4 + 3] = 255;
        }
        return true;
    case gli::FORMAT_A8_UNORM_PACK8:
        for (u32 i = 0; i < texels; ++i)
        {
            dst[i * 4 + 0] = 255;
            dst[i * 4 + 1] = 255;
            dst[i * 4 + 2] = 255;
            dst[i * 4 + 3] = src[i];
        }
        return true;
    case gli::FORMAT_LA8_UNORM_PACK8:
        for (u32 i = 0; i < texels; ++i)
        {
            const u8 l = src[i * 2 + 0];
            const u8 a = src[i * 2 + 1];
            dst[i * 4 + 0] = l;
            dst[i * 4 + 1] = l;
            dst[i * 4 + 2] = l;
            dst[i * 4 + 3] = a;
        }
        return true;
    case gli::FORMAT_RGB8_UNORM_PACK8:
    case gli::FORMAT_RGB8_SRGB_PACK8:
        for (u32 i = 0; i < texels; ++i)
        {
            dst[i * 4 + 0] = src[i * 3 + 0];
            dst[i * 4 + 1] = src[i * 3 + 1];
            dst[i * 4 + 2] = src[i * 3 + 2];
            dst[i * 4 + 3] = 255;
        }
        return true;
    case gli::FORMAT_BGR8_UNORM_PACK8:
    case gli::FORMAT_BGR8_SRGB_PACK8:
        for (u32 i = 0; i < texels; ++i)
        {
            dst[i * 4 + 0] = src[i * 3 + 2];
            dst[i * 4 + 1] = src[i * 3 + 1];
            dst[i * 4 + 2] = src[i * 3 + 0];
            dst[i * 4 + 3] = 255;
        }
        return true;
    default:
        return false;
    }
}

gli::texture LoadGliTextureAligned(const void* data, size_t size)
{
    if (!data || size == 0)
        return {};
    if ((reinterpret_cast<std::uintptr_t>(data) % alignof(std::max_align_t)) == 0)
        return gli::load(static_cast<const char*>(data), size);
    std::vector<std::max_align_t> aligned((size + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
    std::memcpy(aligned.data(), data, size);
    return gli::load(reinterpret_cast<const char*>(aligned.data()), size);
}
} // namespace

SDL_GPUTexture* CRender::texture_load(pcstr fRName, u32& ret_msize, SDL_GPUTextureType& ret_desc, u32& ret_width,
                                      u32& ret_height)
{
    ret_msize = 0;
    R_ASSERT1_CURE(fRName && fRName[0], { return nullptr; });

    SDL_GPUDevice* dev = HW.GetGpuDevice();
    if (!dev)
        return nullptr;

    string_path fn;
    {
        string_path fname;
        xr_strcpy(fname, fRName);
        fix_texture_name(fname);

        if (!FS.exist(fn, "$game_textures$", fname, ".dds") && strstr(fname, "_bump"))
        {
            Msg("! Fallback to default bump map: %s", fname);
            if (strstr(fname, "_bump#"))
                R_ASSERT1_CURE(FS.exist(fn, "$game_textures$", "ed\ed_dummy_bump#", ".dds"), return nullptr);
            else
                R_ASSERT1_CURE(FS.exist(fn, "$game_textures$", "ed\ed_dummy_bump", ".dds"), return nullptr);
        }
        else
        {
            bool exist = false;
            for (cpcstr folder : {"$level$", "$game_saves$", "$game_textures$"})
            {
                exist = FS.exist(fn, folder, fname, ".dds");
                if (exist)
                    break;
            }

            if (!exist)
            {
                Msg("! Can't find texture '%s'", fname);
                if (!FS.exist(fn, "$game_textures$", "ed\ed_not_existing_texture", ".dds"))
                    return nullptr;
            }
        }
    }

    IReader* S = FS.r_open(fn);
    R_ASSERT2_CURE(S, fn, { return nullptr; });
    const size_t img_size = S->length();

    gli::texture texture = LoadGliTextureAligned(S->pointer(), img_size);
    R_ASSERT2(!texture.empty(), fn);

    const SDL_GPUTextureType target = TranslateTarget(texture.target());
    SDL_GPUTextureFormat gpu_fmt = TranslateGliFormat(texture.format());
    bool manual_rgba8_convert = false;

    const bool need_decode_3d = (texture.target() == gli::TARGET_3D && gli::is_compressed(texture.format()));
    const bool unsupported_fmt = (gpu_fmt == SDL_GPU_TEXTUREFORMAT_INVALID) ||
                                 !SDL_GPUTextureSupportsFormat(dev, gpu_fmt, target, SDL_GPU_TEXTUREUSAGE_SAMPLER);

    if (need_decode_3d || unsupported_fmt || HasSwizzleRemap(texture))
    {
        if (gli::has_decoder(texture.format()))
        {
            const gli::format dst_fmt =
                gli::is_srgb(texture.format()) ? gli::FORMAT_RGBA8_SRGB_PACK8 : gli::FORMAT_RGBA8_UNORM_PACK8;
            if (texture.target() == gli::TARGET_2D)
                texture = gli::convert(gli::texture2d(texture), dst_fmt);
            else if (texture.target() == gli::TARGET_3D)
                texture = gli::convert(gli::texture3d(texture), dst_fmt);
            else if (texture.target() == gli::TARGET_CUBE)
                texture = gli::convert(gli::texture_cube(texture), dst_fmt);
            gpu_fmt = TranslateGliFormat(texture.format());
        }
        else if (!gli::is_compressed(texture.format()))
        {
            manual_rgba8_convert = true;
            gpu_fmt = gli::is_srgb(texture.format()) ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
                                                     : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        }
    }

    if (gpu_fmt == SDL_GPU_TEXTUREFORMAT_INVALID)
    {
        Msg("! [sdl][gpu][tex]: unsupported texture format %d for '%s'", int(texture.format()), fn);
        FS.r_close(S);
        return nullptr;
    }

    const auto ext = texture.extent();
    SDL_GPUTextureCreateInfo ci{};
    ci.type = target;
    ci.format = gpu_fmt;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = static_cast<u32>(ext.x);
    ci.height = static_cast<u32>(ext.y);
    ci.num_levels = static_cast<u32>(texture.levels());
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;

    if (target == SDL_GPU_TEXTURETYPE_3D)
        ci.layer_count_or_depth = static_cast<u32>(ext.z);
    else if (target == SDL_GPU_TEXTURETYPE_CUBE)
        ci.layer_count_or_depth = 6;
    else if (target == SDL_GPU_TEXTURETYPE_CUBE_ARRAY)
        ci.layer_count_or_depth = static_cast<u32>(texture.layers() * 6);
    else if (target == SDL_GPU_TEXTURETYPE_2D_ARRAY)
        ci.layer_count_or_depth = static_cast<u32>(texture.layers());
    else
        ci.layer_count_or_depth = 1;

    SDL_GPUTexture* pTexture = SDL_CreateGPUTexture(dev, &ci);
    if (!pTexture)
    {
        Msg("! [sdl][gpu][tex]: SDL_CreateGPUTexture failed for '%s': %s", fn, SDL_GetError());
        FS.r_close(S);
        return nullptr;
    }
    SDL_SetGPUTextureName(dev, pTexture, fRName);

    xr_vector<u8> converted;
    for (size_t layer = 0; layer < texture.layers(); ++layer)
    {
        for (size_t face = 0; face < texture.faces(); ++face)
        {
            for (size_t level = 0; level < texture.levels(); ++level)
            {
                const auto lext = texture.extent(level);
                const u32 upload_layer =
                    (target == SDL_GPU_TEXTURETYPE_CUBE || target == SDL_GPU_TEXTURETYPE_CUBE_ARRAY)
                        ? static_cast<u32>(layer * 6 + face)
                        : static_cast<u32>(layer);
                const u32 depth = (target == SDL_GPU_TEXTURETYPE_3D) ? static_cast<u32>(lext.z) : 1u;

                const void* src_ptr = texture.data(layer, face, level);
                u32 src_bytes = static_cast<u32>(texture.size(level));
                if (manual_rgba8_convert)
                {
                    const u32 texels = static_cast<u32>(lext.x) * static_cast<u32>(lext.y) * depth;
                    if (ConvertUncompressedToRGBA8(texture.format(), static_cast<const u8*>(src_ptr), texels,
                                                   converted))
                    {
                        src_ptr = converted.data();
                        src_bytes = static_cast<u32>(converted.size());
                    }
                }

                HW.Tape().QueueTextureUpload(pTexture, static_cast<u32>(lext.x), static_cast<u32>(lext.y), depth,
                                             static_cast<u32>(level), upload_layer, src_ptr, src_bytes, false);
            }
        }
    }

    FS.r_close(S);

    xr_strlwr(fn);
    ret_desc = target;
    ret_width = static_cast<u32>(ext.x);
    ret_height = static_cast<u32>(ext.y);
    HW.RegisterTextureMeta(pTexture, SdlGpuTextureMeta{gpu_fmt, target, ret_width, ret_height, false});

    const int img_loaded_lod = gli::is_target_cube(texture.target()) ? 0 : get_texture_load_lod(fn);
    ret_msize = calc_texture_size(img_loaded_lod, static_cast<u32>(texture.levels()), img_size);
    return pTexture;
}

namespace SdlGpuTextureUtils
{
bool VerifyAlignedGliDdsLoad()
{
    gli::texture2d src_tex(gli::FORMAT_RGBA8_UNORM_PACK8, gli::extent2d{1, 1}, 1);
    std::memset(src_tex.data(), 0x7F, src_tex.size());
    std::vector<char> dds;
    if (!gli::save_dds(src_tex, dds) || dds.empty())
        return false;

    std::vector<std::max_align_t> raw_storage((dds.size() + 1u + sizeof(std::max_align_t) - 1) /
                                              sizeof(std::max_align_t));
    auto* raw_bytes = reinterpret_cast<u8*>(raw_storage.data());
    std::memcpy(raw_bytes + 1u, dds.data(), dds.size());

    const void* unaligned_ptr = raw_bytes + 1u;
    if ((reinterpret_cast<std::uintptr_t>(unaligned_ptr) % alignof(std::uint32_t)) == 0)
        return false;

    const gli::texture loaded = LoadGliTextureAligned(unaligned_ptr, dds.size());
    return !loaded.empty() && loaded.extent().x == 1 && loaded.extent().y == 1;
}
} // namespace SdlGpuTextureUtils
} // namespace xray::render::RENDER_NAMESPACE
