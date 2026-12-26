#include "stdafx.h"

#include "render/backend_sdl_gpu/SdlGpuBackend.hpp"
#include "shared/dxImGuiRender.h"
#include "render/RenderDebug.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace xray::render
{
namespace
{
SDL_GPUBufferUsageFlags ToSdlBufferUsage(RenderBufferKind kind) noexcept
{
    switch (kind)
    {
    case RenderBufferKind::Index:
        return SDL_GPU_BUFFERUSAGE_INDEX;
    case RenderBufferKind::Vertex:
    default:
        return SDL_GPU_BUFFERUSAGE_VERTEX;
    }
}

bool UploadToGpuBuffer(SDL_GPUDevice* device, SDL_GPUBuffer* dst_buffer, uint32_t offset, uint32_t size_bytes,
                       const void* data, bool cycle)
{
    if (!device || !dst_buffer || !data || size_bytes == 0)
        return false;

    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = std::max<uint32_t>(size_bytes, 4u);

    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &tb_info);
    if (!transfer)
    {
        Msg("! [sdl][gpu][error]: SDL_CreateGPUTransferBuffer(upload) failed: %s", SDL_GetError());
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
    if (!mapped)
    {
        Msg("! [sdl][gpu][error]: SDL_MapGPUTransferBuffer(upload) failed: %s", SDL_GetError());
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return false;
    }
    std::memcpy(mapped, data, size_bytes);
    SDL_UnmapGPUTransferBuffer(device, transfer);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
    if (!cmd)
    {
        Msg("! [sdl][gpu][error]: SDL_AcquireGPUCommandBuffer(buffer upload) failed: %s", SDL_GetError());
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return false;
    }

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (!copy)
    {
        SDL_CancelGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return false;
    }

    const SDL_GPUTransferBufferLocation src{transfer, 0};
    const SDL_GPUBufferRegion dst{dst_buffer, offset, size_bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, cycle);
    SDL_EndGPUCopyPass(copy);

    const bool ok = SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    if (!ok)
        Msg("! [sdl][gpu][error]: SDL_SubmitGPUCommandBuffer(buffer upload) failed: %s", SDL_GetError());
    return ok;
}
} // namespace

RenderBackendSdlGpu::~RenderBackendSdlGpu()
{
    Destroy();
}

bool RenderBackendSdlGpu::Create(const RenderInitDesc& desc)
{
    if (IsCreated() || desc.width == 0 || desc.height == 0)
        return false;

    auto* window = static_cast<SDL_Window*>(desc.native_window);
    if (!m_hw.CreateDevice(window))
        return false;

    m_width = desc.width;
    m_height = desc.height;
    m_vsync = desc.vsync;
    m_in_frame = false;
    m_frame_cmd = nullptr;
    UpdateSwapchainPresentMode();

    m_tape.Initialize(m_hw.GpuDevice());
    m_shader_cache.Initialize(m_hw.GpuDevice(), m_hw.CompilerTargetFormat());
    m_pso_cache.Initialize(m_hw.GpuDevice());

    if (!CreateBackbufferTargets(m_width, m_height))
    {
        Destroy();
        return false;
    }

    return true;
}

void RenderBackendSdlGpu::Destroy()
{
    if (m_in_frame && m_frame_cmd)
    {
        SDL_CancelGPUCommandBuffer(m_frame_cmd);
        m_frame_cmd = nullptr;
        m_in_frame = false;
    }

    if (m_hw.GpuDevice())
        SDL_WaitForGPUIdle(m_hw.GpuDevice());

    DestroyBackbufferTargets();
    ReleaseAllResources();
    m_pso_cache.Shutdown();
    m_shader_cache.Shutdown();
    m_tape.Shutdown();
    m_hw.DestroyDevice();

    m_width = 0;
    m_height = 0;
    m_in_frame = false;
    m_frame_cmd = nullptr;
}

bool RenderBackendSdlGpu::Reset(uint32_t width, uint32_t height)
{
    if (!IsCreated() || width == 0 || height == 0 || m_in_frame)
        return false;

    SDL_WaitForGPUIdle(m_hw.GpuDevice());
    DestroyBackbufferTargets();
    if (!CreateBackbufferTargets(width, height))
        return false;

    m_width = width;
    m_height = height;
    return true;
}

bool RenderBackendSdlGpu::BeginFrame()
{
    if (!IsCreated() || m_in_frame)
        return false;

    m_frame_cmd = SDL_AcquireGPUCommandBuffer(m_hw.GpuDevice());
    if (!m_frame_cmd)
    {
        Msg("! [sdl][gpu][error]: SDL_AcquireGPUCommandBuffer failed: %s", SDL_GetError());
        return false;
    }

    m_in_frame = true;
    return true;
}

void RenderBackendSdlGpu::EndFrame()
{
    if (!m_in_frame)
        return;

    if (m_frame_cmd)
    {
        if (!SDL_SubmitGPUCommandBuffer(m_frame_cmd))
            Msg("! [sdl][gpu][error]: SDL_SubmitGPUCommandBuffer failed: %s", SDL_GetError());
        m_frame_cmd = nullptr;
    }
    m_in_frame = false;
}

void RenderBackendSdlGpu::Present(uint32_t src_width, uint32_t src_height)
{
    if (!IsCreated() || m_in_frame)
        return;

    if (!m_hw.HasClaimedWindow() || !m_hw.Window())
    {
        ++m_presented_frames;
        return;
    }

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_hw.GpuDevice());
    if (!cmd)
    {
        Msg("! [sdl][gpu][error]: SDL_AcquireGPUCommandBuffer(Present) failed: %s", SDL_GetError());
        return;
    }

    SDL_GPUTexture* swapchain_tex = nullptr;
    Uint32 sw_w = 0;
    Uint32 sw_h = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_hw.Window(), &swapchain_tex, &sw_w, &sw_h))
    {
        Msg("! [sdl][gpu][error]: SDL_WaitAndAcquireGPUSwapchainTexture failed: %s", SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd);
        return;
    }

    if (swapchain_tex && sw_w > 0 && sw_h > 0)
    {
        if (SDL_GPUTexture* src_tex = GetGPUTexture(m_backbuffer_color))
        {
            const uint32_t blit_w = (src_width > 0) ? std::min(src_width, m_width) : m_width;
            const uint32_t blit_h = (src_height > 0) ? std::min(src_height, m_height) : m_height;

            SDL_GPUBlitInfo blit{};
            blit.source.texture = src_tex;
            blit.source.w = blit_w;
            blit.source.h = blit_h;
            blit.destination.texture = swapchain_tex;
            blit.destination.w = sw_w;
            blit.destination.h = sw_h;
            blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
            blit.flip_mode = SDL_FLIP_VERTICAL;
            blit.filter = (blit_w == sw_w && blit_h == sw_h) ? SDL_GPU_FILTER_NEAREST : SDL_GPU_FILTER_LINEAR;
            SDL_BlitGPUTexture(cmd, &blit);
        }
    }

    if (!SDL_SubmitGPUCommandBuffer(cmd))
        Msg("! [sdl][gpu][error]: SDL_SubmitGPUCommandBuffer(Present) failed: %s", SDL_GetError());
    ++m_presented_frames;
}

