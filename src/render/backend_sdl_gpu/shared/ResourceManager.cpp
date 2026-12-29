// TextureManager.cpp: implementation of the CResourceManager class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#pragma hdrstop

#include "xrCore/Threading/ParallelFor.hpp"

#include "ResourceManager.h"
#include "tss.h"
#include "Blender.h"
#include "Blender_Recorder.h"
#if defined(USE_SDL_GPU)
#include "SdlGpuTextureUtils.hpp"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>

namespace xray::render::RENDER_NAMESPACE
{
//	Already defined in Texture.cpp
void fix_texture_name(pstr fn);
/*
void fix_texture_name(LPSTR fn)
{
    LPSTR _ext = strext(fn);
    if (_ext &&
        (0==xr_stricmp(_ext, ".tga") ||
        0==xr_stricmp(_ext, ".dds") ||
        0==xr_stricmp(_ext, ".bmp") ||
        0==xr_stricmp(_ext, ".ogm")))
        *_ext = 0;
}
*/

//--------------------------------------------------------------------------------------------------------------
IBlender* CResourceManager::_GetBlender(LPCSTR Name)
{
    R_ASSERT(Name && Name[0]);

    pstr N = pstr(Name);
    map_Blender::iterator I = m_blenders.find(N);

    if (I == m_blenders.end())
    {
        Msg("! Shader '%s' not found in library.", Name);
        return nullptr;
    }

    return I->second;
}

IBlender* CResourceManager::_FindBlender(LPCSTR Name)
{
    if (!(Name && Name[0]))
        return nullptr;

    pstr N = pstr(Name);
    map_Blender::iterator I = m_blenders.find(N);
    if (I == m_blenders.end())
        return nullptr;
    else
        return I->second;
}

void CResourceManager::ED_UpdateBlender(LPCSTR Name, IBlender* data)
{
    pstr N = pstr(Name);
    map_Blender::iterator I = m_blenders.find(N);
    if (I != m_blenders.end())
    {
        R_ASSERT(data->getDescription().CLS == I->second->getDescription().CLS);
        xr_delete(I->second);
        I->second = data;
    }
    else
    {
        m_blenders.emplace(xr_strdup(Name), data);
    }
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
void CResourceManager::_ParseList(sh_list& dest, LPCSTR names)
{
    if (nullptr == names || 0 == names[0])
        names = "$null";

    dest.clear();
    char* P = (char*)names;
    svector<char, 128> N;

    while (*P)
    {
        if (*P == ',')
        {
            // flush
            N.push_back(0);
            xr_strlwr(N.begin());

            fix_texture_name(N.begin());
            //. andy			if (strext(N.begin())) *strext(N.begin())=0;
            dest.push_back(N.begin());
            N.clear();
        }
        else
        {
            N.push_back(*P);
        }
        P++;
    }
    if (N.size())
    {
        // flush
        N.push_back(0);
        xr_strlwr(N.begin());

        fix_texture_name(N.begin());
        //. andy		if (strext(N.begin())) *strext(N.begin())=0;
        dest.push_back(N.begin());
    }
}

ShaderElement* CResourceManager::_CreateElement(ShaderElement&& S)
{
    if (S.passes.empty())
        return nullptr;

    // Search equal in shaders array
    for (ShaderElement* elem : v_elements)
        if (S.equal(*elem))
            return elem;

    // Create _new_ entry
    ShaderElement* N = v_elements.emplace_back(xr_new<ShaderElement>(std::move(S)));
    N->dwFlags |= xr_resource_flagged::RF_REGISTERED;
    return N;
}

void CResourceManager::_DeleteElement(const ShaderElement* S)
{
    if (0 == (S->dwFlags & xr_resource_flagged::RF_REGISTERED))
        return;
    if (reclaim(v_elements, S))
        return;
    Msg("! ERROR: Failed to find compiled 'shader-element'");
}

Shader* CResourceManager::_cpp_Create(IBlender* B, LPCSTR s_shader, LPCSTR s_textures, LPCSTR s_constants,
                                      LPCSTR s_matrices)
{
    CBlender_Compile C;
    Shader S;

    //.
    // if (strstr(s_shader,"transparent"))	__asm int 3;

    // Access to template
    C.BT = B;
    C.bFFP = RImplementation.o.ffp;
    C.bDetail = FALSE;
#ifdef _EDITOR
    if (!C.BT)
    {
        ELog.Msg(mtError, "Can't find shader '%s'", s_shader);
        return 0;
    }
    C.bFFP = true;
#else
    UNUSED(s_shader);
#endif

    // Parse names
    _ParseList(C.L_textures, s_textures);
    _ParseList(C.L_constants, s_constants);
    _ParseList(C.L_matrices, s_matrices);

    // Compile element	(LOD0 - HQ)
    {
        C.iElement = SE_R1_NORMAL_HQ;
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_NORMAL_HQ] = _CreateElement(std::move(E));
    }

    // Compile element	(LOD1)
    {
        C.iElement = SE_R1_NORMAL_LQ;
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_NORMAL_LQ] = _CreateElement(std::move(E));
    }

