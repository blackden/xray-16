#include "stdafx.h"
#pragma hdrstop

#include "shared/ResourceManager.h"
#include "render/RenderTypes.hpp"

namespace xray::render::RENDER_NAMESPACE
{
void resptrcode_texture::create(LPCSTR _name)
{
    _set(RImplementation.Resources->_CreateTexture(_name));
}

CTexture::CTexture()
{
    pSurface = nullptr;
    pBuffer = nullptr;
    pAVI = nullptr;
    pTheora = nullptr;
    desc = SDL_GPU_TEXTURETYPE_2D;
    desc_cache = nullptr;
    seqMSPF = 0;
    flags.MemoryUsage = 0;
    flags.bLoaded = false;
    flags.bUser = false;
    flags.seqCycles = FALSE;
    m_material = 1.0f;
    bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_load);
}

CTexture::~CTexture()
{
    Unload();
    if (RImplementation.Resources)
        RImplementation.Resources->_DeleteTexture(this);
}

void CTexture::surface_set(SDL_GPUTexture* surf)
{
    pSurface = surf;
    desc_cache = nullptr;
    if (surf)
    {
        if (const auto* meta = HW.FindTextureMeta(surf))
            desc = meta->type;
    }
}

SDL_GPUTexture* CTexture::surface_get() const
{
    return pSurface;
}

void CTexture::PostLoad()
{
    if (pTheora)
        bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_theora);
    else if (pAVI)
        bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_avi);
    else if (!seqDATA.empty())
        bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_seq);
    else
        bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_normal);
}

void CTexture::apply_load(CBackend& cmd_list, u32 dwStage)
{
    if (!flags.bLoaded)
        Load();
    else
        PostLoad();
    bind(cmd_list, dwStage);
}

void CTexture::apply_theora(CBackend& /*cmd_list*/, u32 /*dwStage*/)
{
    if (!pTheora || !pSurface)
        return;

    if (pTheora->Update(m_play_time != 0xFFFFFFFF ? m_play_time : RDevice().dwTimeContinual))
    {
        const u32 _w = pTheora->Width(true);
        const u32 _h = pTheora->Height(true);
        xr_vector<u8> staging(size_t(_w) * _h * 4u);
        int _pos = 0;
        pTheora->DecompressFrame(reinterpret_cast<u32*>(staging.data()), 0, _pos);
        HW.Tape().QueueTextureUpload(pSurface, _w, _h, 1, 0, 0, staging.data(), static_cast<u32>(staging.size()),
                                     false);
    }
}

void CTexture::apply_avi(CBackend& /*cmd_list*/, u32 /*dwStage*/) const {}

void CTexture::apply_seq(CBackend& /*cmd_list*/, u32 /*dwStage*/)
{
    if (seqDATA.empty())
        return;
    const u32 frame = RDevice().dwTimeContinual / std::max(1u, seqMSPF);
    const u32 frame_data = static_cast<u32>(seqDATA.size());
    if (flags.seqCycles)
    {
        const u32 frame_id = frame % (frame_data * 2);
        pSurface = (frame_id >= frame_data) ? seqDATA[frame_data - 1 - (frame_id % frame_data)] : seqDATA[frame_id];
    }
    else
    {
        pSurface = seqDATA[frame % frame_data];
    }
}

void CTexture::apply_normal(CBackend& /*cmd_list*/, u32 /*dwStage*/) const {}

void CTexture::Preload()
{
    m_bumpmap = RImplementation.Resources->m_textures_description.GetBumpName(cName);
    m_material = RImplementation.Resources->m_textures_description.GetMaterial(cName);
}