void RenderBackendSdlGpu::Clear(const RenderClearDesc& desc)
{
    if (!IsCreated() || !m_in_frame || !m_frame_cmd)
        return;

    SDL_GPUTexture* color_tex = GetGPUTexture(m_backbuffer_color);
    SDL_GPUTexture* depth_tex = GetGPUTexture(m_backbuffer_depth);
    if (!color_tex && !depth_tex)
        return;

    SDL_GPUColorTargetInfo color_info{};
    if (color_tex)
    {
        color_info.texture = color_tex;
        color_info.load_op = desc.clear_color ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        color_info.store_op = SDL_GPU_STOREOP_STORE;
        color_info.clear_color = SDL_FColor{desc.color.r, desc.color.g, desc.color.b, desc.color.a};
    }

    SDL_GPUDepthStencilTargetInfo depth_info{};
    if (depth_tex)
    {
        depth_info.texture = depth_tex;
        depth_info.clear_depth = desc.depth;
        depth_info.clear_stencil = desc.stencil;
        depth_info.load_op = desc.clear_depth ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        depth_info.store_op = SDL_GPU_STOREOP_STORE;
        depth_info.stencil_load_op = desc.clear_stencil ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        depth_info.stencil_store_op = SDL_GPU_STOREOP_STORE;
    }

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(m_frame_cmd, color_tex ? &color_info : nullptr,
                                                     color_tex ? 1u : 0u, depth_tex ? &depth_info : nullptr);
    if (pass)
        SDL_EndGPURenderPass(pass);
}

void RenderBackendSdlGpu::UpdateSwapchainPresentMode()
{
    m_hw.UpdateSwapchainPresentMode(m_vsync);
}

