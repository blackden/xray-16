#include "stdafx.h"
#pragma hdrstop

#include "gl_rendertarget.h"

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
void generate_jitter(u32* dest, u32 elem_count)
{
    const int cmax = 8;
    svector<Ivector2, cmax> samples;
    while (samples.size() < elem_count * 2)
    {
        Ivector2 test;
        test.set(Random.randI(0, 256), Random.randI(0, 256));
        BOOL valid = TRUE;
        for (const auto& sample : samples)
        {
            const int dist = _abs(test.x - sample.x) + _abs(test.y - sample.y);
            if (dist < 32)
            {
                valid = FALSE;
                break;
            }
        }
        if (valid)
            samples.push_back(test);
    }
    for (u32 it = 0; it < elem_count; it++, dest++)
        *dest = color_rgba(samples[2 * it].x, samples[2 * it].y, samples[2 * it + 1].y, samples[2 * it + 1].x);
}

SDL_GPUTexture* CreateTargetTex(SDL_GPUDevice* dev, SDL_GPUTextureType type, SDL_GPUTextureFormat fmt,
                                SDL_GPUTextureUsageFlags usage, u32 w, u32 h, u32 depth_or_layers, u32 levels,
                                pcstr debug_name)
{
    SDL_GPUTextureCreateInfo ci{};
    ci.type = type;
    ci.format = fmt;
    ci.usage = usage;
    ci.width = w;
    ci.height = h;
    ci.layer_count_or_depth = depth_or_layers;
    ci.num_levels = levels;
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;

    SDL_GPUTexture* tex = SDL_CreateGPUTexture(dev, &ci);
    if (tex)
    {
        if (debug_name)
            SDL_SetGPUTextureName(dev, tex, debug_name);
        HW.RegisterTextureMeta(tex, SdlGpuTextureMeta{fmt, type, w, h, false});
    }
    return tex;
}
} // namespace

