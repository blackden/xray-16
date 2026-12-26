#include "stdafx.h"
#pragma hdrstop

#include "xrCore/Media/Image.hpp"

#include <cstring>

namespace xray::render::RENDER_NAMESPACE
{
using namespace XRay::Media;

namespace
{
bool MakeNamedScreenshotFile(string_path& buf, pcstr name)
{
    if (strchr(name, '/') || strchr(name, '\\') || strstr(name, ".."))
        return false;

    constexpr pcstr extension = ".jpg";
    const size_t nameLen = xr_strlen(name);
    const size_t extLen = xr_strlen(extension);
    const bool hasExtension = nameLen >= extLen && 0 == xr_stricmp(name + nameLen - extLen, extension);
    if (nameLen + (hasExtension ? 0 : extLen) >= sizeof(buf))
        return false;

    xr_strcpy(buf, name);
    if (!hasExtension)
        xr_strcat(buf, extension);
    return true;
}

bool DownloadTextureRGBA8(SDL_GPUDevice* dev, SDL_GPUTexture* tex, u32 w, u32 h, xr_vector<u8>& out_rgba)
{
    if (!dev || !tex || w == 0 || h == 0)
        return false;

    const u32 byte_size = w * h * 4u;
    SDL_GPUTransferBufferCreateInfo tbci{};
    tbci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tbci.size = byte_size;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(dev, &tbci);
    if (!tb)
        return false;

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
    if (!cmd)
    {
        SDL_ReleaseGPUTransferBuffer(dev, tb);
        return false;
    }

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (!copy)
    {
        SDL_CancelGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(dev, tb);
        return false;
    }

    SDL_GPUTextureRegion src{};
    src.texture = tex;
    src.w = w;
    src.h = h;
    src.d = 1;

    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = tb;
    dst.pixels_per_row = w;
    dst.rows_per_layer = h;

    SDL_DownloadFromGPUTexture(copy, &src, &dst);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!fence)
    {
        SDL_ReleaseGPUTransferBuffer(dev, tb);
        return false;
    }
    const bool ok = SDL_WaitForGPUFences(dev, true, &fence, 1);
    SDL_ReleaseGPUFence(dev, fence);
    if (!ok)
    {
        SDL_ReleaseGPUTransferBuffer(dev, tb);
        return false;
    }

    const void* mapped = SDL_MapGPUTransferBuffer(dev, tb, false);
    if (!mapped)
    {
        SDL_ReleaseGPUTransferBuffer(dev, tb);
        return false;
    }

    out_rgba.resize(byte_size);
    std::memcpy(out_rgba.data(), mapped, byte_size);
    SDL_UnmapGPUTransferBuffer(dev, tb);
    SDL_ReleaseGPUTransferBuffer(dev, tb);
    return true;
}
} // namespace

void CRender::Screenshot(ScreenshotMode mode /*= SM_NORMAL*/, pcstr name /*= nullptr*/)
{
    switch (mode)
    {
    case SM_NORMAL:
    {
        SDL_GPUDevice* dev = HW.GetGpuDevice();
        SDL_GPUTexture* rt = Target ? Target->get_base_rt() : nullptr;
        if (!dev || !rt)
            break;

        const auto* meta = HW.FindTextureMeta(rt);
        const u32 w = meta ? meta->width : RDevice().dwWidth;
        const u32 h = meta ? meta->height : RDevice().dwHeight;

        const bool named = name && name[0];
        string_path buf{};
        if (named)
        {
            if (!MakeNamedScreenshotFile(buf, name))
            {
                Msg("! Invalid screenshot name [%s]: only a plain file name is allowed", name);
                break;
            }
        }
        else
        {
            string64 time;
            xr_sprintf(buf, sizeof(buf), "ss_%s_%s_(%s).jpg", Core.UserName, timestamp(time),
                       RHost().IsLevelLoaded() ? RHost().LevelName().c_str() : "mainmenu");
        }

        // Flush any queued work before downloading base RT.
        SDL_WaitForGPUIdle(dev);

        xr_vector<u8> rgba;
        if (!DownloadTextureRGBA8(dev, rt, w, h, rgba))
        {
            Log("! Failed to download SDL_GPU backbuffer for screenshot.");
            break;
        }

        xr_vector<u8> rgb(size_t(w) * h * 3u);
        for (size_t i = 0, n = size_t(w) * h; i < n; ++i)
        {
            rgb[i * 3 + 0] = rgba[i * 4 + 0];
            rgb[i * 3 + 1] = rgba[i * 4 + 1];
            rgb[i * 3 + 2] = rgba[i * 4 + 2];
        }

        IWriter* fs = FS.w_open("$screenshots$", buf);
        R_ASSERT(fs);
        Image img{w, h, rgb.data(), ImageDataFormat::RGB8};
        if (!img.SaveJPEG(*fs, 100, true))
            Log("! Failed to make a screenshot.");
        FS.w_close(fs);
        break;
    }

    case SM_FOR_GAMESAVE:
        break;

    default:
        VERIFY(!"CRender::Screenshot. This screenshot type is not supported for SDL_GPU.");
    }
}
} // namespace xray::render::RENDER_NAMESPACE