void RenderBackendSdlGpu::OnFrame()
{
    ++m_ticks;
}

void RenderBackendSdlGpu::SetColorGrading(float gamma, float brightness, float contrast, const Fcolor& balance)
{
    m_grading = ColorGrading{gamma, brightness, contrast, balance};
}

RenderHandle RenderBackendSdlGpu::CreateBuffer(RenderBufferKind kind, uint32_t size_bytes, const void* initial_data)
{
    if (!IsCreated() || size_bytes == 0)
        return INVALID_RENDER_HANDLE;

    BufferRecord rec{};
    rec.kind = kind;
    rec.size = size_bytes;

    if (kind == RenderBufferKind::Constant)
    {
        rec.constant_data.assign(size_bytes, uint8_t{0});
        if (initial_data)
            std::memcpy(rec.constant_data.data(), initial_data, size_bytes);
    }
    else
    {
        SDL_GPUBufferCreateInfo info{};
        info.usage = ToSdlBufferUsage(kind);
        info.size = size_bytes;

        rec.gpu_buffer = SDL_CreateGPUBuffer(m_hw.GpuDevice(), &info);
        if (!rec.gpu_buffer)
        {
            Msg("! [sdl][gpu][error]: SDL_CreateGPUBuffer failed: %s", SDL_GetError());
            return INVALID_RENDER_HANDLE;
        }

        if (initial_data && !UploadToGpuBuffer(m_hw.GpuDevice(), rec.gpu_buffer, 0, size_bytes, initial_data, false))
        {
            SDL_ReleaseGPUBuffer(m_hw.GpuDevice(), rec.gpu_buffer);
            return INVALID_RENDER_HANDLE;
        }
    }

    const RenderHandle handle = NextHandle();
    m_buffers.emplace(handle, std::move(rec));
    return handle;
}

bool RenderBackendSdlGpu::UpdateBuffer(RenderHandle buffer, uint32_t offset, uint32_t size_bytes, const void* data)
{
    const auto it = m_buffers.find(buffer);
    if (!IsCreated() || it == m_buffers.end() || !data || offset > it->second.size ||
        size_bytes > it->second.size - offset)
    {
        return false;
    }

    if (size_bytes == 0)
        return true;

    if (it->second.kind == RenderBufferKind::Constant)
    {
        std::memcpy(it->second.constant_data.data() + offset, data, size_bytes);
        return true;
    }

    const bool full_replace = (offset == 0 && size_bytes == it->second.size);
    return UploadToGpuBuffer(m_hw.GpuDevice(), it->second.gpu_buffer, offset, size_bytes, data, full_replace);
}

void RenderBackendSdlGpu::DestroyBuffer(RenderHandle buffer)
{
    const auto it = m_buffers.find(buffer);
    if (it == m_buffers.end())
        return;

    if (it->second.gpu_buffer && m_hw.GpuDevice())
        SDL_ReleaseGPUBuffer(m_hw.GpuDevice(), it->second.gpu_buffer);
    m_buffers.erase(it);
}

RenderHandle RenderBackendSdlGpu::CreateTexture(const RenderTextureDesc& desc)
{
    return CreateImage(desc, false);
}

void RenderBackendSdlGpu::DestroyTexture(RenderHandle texture)
{
    DestroyImage(texture);
}

RenderHandle RenderBackendSdlGpu::CreateRenderTarget(const RenderTextureDesc& desc)
{
    return CreateImage(desc, true);
}

void RenderBackendSdlGpu::DestroyRenderTarget(RenderHandle target)
{
    DestroyImage(target);
}

std::unique_ptr<IImGuiRender> RenderBackendSdlGpu::CreateImGuiRender()
{
    if (!m_hw.HasClaimedWindow())
        return nullptr;
    return std::make_unique<render_sdlgpu::dxImGuiRender>();
}

bool RenderBackendSdlGpu::RequestShaderReload()
{
    if (!IsCreated())
        return false;
    SDL_WaitForGPUIdle(m_hw.GpuDevice());
    m_pso_cache.Clear();
    m_shader_cache.Clear();
    return true;
}

SDL_GPUTexture* RenderBackendSdlGpu::GetGPUTexture(RenderHandle handle, SDL_GPUTextureFormat* out_format) const noexcept
{
    const auto it = m_images.find(handle);
    if (it == m_images.end())
        return nullptr;
    if (out_format)
        *out_format = it->second.format;
    return it->second.gpu_texture;
}