void CRenderTarget::build_textures()
{
    SDL_GPUDevice* dev = HW.GetGpuDevice();
    if (!dev)
        return;

    // Material LUT (3D R8G8_UNORM)
    {
        t_material_surf =
            CreateTargetTex(dev, SDL_GPU_TEXTURETYPE_3D, SDL_GPU_TEXTUREFORMAT_R8G8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                            TEX_material_LdotN, TEX_material_LdotH, TEX_material_Count, 1, r2_material);
        t_material = RImplementation.Resources->_CreateTexture(r2_material);
        t_material->surface_set(t_material_surf);

        static constexpr u32 RowPitch = TEX_material_LdotN * 2;
        static constexpr u32 SlicePitch = TEX_material_LdotH * RowPitch;
        u16 pBits[TEX_material_LdotN * TEX_material_LdotH * TEX_material_Count];
        for (u32 slice = 0; slice < TEX_material_Count; slice++)
        {
            for (u32 y = 0; y < TEX_material_LdotH; y++)
            {
                for (u32 x = 0; x < TEX_material_LdotN; x++)
                {
                    u16* p = reinterpret_cast<u16*>(reinterpret_cast<u8*>(pBits) + slice * SlicePitch + y * RowPitch +
                                                    x * 2);
                    const float ld = float(x) / float(TEX_material_LdotN - 1);
                    float ls = float(y) / float(TEX_material_LdotH - 1) + EPS_S;
                    ls *= powf(ld, 1 / 32.f);
                    float fd = 0.f;
                    float fs = 0.f;

                    switch (slice)
                    {
                    case 0:
                        fd = powf(ld, 0.75f);
                        fs = powf(ls, 16.f) * .5f;
                        break;
                    case 1:
                        fd = powf(ld, 0.90f);
                        fs = powf(ls, 24.f);
                        break;
                    case 2:
                        fd = ld;
                        fs = powf(ls * 1.01f, 128.f);
                        break;
                    case 3:
                    {
                        const float s0 = _abs(1 - _abs(0.05f * _sin(33.f * ld) + ld - ls));
                        const float s1 = _abs(1 - _abs(0.05f * _cos(33.f * ld * ls) + ld - ls));
                        const float s2 = _abs(1 - _abs(ld - ls));
                        fd = ld;
                        fs = powf(_max(_max(s0, s1), s2), 24.f);
                        fs *= powf(ld, 1 / 7.f);
                    }
                    break;
                    default:
                        break;
                    }
                    const s32 _d = clampr(iFloor(fd * 255.5f), 0, 255);
                    const s32 _s = clampr(iFloor(fs * 255.5f), 0, 255);
                    *p = (y == (TEX_material_LdotH - 1) && x == (TEX_material_LdotN - 1)) ? u16(255 * 256 + 255)
                                                                                          : u16(_s * 256 + _d);
                }
            }
        }
        if (t_material_surf)
        {
            HW.Tape().QueueTextureUpload(t_material_surf, TEX_material_LdotN, TEX_material_LdotH, TEX_material_Count, 0,
                                         0, pBits, sizeof(pBits), false);
        }
    }

    // Jitter / noise tables
    {
        static const int sampleSize = 4;
        u32 tempData[TEX_jitter_count][TEX_jitter * TEX_jitter];

        const SDL_GPUTextureFormat jitter_fmt =
            SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_SNORM, SDL_GPU_TEXTURETYPE_2D,
                                         SDL_GPU_TEXTUREUSAGE_SAMPLER)
                ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_SNORM
                : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        for (u32 it1 = 0; it1 < TEX_jitter_count - 1; it1++)
        {
            string_path name;
            xr_sprintf(name, "%s%d", r2_jitter, it1);
            t_noise_surf[it1] = CreateTargetTex(dev, SDL_GPU_TEXTURETYPE_2D, jitter_fmt, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                                                TEX_jitter, TEX_jitter, 1, 1, name);
            t_noise[it1] = RImplementation.Resources->_CreateTexture(name);
            t_noise[it1]->surface_set(t_noise_surf[it1]);
        }

        static const u32 Pitch = TEX_jitter * sampleSize;
        for (u32 y = 0; y < TEX_jitter; y++)
        {
            for (u32 x = 0; x < TEX_jitter; x++)
            {
                u32 data[TEX_jitter_count - 1];
                generate_jitter(data, TEX_jitter_count - 1);
                for (u32 it2 = 0; it2 < TEX_jitter_count - 1; it2++)
                {
                    u32* p = reinterpret_cast<u32*>(reinterpret_cast<u8*>(tempData[it2]) + y * Pitch + x * 4);
                    *p = data[it2];
                }
            }
        }

        for (u32 it3 = 0; it3 < TEX_jitter_count - 1; ++it3)
        {
            if (t_noise_surf[it3])
            {
                HW.Tape().QueueTextureUpload(t_noise_surf[it3], TEX_jitter, TEX_jitter, 1, 0, 0, tempData[it3],
                                             TEX_jitter * TEX_jitter * 4u, false);
            }
        }

        float tempDataHBAO[TEX_jitter * TEX_jitter * 4];
        const int it = TEX_jitter_count - 1;
        string_path name;
        xr_sprintf(name, "%s%d", r2_jitter, it);
        t_noise_surf[it] = CreateTargetTex(dev, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,
                                           SDL_GPU_TEXTUREUSAGE_SAMPLER, TEX_jitter, TEX_jitter, 1, 1, name);
        t_noise[it] = RImplementation.Resources->_CreateTexture(name);
        t_noise[it]->surface_set(t_noise_surf[it]);

        static const int HBAOPitch = TEX_jitter * sampleSize * sizeof(float);
        for (u32 y = 0; y < TEX_jitter; y++)
        {
            for (u32 x = 0; x < TEX_jitter; x++)
            {
                float numDir = 1.0f;
                switch (ps_r_ssao)
                {
                case 1:
                    numDir = 4.0f;
                    break;
                case 2:
                    numDir = 6.0f;
                    break;
                case 3:
                    numDir = 8.0f;
                    break;
                }
                const float angle = 2 * PI * Random.randF(0.0f, 1.0f) / numDir;
                const float dist = Random.randF(0.0f, 1.0f);

                float* p = reinterpret_cast<float*>(reinterpret_cast<u8*>(tempDataHBAO) + y * HBAOPitch +
                                                    x * 4 * sizeof(float));
                p[0] = float(_cos(angle));
                p[1] = float(_sin(angle));
                p[2] = float(dist);
                p[3] = 0.f;
            }
        }
        if (t_noise_surf[it])
        {
            HW.Tape().QueueTextureUpload(t_noise_surf[it], TEX_jitter, TEX_jitter, 1, 0, 0, tempDataHBAO,
                                         sizeof(tempDataHBAO), false);
        }

        // Mipped noise
        {
            u32 mip_levels = 1;
            for (u32 d = TEX_jitter; d > 1; d >>= 1)
                ++mip_levels;

            t_noise_surf_mipped = CreateTargetTex(dev, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                  SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
                                                  TEX_jitter, TEX_jitter, 1, mip_levels, r2_jitter_mipped);
            t_noise_mipped = RImplementation.Resources->_CreateTexture(r2_jitter_mipped);
            t_noise_mipped->surface_set(t_noise_surf_mipped);

            if (t_noise_surf_mipped)
            {
                HW.Tape().QueueTextureUpload(t_noise_surf_mipped, TEX_jitter, TEX_jitter, 1, 0, 0, tempData[0],
                                             TEX_jitter * TEX_jitter * 4u, true);
            }
        }
    }
}