    // Compile element
    {
        C.iElement = SE_R1_LPOINT;
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_LPOINT] = _CreateElement(std::move(E));
    }

    // Compile element
    {
        C.iElement = SE_R1_LSPOT;
        C.bDetail = m_textures_description.GetDetailTexture(C.L_textures[0], C.detail_texture, C.detail_scaler);
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_LSPOT] = _CreateElement(std::move(E));
    }

    // Compile element
    {
        C.iElement = SE_R1_LMODELS;
        C.bDetail = TRUE; //.$$$ HACK :)
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[SE_R1_LMODELS] = _CreateElement(std::move(E));
    }

    // Compile element
    {
        C.iElement = 5;
        C.bDetail = FALSE;
        ShaderElement E;
        C._cpp_Compile(&E);
        S.E[5] = _CreateElement(std::move(E));
    }

    // Search equal in shaders array
    for (u32 it = 0; it < v_shaders.size(); it++)
        if (S.equal(v_shaders[it]))
            return v_shaders[it];

    // Create _new_ entry
    Shader* N = v_shaders.emplace_back(xr_new<Shader>(std::move(S)));
    N->dwFlags |= xr_resource_flagged::RF_REGISTERED;
    return N;
}

Shader* CResourceManager::_cpp_Create(LPCSTR s_shader, LPCSTR s_textures, LPCSTR s_constants, LPCSTR s_matrices)
{
    IBlender* pBlender = _GetBlender(s_shader ? s_shader : "null");
    if (!pBlender)
        return nullptr;
    return _cpp_Create(pBlender, s_shader, s_textures, s_constants, s_matrices);
}

IReader* open_shader(pcstr shader)
{
    string_path shaderPath;

    FS.update_path(shaderPath, "$game_shaders$", RImplementation.getShaderPath());
    xr_strcat(shaderPath, shader);

    return FS.r_open(shaderPath);
}

void CResourceManager::CompatibilityCheck()
{
    ZoneScoped;

    // Check Shoker HQ Geometry Fix support
    {
        IReader* skinh = open_shader("skin.h");
        R_ASSERT3(skinh, "Can't open shader", "skin.h");
        xr_string str(static_cast<pcstr>(skinh->pointer()), skinh->length());

        bool hq_skinning = true;
        // search for (12.f / 32768.f)
        const auto check = [&](cpcstr searchBegin, cpcstr searchEnd) -> bool
        {
            cpcstr begin = strstr(str.c_str(), searchBegin);
            if (!begin)
                return false;

            cpcstr end = strstr(begin, searchEnd);
            if (!end)
                return false;

            str.assign(begin, end);
            pcstr ptr = str.data();

            if ((ptr = strstr(ptr, "12."))) // 12.f or 12.0
            {
                if ((ptr = strstr(ptr, "/")))  // /
                    if (strstr(ptr, "32768.")) // 32768.f or 32768.0
                    {
                        hq_skinning = false; // found
                        return true;
                    }
            }
            return false;
        };
        if (!check("u_position", "sbones_array"))
        {
            check("skinning_pos", "skinning_0");
        }
        RImplementation.m_hq_skinning = hq_skinning;
        FS.r_close(skinh);
    }
}