SDL_GPUBuffer* RenderBackendSdlGpu::GetGPUBuffer(RenderHandle handle, uint32_t* out_size) const noexcept
{
    const auto it = m_buffers.find(handle);
    if (it == m_buffers.end() || it->second.kind == RenderBufferKind::Constant)
        return nullptr;
    if (out_size)
        *out_size = it->second.size;
    return it->second.gpu_buffer;
}

const void* RenderBackendSdlGpu::GetConstantBufferData(RenderHandle handle, uint32_t* out_size) const noexcept
{
    const auto it = m_buffers.find(handle);
    if (it == m_buffers.end() || it->second.kind != RenderBufferKind::Constant)
        return nullptr;
    if (out_size)
        *out_size = it->second.size;
    return it->second.constant_data.data();
}

bool RenderBackendSdlGpu::UploadTexture2D(RenderHandle texture, uint32_t width, uint32_t height,
                                          const void* rgba_pixels, uint32_t byte_size)
{
    if (!IsCreated() || !rgba_pixels || width == 0 || height == 0 || byte_size == 0)
        return false;

    const auto it = m_images.find(texture);
    if (it == m_images.end() || !it->second.gpu_texture || width > it->second.width || height > it->second.height)
        return false;

    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = std::max<uint32_t>(byte_size, 4u);

    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_hw.GpuDevice(), &tb_info);
    if (!transfer)
    {
        Msg("! [sdl][gpu][error]: SDL_CreateGPUTransferBuffer(texture upload) failed: %s", SDL_GetError());
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(m_hw.GpuDevice(), transfer, false);
    if (!mapped)
    {
        SDL_ReleaseGPUTransferBuffer(m_hw.GpuDevice(), transfer);
        return false;
    }
    std::memcpy(mapped, rgba_pixels, byte_size);
    SDL_UnmapGPUTransferBuffer(m_hw.GpuDevice(), transfer);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_hw.GpuDevice());
    if (!cmd)
    {
        SDL_ReleaseGPUTransferBuffer(m_hw.GpuDevice(), transfer);
        return false;
    }

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (!copy)
    {
        SDL_CancelGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(m_hw.GpuDevice(), transfer);
        return false;
    }

    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = transfer;
    src.offset = 0;
    src.pixels_per_row = 0;
    src.rows_per_layer = 0;

    SDL_GPUTextureRegion dst{};
    dst.texture = it->second.gpu_texture;
    dst.mip_level = 0;
    dst.layer = 0;
    dst.x = 0;
    dst.y = 0;
    dst.z = 0;
    dst.w = width;
    dst.h = height;
    dst.d = 1;

    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);

    const bool ok = SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(m_hw.GpuDevice(), transfer);
    if (!ok)
        Msg("! [sdl][gpu][error]: SDL_SubmitGPUCommandBuffer(texture upload) failed: %s", SDL_GetError());
    return ok;
}

SDL_GPUSampler* RenderBackendSdlGpu::CreateSampler(const SDL_GPUSamplerCreateInfo& info, const char* debug_name)
{
    if (!IsCreated())
        return nullptr;

    SDL_GPUSamplerCreateInfo local_info = info;
    SDL_PropertiesID props = 0;
    if (debug_name && debug_name[0] != '\0' && local_info.props == 0)
    {
        props = SDL_CreateProperties();
        if (props)
        {
            SDL_SetStringProperty(props, SDL_PROP_GPU_SAMPLER_CREATE_NAME_STRING, debug_name);
            local_info.props = props;
        }
    }

    SDL_GPUSampler* sampler = SDL_CreateGPUSampler(m_hw.GpuDevice(), &local_info);
    if (props)
        SDL_DestroyProperties(props);

    if (!sampler)
    {
        Msg("! [sdl][gpu][error]: SDL_CreateGPUSampler failed: %s", SDL_GetError());
        return nullptr;
    }

    m_samplers.insert(sampler);
    return sampler;
}

void RenderBackendSdlGpu::DestroySampler(SDL_GPUSampler* sampler)
{
    if (!sampler)
        return;
    if (m_samplers.erase(sampler) > 0 && m_hw.GpuDevice())
        SDL_ReleaseGPUSampler(m_hw.GpuDevice(), sampler);
}