void CRenderTarget::destroy_textures()
{
    SDL_GPUDevice* dev = HW.GetGpuDevice();

    if (t_material._get())
    {
        t_material->surface_set(nullptr);
        t_material = nullptr;
    }
    if (t_material_surf)
    {
        HW.UnregisterTextureMeta(t_material_surf);
        if (dev)
            SDL_ReleaseGPUTexture(dev, t_material_surf);
        t_material_surf = nullptr;
    }

    for (u32 i = 0; i < TEX_jitter_count; ++i)
    {
        if (t_noise[i]._get())
        {
            t_noise[i]->surface_set(nullptr);
            t_noise[i] = nullptr;
        }
        if (t_noise_surf[i])
        {
            HW.UnregisterTextureMeta(t_noise_surf[i]);
            if (dev)
                SDL_ReleaseGPUTexture(dev, t_noise_surf[i]);
            t_noise_surf[i] = nullptr;
        }
    }

    if (t_noise_mipped._get())
    {
        t_noise_mipped->surface_set(nullptr);
        t_noise_mipped = nullptr;
    }
    if (t_noise_surf_mipped)
    {
        HW.UnregisterTextureMeta(t_noise_surf_mipped);
        if (dev)
            SDL_ReleaseGPUTexture(dev, t_noise_surf_mipped);
        t_noise_surf_mipped = nullptr;
    }
}

void CRenderTarget::u_setrt(CBackend& cmd_list, const ref_rt& _1, const ref_rt& _2, const ref_rt& _3, const ref_rt& _zb)
{
    dwWidth[cmd_list.context_id] = 0;
    dwHeight[cmd_list.context_id] = 0;

    if (_1)
    {
        dwWidth[cmd_list.context_id] = _1->dwWidth;
        dwHeight[cmd_list.context_id] = _1->dwHeight;
        cmd_list.set_RT(_1->pRT, 0);
    }
    else
    {
        cmd_list.set_RT(nullptr, 0);
    }

    if (_2)
    {
        if (dwWidth[cmd_list.context_id] == 0)
        {
            dwWidth[cmd_list.context_id] = _2->dwWidth;
            dwHeight[cmd_list.context_id] = _2->dwHeight;
        }
        cmd_list.set_RT(_2->pRT, 1);
    }
    else
    {
        cmd_list.set_RT(nullptr, 1);
    }

    if (_3)
    {
        if (dwWidth[cmd_list.context_id] == 0)
        {
            dwWidth[cmd_list.context_id] = _3->dwWidth;
            dwHeight[cmd_list.context_id] = _3->dwHeight;
        }
        cmd_list.set_RT(_3->pRT, 2);
    }
    else
    {
        cmd_list.set_RT(nullptr, 2);
    }

    cmd_list.set_RT(nullptr, 3);

    if (_zb)
    {
        if (dwWidth[cmd_list.context_id] == 0)
        {
            dwWidth[cmd_list.context_id] = _zb->dwWidth;
            dwHeight[cmd_list.context_id] = _zb->dwHeight;
        }
        cmd_list.set_ZB(_zb->pZRT);
    }
    else
    {
        cmd_list.set_ZB(nullptr);
    }

    cmd_list.curr_rt_width = dwWidth[cmd_list.context_id];
    cmd_list.curr_rt_height = dwHeight[cmd_list.context_id];
    auto& state = HW.MutableState(cmd_list.context_id);
    state.has_viewport = false;
    state.has_scissor = false;
    cmd_list.refresh_screen_res();
}

void CRenderTarget::u_setrt(CBackend& cmd_list, const ref_rt& _1, const ref_rt& _2, const ref_rt& _zb)
{
    u_setrt(cmd_list, _1, _2, ref_rt{}, _zb);
}

void CRenderTarget::u_setrt(CBackend& cmd_list, u32 W, u32 H, SDL_GPUTexture* _1, SDL_GPUTexture* _2,
                            SDL_GPUTexture* _3, SDL_GPUTexture* zb)
{
    VERIFY(W != 0 && H != 0);
    cmd_list.set_RT(_1, 0);
    cmd_list.set_RT(_2, 1);
    cmd_list.set_RT(_3, 2);
    cmd_list.set_RT(nullptr, 3);
    cmd_list.set_ZB(zb);

    dwWidth[cmd_list.context_id] = W;
    dwHeight[cmd_list.context_id] = H;
    cmd_list.curr_rt_width = W;
    cmd_list.curr_rt_height = H;
    auto& state = HW.MutableState(cmd_list.context_id);
    state.has_viewport = false;
    state.has_scissor = false;
    cmd_list.refresh_screen_res();
}
} // namespace xray::render::RENDER_NAMESPACE