Shader* CResourceManager::Create(IBlender* B, LPCSTR s_shader, LPCSTR s_textures, LPCSTR s_constants, LPCSTR s_matrices)
{
    return _cpp_Create(B, s_shader, s_textures, s_constants, s_matrices);
}

Shader* CResourceManager::Create(LPCSTR s_shader, LPCSTR s_textures, LPCSTR s_constants, LPCSTR s_matrices)
{
#if defined(USE_DX9)
    const bool useCppBlender = RImplementation.o.ffp && _GetBlender(s_shader);
    if (!useCppBlender && _lua_HasShader(s_shader))
        return _lua_Create(s_shader, s_textures);
    return _cpp_Create(s_shader, s_textures, s_constants, s_matrices);
#else // TODO: DX11: When all shaders are ready switch to common path
    if (_lua_HasShader(s_shader))
        return _lua_Create(s_shader, s_textures);
    else
    {
        Shader* pShader = _cpp_Create(s_shader, s_textures, s_constants, s_matrices);
        if (pShader)
            return pShader;
        else
        {
            if (_lua_HasShader("stub_default"))
                return _lua_Create("stub_default", s_textures);
            else
            {
                FATAL("Can't find stub_default.s");
                return 0;
            }
        }
    }
#endif
}

void CResourceManager::Delete(const Shader* S)
{
    if (0 == (S->dwFlags & xr_resource_flagged::RF_REGISTERED))
        return;
    if (reclaim(v_shaders, S))
        return;
    Msg("! ERROR: Failed to find complete shader");
}

void CResourceManager::DeferredUpload()
{
    if (!RDevice().b_is_Ready)
        return;

    ZoneScoped;

#if defined(USE_SDL_GPU)
    SDL_GPUDevice* dev = HW.GetGpuDevice();
    if (!dev)
    {
        for (auto& texture : m_textures)
            texture.second->Load();
        return;
    }

    const SdlGpuTextureUtils::TextureDecodeConfig cfg = SdlGpuTextureUtils::BuildTextureDecodeConfig(dev);

    xr_vector<CTexture*> main_thread_targets;
    xr_vector<CTexture*> seq_targets;
    xr_vector<CTexture*> dds_targets;
    dds_targets.reserve(m_textures.size());

    for (auto& entry : m_textures)
    {
        CTexture* T = entry.second;
        if (!T || T->flags.bLoaded)
            continue;

        if (T->surface_get() != nullptr)
        {
            T->Load();
            continue;
        }

        if (nullptr == T->cName.c_str() || 0 == xr_stricmp(T->cName.c_str(), "$null") ||
            0 == strncmp(T->cName.c_str(), "$user$", sizeof("$user$") - 1))
        {
            T->Load();
            continue;
        }

        T->Preload();

        string_path fn;
        if (FS.exist(fn, "$game_textures$", T->cName.c_str(), ".ogm") ||
            FS.exist(fn, "$game_textures$", T->cName.c_str(), ".avi"))
        {
            main_thread_targets.push_back(T);
        }
        else if (FS.exist(fn, "$game_textures$", T->cName.c_str(), ".seq"))
        {
            seq_targets.push_back(T);
        }
        else
        {
            dds_targets.push_back(T);
        }
    }

    for (CTexture* T : main_thread_targets)
        T->Load();

    if (seq_targets.empty() && dds_targets.empty())
        return;

    double total_cpu_ms = 0.0;
    double total_gpu_ms = 0.0;
    u32 uploaded_count = 0;

    {
        const auto batch_start = std::chrono::steady_clock::now();
        HW.Tape().BeginUploadBatch();
        for (CTexture* T : seq_targets)
        {
            T->Load();
            if (T->flags.MemoryUsage > 0)
                ++uploaded_count;
        }
        total_gpu_ms +=
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - batch_start).count();
    }

    constexpr size_t kTextureWaveSize = 64;
    const bool use_mt = (g_engine_host && g_engine_host->IsMtJobSystemEnabled() && TaskScheduler &&
                         TaskScheduler->GetWorkersCount() > 1);

    for (size_t offset = 0; offset < dds_targets.size(); offset += kTextureWaveSize)
    {
        const size_t wave_count = std::min(kTextureWaveSize, dds_targets.size() - offset);
        xr_vector<SdlGpuTextureUtils::PreparedTextureCpu> prepared(wave_count);

        const auto cpu_start = std::chrono::steady_clock::now();
        if (use_mt && wave_count > 1)
        {
            xr_parallel_for(TaskRange<size_t>(0, wave_count, 1),
                            [&](const TaskRange<size_t>& range)
                            {
                                for (size_t i = range.begin(); i != range.end(); ++i)
                                {
                                    prepared[i] = SdlGpuTextureUtils::PrepareTextureCpu(
                                        dds_targets[offset + i]->cName.c_str(), cfg);
                                }
                            });
        }
        else
        {
            for (size_t i = 0; i < wave_count; ++i)
            {
                prepared[i] = SdlGpuTextureUtils::PrepareTextureCpu(dds_targets[offset + i]->cName.c_str(), cfg);
            }
        }
        total_cpu_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpu_start).count();

        const auto gpu_start = std::chrono::steady_clock::now();
        for (size_t i = 0; i < wave_count; ++i)
        {
            CTexture* T = dds_targets[offset + i];
            u32 mem = 0;
            SDL_GPUTextureType desc = SDL_GPU_TEXTURETYPE_2D;
            u32 w = 0;
            u32 h = 0;
            SDL_GPUTexture* pTexture = SdlGpuTextureUtils::UploadPreparedTextureGpu(prepared[i], mem, desc, w, h);

            T->flags.bLoaded = true;
            T->flags.bUser = false;
            if (pTexture)
            {
                T->flags.MemoryUsage = mem;
                T->size_set(w, h);
                T->surface_set(pTexture);
                ++uploaded_count;
            }
            else
            {
                T->surface_set(nullptr);
                T->size_set(0, 0);
                T->flags.MemoryUsage = 0;
            }
            T->PostLoad();
        }
        prepared.clear();
        prepared.shrink_to_fit();
        total_gpu_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - gpu_start).count();
    }

    {
        const auto end_start = std::chrono::steady_clock::now();
        HW.Tape().EndUploadBatch();
        total_gpu_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - end_start).count();
    }

    HW.RecordDeferredUploadStats(total_cpu_ms, total_gpu_ms, uploaded_count);