bool RenderBackendSdlGpu::ReadbackFrame(RenderHandle target, uint32_t width, uint32_t height,
                                        std::vector<uint8_t>& out_rgba) const
{
    if (!IsCreated() || m_in_frame || width == 0 || height == 0)
        return false;

    const auto it = m_images.find(target);
    if (it == m_images.end() || !it->second.gpu_texture)
        return false;

    const ImageRecord& img = it->second;
    if (width != img.width || height != img.height ||
        (img.format != SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM && img.format != SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM))
    {
        return false;
    }

    const uint64_t total_bytes_64 = static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4ULL;
    if (total_bytes_64 > std::numeric_limits<Uint32>::max())
        return false;
    const Uint32 byte_size = static_cast<Uint32>(total_bytes_64);

    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tb_info.size = byte_size;

    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(m_hw.GpuDevice(), &tb_info);
    if (!transfer)
    {
        Msg("! [sdl][gpu][error]: SDL_CreateGPUTransferBuffer(download) failed: %s", SDL_GetError());
        return false;
    }

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_hw.GpuDevice());
    if (!cmd)
    {
        SDL_ReleaseGPUTransferBuffer(m_hw.GpuDevice(), transfer);
        return false;
    }

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (!copy)
    {
        SDL_CancelGPUCommandBuffer(cmd);
        SDL_ReleaseGPUTransferBuffer(m_hw.GpuDevice(), transfer);
        return false;
    }

    SDL_GPUTextureRegion src{};
    src.texture = img.gpu_texture;
    src.mip_level = 0;
    src.layer = 0;
    src.x = 0;
    src.y = 0;
    src.z = 0;
    src.w = width;
    src.h = height;
    src.d = 1;

    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = transfer;
    dst.offset = 0;
    dst.pixels_per_row = width;
    dst.rows_per_layer = height;

    SDL_DownloadFromGPUTexture(copy, &src, &dst);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!fence)
    {
        Msg("! [sdl][gpu][error]: SDL_SubmitGPUCommandBufferAndAcquireFence failed: %s", SDL_GetError());
        SDL_ReleaseGPUTransferBuffer(m_hw.GpuDevice(), transfer);
        return false;
    }

    const bool waited = SDL_WaitForGPUFences(m_hw.GpuDevice(), true, &fence, 1);
    SDL_ReleaseGPUFence(m_hw.GpuDevice(), fence);
    if (!waited)
    {
        Msg("! [sdl][gpu][error]: SDL_WaitForGPUFences failed: %s", SDL_GetError());
        SDL_ReleaseGPUTransferBuffer(m_hw.GpuDevice(), transfer);
        return false;
    }

    const void* mapped = SDL_MapGPUTransferBuffer(m_hw.GpuDevice(), transfer, false);
    if (!mapped)
    {
        Msg("! [sdl][gpu][error]: SDL_MapGPUTransferBuffer(download) failed: %s", SDL_GetError());
        SDL_ReleaseGPUTransferBuffer(m_hw.GpuDevice(), transfer);
        return false;
    }

    out_rgba.resize(byte_size);
    std::memcpy(out_rgba.data(), mapped, byte_size);
    SDL_UnmapGPUTransferBuffer(m_hw.GpuDevice(), transfer);
    SDL_ReleaseGPUTransferBuffer(m_hw.GpuDevice(), transfer);
    return true;
}

bool RenderBackendSdlGpu::ReadbackFrame(uint32_t& out_width, uint32_t& out_height, std::vector<uint8_t>& out_rgba) const
{
    out_width = m_width;
    out_height = m_height;
    return ReadbackFrame(m_backbuffer_color, m_width, m_height, out_rgba);
}

RenderHandle RenderBackendSdlGpu::NextHandle() noexcept
{
    if (++m_next_handle == INVALID_RENDER_HANDLE)
        ++m_next_handle;
    return m_next_handle;
}

RenderHandle RenderBackendSdlGpu::CreateImage(const RenderTextureDesc& desc, bool render_target)
{
    if (!IsCreated() || desc.width == 0 || desc.height == 0 || desc.mip_levels == 0)
        return INVALID_RENDER_HANDLE;

    const SDL_GPUTextureFormat fmt = ResolveRenderTextureFormat(m_hw.GpuDevice(), desc.format);
    if (fmt == SDL_GPU_TEXTUREFORMAT_INVALID)
        return INVALID_RENDER_HANDLE;

    SDL_GPUTextureUsageFlags usage = 0;
    if (desc.format == RenderFormat::Depth24Stencil8)
    {
        usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        if (render_target && SDL_GPUTextureSupportsFormat(m_hw.GpuDevice(), fmt, SDL_GPU_TEXTURETYPE_2D,
                                                          usage | SDL_GPU_TEXTUREUSAGE_SAMPLER))
        {
            usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
        }
    }
    else if (render_target)
    {
        usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    }
    else
    {
        usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    }

    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = fmt;
    info.usage = usage;
    info.width = desc.width;
    info.height = desc.height;
    info.layer_count_or_depth = 1;
    info.num_levels = desc.mip_levels;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;

    SDL_GPUTexture* tex = SDL_CreateGPUTexture(m_hw.GpuDevice(), &info);
    if (!tex)
    {
        Msg("! [sdl][gpu][error]: SDL_CreateGPUTexture(%ux%u, fmt=%d) failed: %s", desc.width, desc.height,
            static_cast<int>(fmt), SDL_GetError());
        return INVALID_RENDER_HANDLE;
    }

    const RenderHandle handle = NextHandle();
    m_images.emplace(handle, ImageRecord{tex, fmt, desc.width, desc.height, desc.mip_levels, render_target});
    return handle;
}