void CTexture::Load()
{
    flags.bLoaded = true;
    desc_cache = nullptr;
    if (pSurface)
    {
        PostLoad();
        return;
    }

    flags.bUser = false;
    flags.MemoryUsage = 0;
    if (nullptr == cName.c_str())
        return;
    if (0 == xr_stricmp(cName.c_str(), "$null"))
        return;
    if (0 == strncmp(cName.c_str(), "$user$", sizeof("$user$") - 1))
    {
        flags.bUser = true;
        return;
    }

    ZoneScoped;
    Preload();

    string_path fn;
    if (FS.exist(fn, "$game_textures$", cName.c_str(), ".ogm"))
    {
        pTheora = RHost().CreateVideoSource();
        m_play_time = 0xFFFFFFFF;

        if (!pTheora->Load(fn))
        {
            if (pTheora)
                RHost().DestroyVideoSource(pTheora);
            pTheora = nullptr;
            FATAL("Can't open video stream");
        }
        else
        {
            const u32 tex_w = pTheora->Width(false);
            const u32 tex_h = pTheora->Height(false);
            flags.MemoryUsage = pTheora->Width(true) * pTheora->Height(true) * 4;
            pTheora->Play(TRUE, RDevice().dwTimeContinual);

            SDL_GPUDevice* dev = HW.GetGpuDevice();
            if (dev && tex_w > 0 && tex_h > 0)
            {
                SDL_GPUTextureCreateInfo ci{};
                ci.type = SDL_GPU_TEXTURETYPE_2D;
                ci.format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
                ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
                ci.width = tex_w;
                ci.height = tex_h;
                ci.layer_count_or_depth = 1;
                ci.num_levels = 1;
                ci.sample_count = SDL_GPU_SAMPLECOUNT_1;

                pSurface = SDL_CreateGPUTexture(dev, &ci);
                if (pSurface)
                {
                    SDL_SetGPUTextureName(dev, pSurface, cName.c_str());
                    HW.RegisterTextureMeta(pSurface, SdlGpuTextureMeta{ci.format, ci.type, tex_w, tex_h, false});
                    desc = SDL_GPU_TEXTURETYPE_2D;
                    size_set(tex_w, tex_h);
                }
                else
                {
                    RHost().DestroyVideoSource(pTheora);
                    pTheora = nullptr;
                }
            }
        }
    }
    else if (FS.exist(fn, "$game_textures$", cName.c_str(), ".avi"))
    {
    }
    else if (FS.exist(fn, "$game_textures$", cName.c_str(), ".seq"))
    {
        string256 buffer;
        IReader* _fs = FS.r_open(fn);
        flags.seqCycles = FALSE;
        _fs->r_string(buffer, sizeof buffer);
        if (0 == xr_stricmp(buffer, "cycled"))
        {
            flags.seqCycles = TRUE;
            _fs->r_string(buffer, sizeof buffer);
        }
        const u32 fps = std::max(1, atoi(buffer));
        seqMSPF = 1000 / fps;

        while (!_fs->eof())
        {
            _fs->r_string(buffer, sizeof buffer);
            _Trim(buffer);
            if (buffer[0])
            {
                u32 mem = 0;
                SDL_GPUTexture* frame_tex =
                    RImplementation.texture_load(buffer, mem, desc, m_loaded_width, m_loaded_height);
                if (frame_tex)
                {
                    seqDATA.push_back(frame_tex);
                    flags.MemoryUsage += mem;
                }
            }
        }
        pSurface = nullptr;
        FS.r_close(_fs);
    }
    else
    {
        u32 mem = 0;
        pSurface = RImplementation.texture_load(cName.c_str(), mem, desc, m_loaded_width, m_loaded_height);
        if (pSurface)
            flags.MemoryUsage = mem;
    }

    PostLoad();
}

void CTexture::Unload()
{
    ZoneScoped;
    flags.bLoaded = FALSE;
    SDL_GPUDevice* dev = HW.GetGpuDevice();

    if (!seqDATA.empty())
    {
        for (SDL_GPUTexture* tex : seqDATA)
        {
            if (tex)
            {
                HW.UnregisterTextureMeta(tex);
                if (dev)
                    SDL_ReleaseGPUTexture(dev, tex);
            }
        }
        seqDATA.clear();
        pSurface = nullptr;
    }

    if (pSurface)
    {
        HW.UnregisterTextureMeta(pSurface);
        if (dev)
            SDL_ReleaseGPUTexture(dev, pSurface);
        pSurface = nullptr;
    }

    if (pTheora)
    {
        RHost().DestroyVideoSource(pTheora);
        pTheora = nullptr;
    }

    bind = fastdelegate::FastDelegate2<CBackend&, u32>(this, &CTexture::apply_load);
}

void CTexture::desc_update()
{
    desc_cache = pSurface;
    if (pSurface)
    {
        if (const auto* meta = HW.FindTextureMeta(pSurface))
        {
            m_width = meta->width;
            m_height = meta->height;
            return;
        }
    }
    m_width = m_loaded_width;
    m_height = m_loaded_height;
}

void CTexture::video_Play(BOOL looped, u32 _time)
{
    if (pTheora)
        pTheora->Play(looped, _time != 0xFFFFFFFF ? (m_play_time = _time) : RDevice().dwTimeContinual);
}

void CTexture::video_Pause(BOOL state) const
{
    if (pTheora)
        pTheora->Pause(state);
}

void CTexture::video_Stop() const
{
    if (pTheora)
        pTheora->Stop();
}

BOOL CTexture::video_IsPlaying() const
{
    return pTheora ? pTheora->IsPlaying() : FALSE;
}
} // namespace xray::render::RENDER_NAMESPACE