#elif defined(USE_OGL)
    for (auto& texture : m_textures)
        texture.second->Load();
#else
#error No graphics API selected or enabled!
#endif
}

void CResourceManager::DeferredUnload()
{
    if (!RDevice().b_is_Ready)
        return;

    ZoneScoped;

#if defined(USE_OGL) || defined(USE_SDL_GPU) // XXX: OGL: Set additional contexts for all worker threads?
    for (auto& texture : m_textures)
        texture.second->Unload();
#else
#error No graphics API selected or enabled!
#endif
}

#ifdef _EDITOR
void CResourceManager::ED_UpdateTextures(AStringVec* names)
{
    // 1. Unload
    if (names)
    {
        for (u32 nid = 0; nid < names->size(); nid++)
        {
            map_TextureIt I = m_textures.find((*names)[nid].c_str());
            if (I != m_textures.end())
                I->second->Unload();
        }
    }
    else
    {
        for (map_TextureIt t = m_textures.begin(); t != m_textures.end(); t++)
            t->second->Unload();
    }

    // 2. Load
    // DeferredUpload	();
}
#endif

void CResourceManager::_GetMemoryUsage(u32& m_base, u32& c_base, u32& m_lmaps, u32& c_lmaps)
{
    m_base = c_base = m_lmaps = c_lmaps = 0;

    map_Texture::iterator I = m_textures.begin();
    map_Texture::iterator E = m_textures.end();
    for (; I != E; ++I)
    {
        u32 m = I->second->flags.MemoryUsage;
        if (strstr(I->first, "lmap"))
        {
            c_lmaps++;
            m_lmaps += m;
        }
        else
        {
            c_base++;
            m_base += m;
        }
    }
}
void CResourceManager::_DumpMemoryUsage()
{
    xr_multimap<u32, std::pair<u32, shared_str>> mtex;

    // sort
    {
        map_Texture::iterator I = m_textures.begin();
        map_Texture::iterator E = m_textures.end();
        for (; I != E; ++I)
        {
            u32 m = I->second->flags.MemoryUsage;
            shared_str n = I->second->cName;
            mtex.emplace(m, std::make_pair(I->second->ref_count.load(), n));
        }
    }

    // dump
    {
        xr_multimap<u32, std::pair<u32, shared_str>>::iterator I = mtex.begin();
        xr_multimap<u32, std::pair<u32, shared_str>>::iterator E = mtex.end();
        for (; I != E; ++I)
            Msg("* %4.1f : [%4d] %s", float(I->first) / 1024.f, I->second.first, I->second.second.c_str());
    }
}