void RenderBackendSdlGpu::DestroyImage(RenderHandle handle)
{
    const auto it = m_images.find(handle);
    if (it == m_images.end())
        return;

    if (it->second.gpu_texture && m_hw.GpuDevice())
        SDL_ReleaseGPUTexture(m_hw.GpuDevice(), it->second.gpu_texture);
    m_images.erase(it);
}

bool RenderBackendSdlGpu::CreateBackbufferTargets(uint32_t width, uint32_t height)
{
    RenderTextureDesc color_desc{};
    color_desc.width = width;
    color_desc.height = height;
    color_desc.format = RenderFormat::RGBA8;
    color_desc.mip_levels = 1;
    m_backbuffer_color = CreateRenderTarget(color_desc);
    if (m_backbuffer_color == INVALID_RENDER_HANDLE)
        return false;

    RenderTextureDesc depth_desc{};
    depth_desc.width = width;
    depth_desc.height = height;
    depth_desc.format = RenderFormat::Depth24Stencil8;
    depth_desc.mip_levels = 1;
    m_backbuffer_depth = CreateRenderTarget(depth_desc);
    if (m_backbuffer_depth == INVALID_RENDER_HANDLE)
    {
        DestroyBackbufferTargets();
        return false;
    }
    return true;
}

void RenderBackendSdlGpu::DestroyBackbufferTargets()
{
    if (m_backbuffer_color != INVALID_RENDER_HANDLE)
    {
        DestroyRenderTarget(m_backbuffer_color);
        m_backbuffer_color = INVALID_RENDER_HANDLE;
    }
    if (m_backbuffer_depth != INVALID_RENDER_HANDLE)
    {
        DestroyRenderTarget(m_backbuffer_depth);
        m_backbuffer_depth = INVALID_RENDER_HANDLE;
    }
}

void RenderBackendSdlGpu::ReleaseAllResources()
{
    if (m_hw.GpuDevice())
    {
        for (SDL_GPUSampler* sampler : m_samplers)
        {
            if (sampler)
                SDL_ReleaseGPUSampler(m_hw.GpuDevice(), sampler);
        }
        for (auto& [handle, rec] : m_buffers)
        {
            (void)handle;
            if (rec.gpu_buffer)
                SDL_ReleaseGPUBuffer(m_hw.GpuDevice(), rec.gpu_buffer);
        }
        for (auto& [handle, rec] : m_images)
        {
            (void)handle;
            if (rec.gpu_texture)
                SDL_ReleaseGPUTexture(m_hw.GpuDevice(), rec.gpu_texture);
        }
    }
    m_samplers.clear();
    m_buffers.clear();
    m_images.clear();
}

std::unique_ptr<IRenderBackend> CreateSdlGpuRenderBackend()
{
    return std::make_unique<RenderBackendSdlGpu>();
}

namespace render_sdlgpu
{
namespace
{
class ModuleRenderBackendSdlGpu final : public IRenderBackend
{
public:
    RenderBackendKind GetKind() const noexcept override { return RenderBackendKind::SdlGpu; }
    const char* GetName() const noexcept override { return RENDERER_SDL_GPU_MODE; }

    bool Create(const RenderInitDesc& desc) override
    {
        m_window = static_cast<SDL_Window*>(desc.native_window);
        if (IsCreated() || HW.IsCreated() || RImplementation.Resources != nullptr)
            return true;
        u32 w = desc.width, h = desc.height;
        float hw = 0.f, hh = 0.f;
        RImplementation.Create(m_window, w, h, hw, hh);
        return HW.IsCreated();
    }

    void Destroy() override
    {
        ReleaseResources();
        RImplementation.Destroy();
        m_window = nullptr;
    }

    bool Reset(uint32_t width, uint32_t height) override
    {
        if (!IsCreated() && !HW.IsCreated())
            return false;
        u32 w = width, h = height;
        float hw = 0.f, hh = 0.f;
        RImplementation.Reset(m_window, w, h, hw, hh);
        return true;
    }

    bool IsCreated() const noexcept override { return RImplementation.IsRendererCreated(); }
    DeviceState GetDeviceState() const override { return RImplementation.GetDeviceState(); }
    bool ValidateContextAfterWake() override { return IsCreated() && HW.ValidateContextAfterWake(); }
    void OnAppActivate() override { HW.OnAppActivate(); }
    void OnAppDeactivate() override { HW.OnAppDeactivate(); }

    bool BeginFrame() override
    {
        RImplementation.Begin();
        return true;
    }

    void EndFrame() override { RImplementation.End(); }
    void Present(uint32_t, uint32_t) override {}
    void Clear(const RenderClearDesc&) override { RImplementation.Clear(); }

    void OnFrame() override { RImplementation.TickFrame(); }

    void SetColorGrading(float gamma, float brightness, float contrast, const Fcolor& balance) override
    {
        CGammaControl& control = RImplementation.GetGammaControl();
        control.Gamma(gamma);
        control.Brightness(brightness);
        control.Contrast(contrast);
        control.Balance(balance);
        control.Update();
    }

    ColorGrading GetColorGrading() const override { return RImplementation.GetGammaControl().Settings(); }

    RenderHandle CreateBuffer(RenderBufferKind kind, uint32_t size_bytes, const void* initial_data) override
    {
        SDL_GPUDevice* dev = HW.GetGpuDevice();
        if (!dev || size_bytes == 0)
            return INVALID_RENDER_HANDLE;

        if (kind == RenderBufferKind::Constant)
        {
            const RenderHandle h = NextHandle();
            auto& rec = m_buffers[h];
            rec.kind = kind;
            rec.size = size_bytes;
            rec.constant_data.assign(size_bytes, 0);
            if (initial_data)
                std::memcpy(rec.constant_data.data(), initial_data, size_bytes);
            return h;
        }

        SDL_GPUBufferCreateInfo ci{};
        ci.usage = (kind == RenderBufferKind::Index) ? SDL_GPU_BUFFERUSAGE_INDEX : SDL_GPU_BUFFERUSAGE_VERTEX;
        ci.size = size_bytes;
        SDL_GPUBuffer* buf = SDL_CreateGPUBuffer(dev, &ci);
        if (!buf)
            return INVALID_RENDER_HANDLE;

        if (initial_data)
            HW.Tape().QueueBufferUpload(buf, 0, initial_data, size_bytes, false);

        const RenderHandle h = NextHandle();
        m_buffers[h] = BufferRecord{kind, size_bytes, buf, {}};
        return h;
    }

    bool UpdateBuffer(RenderHandle buffer, uint32_t offset, uint32_t size_bytes, const void* data) override
    {
        const auto it = m_buffers.find(buffer);
        if (it == m_buffers.end() || !data || offset > it->second.size || size_bytes > it->second.size - offset)
            return false;
        if (it->second.kind == RenderBufferKind::Constant)
        {
            std::memcpy(it->second.constant_data.data() + offset, data, size_bytes);
            return true;
        }
        if (!it->second.gpu_buffer)
            return false;
        HW.Tape().QueueBufferUpload(it->second.gpu_buffer, offset, data, size_bytes,
                                    offset == 0 && size_bytes == it->second.size);
        return true;
    }

    void DestroyBuffer(RenderHandle buffer) override
    {
        const auto it = m_buffers.find(buffer);
        if (it == m_buffers.end())
            return;
        if (it->second.gpu_buffer && HW.GetGpuDevice())
            SDL_ReleaseGPUBuffer(HW.GetGpuDevice(), it->second.gpu_buffer);
        m_buffers.erase(it);
    }

    RenderHandle CreateTexture(const RenderTextureDesc& desc) override { return CreateImage(desc, false); }
    void DestroyTexture(RenderHandle texture) override { DestroyImage(texture); }
    RenderHandle CreateRenderTarget(const RenderTextureDesc& desc) override { return CreateImage(desc, true); }
    void DestroyRenderTarget(RenderHandle target) override { DestroyImage(target); }

    std::unique_ptr<IImGuiRender> CreateImGuiRender() override
    {
        if (!HW.HasClaimedWindow())
            return nullptr;
        return std::make_unique<dxImGuiRender>();
    }