void CResourceManager::Evict()
{
    // TODO: DX11: check if we really need this method
}

#if defined(USE_SDL_GPU)
bool VerifyDeferredUploadAndReadback(const xr_vector<pcstr>& tex_names, pcstr readback_tex_name,
                                     std::array<uint8_t, 4>& out_rgba, RenderLoadStats& out_stats)
{
    if (!RImplementation.Resources || !HW.GetGpuDevice())
        return false;

    RImplementation.Resources->DeferredLoad(TRUE);

    xr_vector<ref_texture> refs;
    refs.reserve(tex_names.size() + 2);
    for (pcstr name : tex_names)
    {
        ref_texture t;
        t.create(name);
        if (!t || t->flags.bLoaded)
            return false;
        refs.push_back(t);
    }

    ref_texture user_tex;
    user_tex.create("$user$deferred_test");
    if (!user_tex || user_tex->flags.bLoaded)
        return false;
    refs.push_back(user_tex);

    ref_texture missing_tex;
    missing_tex.create("missing_deferred_tex_xyz");
    if (!missing_tex || missing_tex->flags.bLoaded)
        return false;
    refs.push_back(missing_tex);

    RImplementation.ResetLoadStats();
    RImplementation.ResourcesDeferredUpload();
    out_stats = RImplementation.GetLoadStats();

    for (const auto& t : refs)
    {
        if (!t->flags.bLoaded)
            return false;
    }
    if (!user_tex->isUser())
        return false;
    if (missing_tex->flags.MemoryUsage != 0)
        return false;

    CTexture* target_tex = RImplementation.Resources->_CreateTexture(readback_tex_name);
    if (!target_tex || !target_tex->surface_get())
        return false;
    if (target_tex->get_Width() == 0 || target_tex->get_Height() == 0)
        return false;

    // Reload probe: DeferredUnload() -> second DeferredUpload() restores surfaces and upload stats.
    RImplementation.Resources->DeferredUnload();
    for (const auto& t : refs)
    {
        if (t->flags.bLoaded || t->surface_get() != nullptr)
            return false;
    }

    RImplementation.ResetLoadStats();
    RImplementation.ResourcesDeferredUpload();
    const RenderLoadStats reload_stats = RImplementation.GetLoadStats();
    if (reload_stats.textures_uploaded != out_stats.textures_uploaded)
        return false;
    for (const auto& t : refs)
    {
        if (!t->flags.bLoaded)
            return false;
    }
    if (!user_tex->isUser() || missing_tex->flags.MemoryUsage != 0)
        return false;
    if (!target_tex->surface_get() || target_tex->get_Width() == 0 || target_tex->get_Height() == 0)
        return false;

    SDL_GPUDevice* dev = HW.GetGpuDevice();
    SDL_GPUTexture* gpu_tex = target_tex->surface_get();

    const char* vs_src = R"(#version 450
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 0) out vec2 v_uv;
void main() {
    gl_Position = vec4(a_pos, 0.0, 1.0);
    v_uv = a_uv;
}
)";
    const char* ps_src = R"(#version 450
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 SV_Target0;
layout(set = 2, binding = 0) uniform sampler2D s_tex;
void main() {
    SV_Target0 = texture(s_tex, v_uv);
}
)";

    shader_compiler::CompileOptions copts;
    copts.target = HW.CompilerTargetFormat();
    copts.enable_disk_cache = false;
    const auto vs_res =
        HW.Compiler().CompileSource("deferred_rb.vs", vs_src, shader_compiler::ShaderStage::Vertex, copts);
    const auto ps_res =
        HW.Compiler().CompileSource("deferred_rb.ps", ps_src, shader_compiler::ShaderStage::Pixel, copts);
    if (!vs_res.ok || !ps_res.ok)
        return false;

    auto make_shader = [&](const shader_compiler::CompiledShader& cs, SDL_GPUShaderStage stage) -> SDL_GPUShader*
    {
        SDL_GPUShaderCreateInfo sci{};
        sci.code = cs.bytecode.data();
        sci.code_size = cs.bytecode.size();
        sci.entrypoint = cs.entry_point.c_str();
        sci.format =
            (cs.format == shader_compiler::TargetFormat::MSL) ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV;
        sci.stage = stage;
        sci.num_samplers = static_cast<Uint32>(cs.samplers.size());
        sci.num_uniform_buffers = cs.has_uniform_buffer ? 1u : 0u;
        return SDL_CreateGPUShader(dev, &sci);
    };

    SDL_GPUShader* vs_gpu = make_shader(vs_res.shader, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* ps_gpu = make_shader(ps_res.shader, SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (!vs_gpu || !ps_gpu)
    {
        if (vs_gpu)
            SDL_ReleaseGPUShader(dev, vs_gpu);
        if (ps_gpu)
            SDL_ReleaseGPUShader(dev, ps_gpu);
        return false;
    }

    auto vs_meta = std::make_unique<SdlGpuCompiledStage>();
    vs_meta->gpu_shader = vs_gpu;
    vs_meta->metadata = vs_res.shader;
    vs_meta->logical_name = "deferred_rb.vs";

    auto ps_meta = std::make_unique<SdlGpuCompiledStage>();
    ps_meta->gpu_shader = ps_gpu;
    ps_meta->metadata = ps_res.shader;
    ps_meta->logical_name = "deferred_rb.ps";

    constexpr u32 kRtDim = 16u;
    SDL_GPUTextureCreateInfo rt_ci{};
    rt_ci.type = SDL_GPU_TEXTURETYPE_2D;
    rt_ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    rt_ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    rt_ci.width = kRtDim;
    rt_ci.height = kRtDim;
    rt_ci.layer_count_or_depth = 1;
    rt_ci.num_levels = 1;
    rt_ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    SDL_GPUTexture* rt_tex = SDL_CreateGPUTexture(dev, &rt_ci);

    SDL_GPUSamplerCreateInfo smp_ci{};
    smp_ci.min_filter = SDL_GPU_FILTER_NEAREST;
    smp_ci.mag_filter = SDL_GPU_FILTER_NEAREST;
    smp_ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    smp_ci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_ci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    SDL_GPUSampler* smp = SDL_CreateGPUSampler(dev, &smp_ci);

    struct QuadVert
    {
        float x, y, u, v;
    };
    const std::array<QuadVert, 3> tri = {{{-1.f, -1.f, 0.5f, 0.5f}, {3.f, -1.f, 0.5f, 0.5f}, {-1.f, 3.f, 0.5f, 0.5f}}};
    SDL_GPUBufferCreateInfo vb_ci{};
    vb_ci.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vb_ci.size = static_cast<Uint32>(sizeof(tri));
    SDL_GPUBuffer* vb = SDL_CreateGPUBuffer(dev, &vb_ci);

    SdlGpuPsoDesc pso_desc{};
    pso_desc.vertex_shader = vs_meta.get();
    pso_desc.fragment_shader = ps_meta.get();
    pso_desc.vertex_buffers.push_back(
        SDL_GPUVertexBufferDescription{0, static_cast<Uint32>(sizeof(QuadVert)), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
    pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0});
    pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 8});
    pso_desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pso_desc.rasterizer_state = MakeDefaultRasterizerState();
    pso_desc.multisample_state = MakeDefaultMultisampleState();
    pso_desc.depth_stencil_state = MakeDefaultDepthStencilState(false, false);
    pso_desc.color_targets.push_back(MakeDefaultColorTargetDesc(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));
    SDL_GPUGraphicsPipeline* pso = HW.PsoCache().GetOrCreate(pso_desc, nullptr);

    bool ok = (rt_tex && smp && vb && pso);
    if (ok)
    {
        HW.Tape().QueueBufferUpload(vb, 0, tri.data(), static_cast<uint32_t>(sizeof(tri)), false);

        HW.Tape().BeginFrame();
        SdlGpuPassTargetKey key{};
        key.color[0] = rt_tex;
        key.target_w = kRtDim;
        key.target_h = kRtDim;
        HW.Tape().RecordClearRT(rt_tex, SDL_FColor{0.f, 0.f, 0.f, 0.f});

        SdlGpuDrawRecord dc{};
        dc.pipeline = pso;
        dc.viewport = SDL_GPUViewport{0.f, 0.f, float(kRtDim), float(kRtDim), 0.f, 1.f};
        dc.vb = vb;
        dc.vertex_count = 3;
        const SDL_GPUTextureSamplerBinding bind{gpu_tex, smp};
        HW.Tape().RecordDraw(key, dc, nullptr, 0, false, nullptr, 0, false, nullptr, 0, &bind, 1);
        ok = HW.Tape().Flush(nullptr, false, nullptr, 0, 0, nullptr);
    }

    if (ok)
    {
        SDL_GPUTransferBufferCreateInfo tb_ci{};
        tb_ci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        tb_ci.size = kRtDim * kRtDim * 4u;
        SDL_GPUTransferBuffer* dl = SDL_CreateGPUTransferBuffer(dev, &tb_ci);
        SDL_GPUCommandBuffer* cmd = dl ? SDL_AcquireGPUCommandBuffer(dev) : nullptr;
        if (cmd)
        {
            if (SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd))
            {
                SDL_GPUTextureRegion src{};
                src.texture = rt_tex;
                src.w = kRtDim;
                src.h = kRtDim;
                src.d = 1;
                SDL_GPUTextureTransferInfo dst{};
                dst.transfer_buffer = dl;
                SDL_DownloadFromGPUTexture(copy, &src, &dst);
                SDL_EndGPUCopyPass(copy);
            }
            if (SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd))
            {
                SDL_WaitForGPUFences(dev, true, &fence, 1);
                SDL_ReleaseGPUFence(dev, fence);
            }
            if (const auto* mapped = static_cast<const uint8_t*>(SDL_MapGPUTransferBuffer(dev, dl, false)))
            {
                const size_t idx = (size_t(kRtDim / 2) * kRtDim + (kRtDim / 2)) * 4u;
                out_rgba = {mapped[idx + 0], mapped[idx + 1], mapped[idx + 2], mapped[idx + 3]};
                SDL_UnmapGPUTransferBuffer(dev, dl);
            }
            else
            {
                ok = false;
            }
        }
        else
        {
            ok = false;
        }
        if (dl)
            SDL_ReleaseGPUTransferBuffer(dev, dl);
    }

    SDL_WaitForGPUIdle(dev);
    HW.PsoCache().Clear();
    if (vb)
        SDL_ReleaseGPUBuffer(dev, vb);
    if (smp)
        SDL_ReleaseGPUSampler(dev, smp);
    if (rt_tex)
        SDL_ReleaseGPUTexture(dev, rt_tex);
    SDL_ReleaseGPUShader(dev, ps_gpu);
    SDL_ReleaseGPUShader(dev, vs_gpu);

    refs.clear();
    RImplementation.Resources->DeferredUnload();
    return ok;
}
#endif
/*
BOOL	CResourceManager::_GetDetailTexture(LPCSTR Name,LPCSTR& T, R_constant_setup* &CS)
{
    LPSTR N = LPSTR(Name);
    map_TD::iterator I = m_td.find	(N);
    if (I!=m_td.end())
    {
        T	= I->second.T;
        CS	= I->second.cs;
        return TRUE;
    } else {
        return FALSE;
    }
}*/
} // namespace xray::render::RENDER_NAMESPACE