    [[nodiscard]] bool SupportsShaderHotReload() const noexcept override { return true; }

    bool RequestShaderReload() override
    {
        if (!IsCreated())
            return false;
        if (HW.GetGpuDevice())
            SDL_WaitForGPUIdle(HW.GetGpuDevice());
        HW.PsoCache().Clear();
        HW.InvalidateVariants();
        RImplementation.OnAssetsChanged();
        return true;
    }

    RenderDebugSnapshot GetDebugSnapshot() const override
    {
        RenderDebugSnapshot snapshot;
        if (!IsCreated())
            return snapshot;
        const auto& stat = RCache.stat.render;
        snapshot.draw_calls = stat.calls;
        snapshot.vertices = stat.verts;
        snapshot.polygons = stat.polys;
        return snapshot;
    }

    RenderDebugToggles* GetDebugToggles() noexcept override { return &::xray::render::GetRenderDebugToggles(); }

    void EnumerateDebugRenderTargets(std::vector<RenderTargetDebugInfo>& out) const override
    {
        out.clear();
        if (!IsCreated() || !RImplementation.Resources)
            return;
        for (const auto& [name, rt] : RImplementation.Resources->GetRenderTargets())
        {
            if (!rt || !rt->pRT)
                continue;
            RenderTargetDebugInfo info;
            info.name = name;
            info.width = rt->dwWidth;
            info.height = rt->dwHeight;
            info.color_texture = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(rt->pRT));
            info.depth_texture = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(rt->pZRT));
            info.has_color = rt->pRT != nullptr;
            info.has_depth = rt->pZRT != nullptr;
            out.push_back(std::move(info));
        }
    }

private:
    struct BufferRecord
    {
        RenderBufferKind kind{RenderBufferKind::Vertex};
        uint32_t size{};
        SDL_GPUBuffer* gpu_buffer{};
        std::vector<uint8_t> constant_data;
    };

    struct ImageRecord
    {
        SDL_GPUTexture* gpu_texture{};
    };

    RenderHandle NextHandle() noexcept
    {
        if (++m_next_handle == INVALID_RENDER_HANDLE)
            ++m_next_handle;
        return m_next_handle;
    }

    RenderHandle CreateImage(const RenderTextureDesc& desc, bool render_target)
    {
        SDL_GPUDevice* dev = HW.GetGpuDevice();
        if (!dev || desc.width == 0 || desc.height == 0 || desc.mip_levels == 0)
            return INVALID_RENDER_HANDLE;

        const SDL_GPUTextureFormat fmt = ResolveRenderTextureFormat(dev, desc.format);
        if (fmt == SDL_GPU_TEXTUREFORMAT_INVALID)
            return INVALID_RENDER_HANDLE;

        SDL_GPUTextureUsageFlags usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        if (desc.format == RenderFormat::Depth24Stencil8)
            usage |= SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        else if (render_target)
            usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;

        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = fmt;
        ci.usage = usage;
        ci.width = desc.width;
        ci.height = desc.height;
        ci.layer_count_or_depth = 1;
        ci.num_levels = desc.mip_levels;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;

        SDL_GPUTexture* tex = SDL_CreateGPUTexture(dev, &ci);
        if (!tex)
            return INVALID_RENDER_HANDLE;

        const RenderHandle h = NextHandle();
        m_images.emplace(h, ImageRecord{tex});
        return h;
    }

    void DestroyImage(RenderHandle handle)
    {
        const auto it = m_images.find(handle);
        if (it == m_images.end())
            return;
        if (it->second.gpu_texture && HW.GetGpuDevice())
            SDL_ReleaseGPUTexture(HW.GetGpuDevice(), it->second.gpu_texture);
        m_images.erase(it);
    }

    void ReleaseResources()
    {
        while (!m_buffers.empty())
            DestroyBuffer(m_buffers.begin()->first);
        while (!m_images.empty())
            DestroyImage(m_images.begin()->first);
    }

    SDL_Window* m_window{};
    RenderHandle m_next_handle{INVALID_RENDER_HANDLE};
    std::unordered_map<RenderHandle, BufferRecord> m_buffers;
    std::unordered_map<RenderHandle, ImageRecord> m_images;
};
} // namespace

IRenderBackend& GetModuleRenderBackendSdlGpu()
{
    static ModuleRenderBackendSdlGpu s_backend;
    return s_backend;
}
} // namespace render_sdlgpu
} // namespace xray::render
