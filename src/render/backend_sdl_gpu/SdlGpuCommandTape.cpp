#include "stdafx.h"

#include "render/backend_sdl_gpu/SdlGpuCommandTape.hpp"

#include <backends/imgui_impl_sdlgpu3.h>

#include <algorithm>
#include <cstring>
#include <limits>

namespace xray::render
{
namespace
{
bool SamplerBindingsEqual(const SDL_GPUTextureSamplerBinding* a, const SDL_GPUTextureSamplerBinding* b,
                          uint32_t count) noexcept
{
    for (uint32_t i = 0; i < count; ++i)
    {
        if (a[i].texture != b[i].texture || a[i].sampler != b[i].sampler)
            return false;
    }
    return true;
}
} // namespace

void SdlGpuCommandTape::RawByteSlab::release() noexcept
{
    ptr.reset();
    size = 0;
    capacity = 0;
}

uint32_t SdlGpuCommandTape::RawByteSlab::append(const void* src, uint32_t bytes, size_t alignment)
{
    const size_t mask = alignment - 1;
    const size_t aligned = (size + mask) & ~mask;
    const size_t needed = aligned + bytes;
    if (needed > capacity)
    {
        size_t new_cap = capacity > 0 ? capacity : 262144u;
        while (new_cap < needed)
        {
            if (new_cap > std::numeric_limits<size_t>::max() / 2)
            {
                new_cap = needed;
                break;
            }
            new_cap *= 2;
        }
        std::unique_ptr<uint8_t[]> next(new uint8_t[new_cap]);
        if (size > 0)
            std::memcpy(next.get(), ptr.get(), size);
        ptr = std::move(next);
        capacity = new_cap;
    }
    std::memcpy(ptr.get() + aligned, src, bytes);
    size = needed;
    return static_cast<uint32_t>(aligned);
}

void SdlGpuCommandTape::ResetDedupState() noexcept
{
    m_last_vs_ubo_src = nullptr;
    m_last_vs_ubo_offset = 0;
    m_last_vs_ubo_size = 0;
    m_has_last_vs_ubo = false;
    m_last_ps_ubo_src = nullptr;
    m_last_ps_ubo_offset = 0;
    m_last_ps_ubo_size = 0;
    m_has_last_ps_ubo = false;
    m_last_vs_sampler_start = 0;
    m_last_vs_sampler_count = 0;
    m_has_last_vs_samplers = false;
    m_last_ps_sampler_start = 0;
    m_last_ps_sampler_count = 0;
    m_has_last_ps_samplers = false;
}

void SdlGpuCommandTape::FlushPendingClearForTexture(SDL_GPUTexture* tex)
{
    if (!tex)
        return;

    for (auto it = m_pending_color_clears.begin(); it != m_pending_color_clears.end(); ++it)
    {
        if (it->rt == tex)
        {
            RenderPassNode node{};
            node.key.color[0] = it->rt;
            node.clears.clear_color[0] = true;
            node.clears.clear_colors[0] = it->color;
            m_ops.push_back(TapeOp{TapeOp::Kind::RenderPass, static_cast<uint32_t>(m_passes.size())});
            m_passes.push_back(std::move(node));
            m_pending_color_clears.erase(it);
            break;
        }
    }

    for (auto it = m_pending_depth_clears.begin(); it != m_pending_depth_clears.end(); ++it)
    {
        if (it->zb == tex)
        {
            RenderPassNode node{};
            node.key.depth = it->zb;
            node.clears.clear_depth = it->clear_depth;
            node.clears.depth_value = it->depth;
            node.clears.clear_stencil = it->clear_stencil;
            node.clears.stencil_value = it->stencil;
            m_ops.push_back(TapeOp{TapeOp::Kind::RenderPass, static_cast<uint32_t>(m_passes.size())});
            m_passes.push_back(std::move(node));
            m_pending_depth_clears.erase(it);
            break;
        }
    }
}

void SdlGpuCommandTape::FlushAllPendingClears()
{
    for (const auto& entry : m_pending_color_clears)
    {
        RenderPassNode node{};
        node.key.color[0] = entry.rt;
        node.clears.clear_color[0] = true;
        node.clears.clear_colors[0] = entry.color;
        m_ops.push_back(TapeOp{TapeOp::Kind::RenderPass, static_cast<uint32_t>(m_passes.size())});
        m_passes.push_back(std::move(node));
    }
    m_pending_color_clears.clear();

    for (const auto& entry : m_pending_depth_clears)
    {
        RenderPassNode node{};
        node.key.depth = entry.zb;
        node.clears.clear_depth = entry.clear_depth;
        node.clears.depth_value = entry.depth;
        node.clears.clear_stencil = entry.clear_stencil;
        node.clears.stencil_value = entry.stencil;
        m_ops.push_back(TapeOp{TapeOp::Kind::RenderPass, static_cast<uint32_t>(m_passes.size())});
        m_passes.push_back(std::move(node));
    }
    m_pending_depth_clears.clear();
}

bool SdlGpuCommandTape::HasPendingClearForTargets(const SdlGpuPassTargetKey& targets) const noexcept
{
    for (SDL_GPUTexture* rt : targets.color)
    {
        if (!rt)
            continue;
        for (const auto& entry : m_pending_color_clears)
        {
            if (entry.rt == rt)
                return true;
        }
    }
    if (targets.depth)
    {
        for (const auto& entry : m_pending_depth_clears)
        {
            if (entry.zb == targets.depth)
                return true;
        }
    }
    return false;
}

void SdlGpuCommandTape::FoldPendingClearsIntoPass(RenderPassNode& pass)
{
    for (size_t i = 0; i < 4; ++i)
    {
        SDL_GPUTexture* rt = pass.key.color[i];
        if (!rt)
            continue;
        for (auto it = m_pending_color_clears.begin(); it != m_pending_color_clears.end(); ++it)
        {
            if (it->rt == rt)
            {
                pass.clears.clear_color[i] = true;
                pass.clears.clear_colors[i] = it->color;
                m_pending_color_clears.erase(it);
                break;
            }
        }
    }

    if (pass.key.depth)
    {
        for (auto it = m_pending_depth_clears.begin(); it != m_pending_depth_clears.end(); ++it)
        {
            if (it->zb == pass.key.depth)
            {
                if (it->clear_depth)
                {
                    pass.clears.clear_depth = true;
                    pass.clears.depth_value = it->depth;
                }
                if (it->clear_stencil)
                {
                    pass.clears.clear_stencil = true;
                    pass.clears.stencil_value = it->stencil;
                }
                m_pending_depth_clears.erase(it);
                break;
            }
        }
    }
}

SdlGpuStreamRing::~SdlGpuStreamRing()
{
    // Destroy must be called explicitly while SDL_GPUDevice is alive.
}

bool SdlGpuStreamRing::Create(SDL_GPUDevice* device, SDL_GPUBufferUsageFlags usage, uint32_t size_bytes,
                              const char* debug_name)
{
    Destroy(device);
    if (!device || size_bytes == 0)
        return false;

    SDL_PropertiesID props = 0;
    if (debug_name && debug_name[0] != '\0')
    {
        props = SDL_CreateProperties();
        if (props)
            SDL_SetStringProperty(props, SDL_PROP_GPU_BUFFER_CREATE_NAME_STRING, debug_name);
    }

    SDL_GPUBufferCreateInfo buf_info{};
    buf_info.usage = usage;
    buf_info.size = size_bytes;
    buf_info.props = props;
    m_gpu_buffer = SDL_CreateGPUBuffer(device, &buf_info);
    if (props)
        SDL_DestroyProperties(props);

    if (!m_gpu_buffer)
    {
        Msg("! [sdl][gpu][error]: SdlGpuStreamRing SDL_CreateGPUBuffer(%u) failed: %s", size_bytes, SDL_GetError());
        return false;
    }

    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = std::max<uint32_t>(size_bytes, 4u);

    for (uint32_t i = 0; i < RING_COUNT; ++i)
    {
        m_transfers[i] = SDL_CreateGPUTransferBuffer(device, &tb_info);
        if (!m_transfers[i])
        {
            Msg("! [sdl][gpu][error]: SdlGpuStreamRing SDL_CreateGPUTransferBuffer(%u) failed: %s", size_bytes,
                SDL_GetError());
            Destroy(device);
            return false;
        }
    }

    m_size = size_bytes;
    m_dirty_end = 0;
    m_mapped_ptr = nullptr;
    return true;
}

void SdlGpuStreamRing::Destroy(SDL_GPUDevice* device)
{
    if (device)
    {
        if (m_mapped_ptr && m_transfers[m_ring_index])
        {
            SDL_UnmapGPUTransferBuffer(device, m_transfers[m_ring_index]);
            m_mapped_ptr = nullptr;
        }
        for (auto*& tb : m_transfers)
        {
            if (tb)
            {
                SDL_ReleaseGPUTransferBuffer(device, tb);
                tb = nullptr;
            }
        }
        if (m_gpu_buffer)
        {
            SDL_ReleaseGPUBuffer(device, m_gpu_buffer);
            m_gpu_buffer = nullptr;
        }
    }
    m_size = 0;
    m_dirty_end = 0;
    m_mapped_ptr = nullptr;
}

void SdlGpuStreamRing::BeginFrame(uint32_t ring_index) noexcept
{
    m_ring_index = ring_index % RING_COUNT;
    m_dirty_end = 0;
    m_mapped_ptr = nullptr;
}

void* SdlGpuStreamRing::Map(SDL_GPUDevice* device, uint32_t offset, uint32_t size_bytes, bool /*flush*/)
{
    if (!device || !m_transfers[m_ring_index] || offset > m_size || size_bytes > m_size - offset)
        return nullptr;

    if (!m_mapped_ptr)
    {
        m_mapped_ptr = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device, m_transfers[m_ring_index], false));
        if (!m_mapped_ptr)
        {
            Msg("! [sdl][gpu][error]: SdlGpuStreamRing SDL_MapGPUTransferBuffer failed: %s", SDL_GetError());
            return nullptr;
        }
    }

    m_dirty_end = std::max(m_dirty_end, offset + size_bytes);
    return m_mapped_ptr + offset;
}

void SdlGpuStreamRing::Unmap(SDL_GPUDevice* /*device*/)
{
    // Kept mapped for the remainder of the frame; unmapped once before SDL_BeginGPUCopyPass in FlushToCopyPass.
}

void SdlGpuStreamRing::FlushToCopyPass(SDL_GPUDevice* device, SDL_GPUCopyPass* copy_pass)
{
    if (!device || !m_gpu_buffer || !m_transfers[m_ring_index])
        return;

    if (m_mapped_ptr)
    {
        SDL_UnmapGPUTransferBuffer(device, m_transfers[m_ring_index]);
        m_mapped_ptr = nullptr;
    }

    if (m_dirty_end == 0 || !copy_pass)
        return;

    const SDL_GPUTransferBufferLocation src{m_transfers[m_ring_index], 0};
    const SDL_GPUBufferRegion dst{m_gpu_buffer, 0, m_dirty_end};
    SDL_UploadToGPUBuffer(copy_pass, &src, &dst, true);
    m_dirty_end = 0;
}

SdlGpuCommandTape::~SdlGpuCommandTape()
{
    Shutdown();
}

void SdlGpuCommandTape::Initialize(SDL_GPUDevice* device)
{
    Shutdown();
    m_device = device;
    m_ring_index = 0;
    m_recording = false;
}

void SdlGpuCommandTape::Shutdown()
{
    if (m_device)
    {
        SDL_WaitForGPUIdle(m_device);
        for (auto*& fence : m_frame_fences)
        {
            if (fence)
            {
                SDL_ReleaseGPUFence(m_device, fence);
                fence = nullptr;
            }
        }
        for (auto*& tb : m_upload_transfers)
        {
            if (tb)
            {
                SDL_ReleaseGPUTransferBuffer(m_device, tb);
                tb = nullptr;
            }
        }
    }
    m_upload_transfer_caps.fill(0);
    m_ops.clear();
    m_passes.clear();
    m_pending_color_clears.clear();
    m_pending_depth_clears.clear();
    m_buffer_uploads.clear();
    m_texture_uploads.clear();
    m_blits.clear();
    m_upload_staging.release();
    m_ubo_arena.release();
    m_sampler_arena.clear();
    m_stream_rings.clear();
    ResetDedupState();
    m_recording = false;
    m_upload_batch_active = false;
    m_device = nullptr;
}

void SdlGpuCommandTape::RegisterStreamRing(SdlGpuStreamRing* ring)
{
    if (ring && std::find(m_stream_rings.begin(), m_stream_rings.end(), ring) == m_stream_rings.end())
        m_stream_rings.push_back(ring);
}

void SdlGpuCommandTape::UnregisterStreamRing(SdlGpuStreamRing* ring)
{
    m_stream_rings.erase(std::remove(m_stream_rings.begin(), m_stream_rings.end(), ring), m_stream_rings.end());
}

void SdlGpuCommandTape::BeginUploadBatch()
{
    VERIFY(!m_recording);
    VERIFY(!m_upload_batch_active);
    if (!m_device)
        return;

    if (m_frame_fences[m_ring_index])
    {
        SDL_WaitForGPUFences(m_device, true, &m_frame_fences[m_ring_index], 1);
        SDL_ReleaseGPUFence(m_device, m_frame_fences[m_ring_index]);
        m_frame_fences[m_ring_index] = nullptr;
    }

    m_buffer_uploads.clear();
    m_texture_uploads.clear();
    m_upload_staging.clear();
    m_upload_batch_active = true;
}

void SdlGpuCommandTape::FlushUploadChunk()
{
    if (!m_device || m_upload_staging.empty())
    {
        m_buffer_uploads.clear();
        m_texture_uploads.clear();
        m_upload_staging.clear();
        return;
    }

    const uint32_t needed = static_cast<uint32_t>(m_upload_staging.size);

    if (m_frame_fences[m_ring_index])
    {
        SDL_WaitForGPUFences(m_device, true, &m_frame_fences[m_ring_index], 1);
        SDL_ReleaseGPUFence(m_device, m_frame_fences[m_ring_index]);
        m_frame_fences[m_ring_index] = nullptr;
    }

    if (m_upload_transfer_caps[m_ring_index] < needed)
    {
        if (m_upload_transfers[m_ring_index])
            SDL_ReleaseGPUTransferBuffer(m_device, m_upload_transfers[m_ring_index]);

        SDL_GPUTransferBufferCreateInfo tb_info{};
        tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        tb_info.size = std::max(needed, 65536u);
        m_upload_transfers[m_ring_index] = SDL_CreateGPUTransferBuffer(m_device, &tb_info);
        m_upload_transfer_caps[m_ring_index] = m_upload_transfers[m_ring_index] ? tb_info.size : 0u;
    }

    SDL_GPUTransferBuffer* staging_tb = m_upload_transfers[m_ring_index];
    if (!staging_tb)
    {
        Msg("! [sdl][gpu][error]: FlushUploadChunk SDL_CreateGPUTransferBuffer(%u) failed: %s", needed, SDL_GetError());
        m_buffer_uploads.clear();
        m_texture_uploads.clear();
        m_upload_staging.clear();
        return;
    }

    void* mapped = SDL_MapGPUTransferBuffer(m_device, staging_tb, false);
    if (!mapped)
    {
        Msg("! [sdl][gpu][error]: FlushUploadChunk SDL_MapGPUTransferBuffer(%u) failed: %s", needed, SDL_GetError());
        m_buffer_uploads.clear();
        m_texture_uploads.clear();
        m_upload_staging.clear();
        return;
    }
    std::memcpy(mapped, m_upload_staging.data(), needed);
    SDL_UnmapGPUTransferBuffer(m_device, staging_tb);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (!cmd)
    {
        Msg("! [sdl][gpu][error]: FlushUploadChunk SDL_AcquireGPUCommandBuffer failed: %s", SDL_GetError());
        m_buffer_uploads.clear();
        m_texture_uploads.clear();
        m_upload_staging.clear();
        return;
    }

    SDL_GPUCopyPass* copy_pass = SDL_BeginGPUCopyPass(cmd);
    if (!copy_pass)
    {
        Msg("! [sdl][gpu][error]: FlushUploadChunk SDL_BeginGPUCopyPass failed: %s", SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd);
        m_buffer_uploads.clear();
        m_texture_uploads.clear();
        m_upload_staging.clear();
        return;
    }

    for (const auto& op : m_buffer_uploads)
    {
        const SDL_GPUTransferBufferLocation src{staging_tb, op.src_offset};
        const SDL_GPUBufferRegion dst{op.dst, op.dst_offset, op.size};
        SDL_UploadToGPUBuffer(copy_pass, &src, &dst, op.cycle);
    }
    for (const auto& op : m_texture_uploads)
    {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = staging_tb;
        src.offset = op.src_offset;
        src.pixels_per_row = 0;
        src.rows_per_layer = 0;

        SDL_GPUTextureRegion dst{};
        dst.texture = op.dst;
        dst.mip_level = op.mip_level;
        dst.layer = op.layer;
        dst.w = op.width;
        dst.h = op.height;
        dst.d = op.depth;
        SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
    }
    SDL_EndGPUCopyPass(copy_pass);

    for (const auto& op : m_texture_uploads)
    {
        if (op.generate_mipmaps && op.dst)
            SDL_GenerateMipmapsForGPUTexture(cmd, op.dst);
    }

    m_frame_fences[m_ring_index] = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!m_frame_fences[m_ring_index])
        Msg("! [sdl][gpu][error]: FlushUploadChunk SDL_SubmitGPUCommandBufferAndAcquireFence failed: %s",
            SDL_GetError());

    m_ring_index = (m_ring_index + 1) % RING_COUNT;
    m_buffer_uploads.clear();
    m_texture_uploads.clear();
    m_upload_staging.clear();
}

void SdlGpuCommandTape::EndUploadBatch()
{
    if (!m_upload_batch_active)
        return;

    FlushUploadChunk();

    if (m_device)
    {
        for (uint32_t i = 0; i < RING_COUNT; ++i)
        {
            if (m_frame_fences[i])
            {
                SDL_WaitForGPUFences(m_device, true, &m_frame_fences[i], 1);
                SDL_ReleaseGPUFence(m_device, m_frame_fences[i]);
                m_frame_fences[i] = nullptr;
            }
        }

        constexpr uint32_t kMaxRetainedTransferBytes = 16u * 1024u * 1024u;
        for (uint32_t i = 0; i < RING_COUNT; ++i)
        {
            if (m_upload_transfers[i] && m_upload_transfer_caps[i] > kMaxRetainedTransferBytes)
            {
                SDL_ReleaseGPUTransferBuffer(m_device, m_upload_transfers[i]);
                m_upload_transfers[i] = nullptr;
                m_upload_transfer_caps[i] = 0;
            }
        }
    }

    m_upload_staging.release();
    m_upload_batch_active = false;
}

void SdlGpuCommandTape::BeginFrame()
{
    VERIFY(!m_upload_batch_active);
    if (!m_device)
        return;

    if (m_frame_fences[m_ring_index])
    {
        SDL_WaitForGPUFences(m_device, true, &m_frame_fences[m_ring_index], 1);
        SDL_ReleaseGPUFence(m_device, m_frame_fences[m_ring_index]);
        m_frame_fences[m_ring_index] = nullptr;
    }

    m_ops.clear();
    m_passes.clear();
    m_pending_color_clears.clear();
    m_pending_depth_clears.clear();
    m_buffer_uploads.clear();
    m_texture_uploads.clear();
    m_blits.clear();
    m_upload_staging.clear();
    m_ubo_arena.clear();
    m_sampler_arena.clear();
    ResetDedupState();

    for (SdlGpuStreamRing* ring : m_stream_rings)
        ring->BeginFrame(m_ring_index);

    m_recording = true;
}

void SdlGpuCommandTape::CancelFrame()
{
    m_ops.clear();
    m_passes.clear();
    m_pending_color_clears.clear();
    m_pending_depth_clears.clear();
    m_buffer_uploads.clear();
    m_texture_uploads.clear();
    m_blits.clear();
    m_upload_staging.clear();
    m_ubo_arena.clear();
    m_sampler_arena.clear();
    ResetDedupState();
    m_recording = false;
}

void SdlGpuCommandTape::QueueBufferUpload(SDL_GPUBuffer* dst, uint32_t dst_offset, const void* data,
                                          uint32_t size_bytes, bool cycle)
{
    if (!m_device || !dst || !data || size_bytes == 0)
        return;

    if (!m_recording)
    {
        if (m_upload_batch_active)
        {
            VERIFY(size_bytes <= std::numeric_limits<uint32_t>::max() - 16u);
            const size_t aligned_offset = (m_upload_staging.size + 15u) & ~size_t{15u};
            if (!m_upload_staging.empty() && aligned_offset + size_bytes > kMaxBatchStagingBytes)
                FlushUploadChunk();
        }
        else
        {
            ExecuteImmediateBufferUpload(dst, dst_offset, data, size_bytes, cycle);
            return;
        }
    }

    const uint32_t aligned = m_upload_staging.append(data, size_bytes, 16u);
    m_buffer_uploads.push_back(BufferUploadOp{dst, dst_offset, aligned, size_bytes, cycle});
}

void SdlGpuCommandTape::QueueTextureUpload(SDL_GPUTexture* dst, uint32_t width, uint32_t height, uint32_t depth,
                                           uint32_t mip_level, uint32_t layer, const void* data, uint32_t size_bytes,
                                           bool generate_mipmaps)
{
    if (!m_device || !dst || !data || size_bytes == 0 || width == 0 || height == 0 || depth == 0)
        return;

    if (!m_recording)
    {
        if (m_upload_batch_active)
        {
            VERIFY(size_bytes <= std::numeric_limits<uint32_t>::max() - 16u);
            const size_t aligned_offset = (m_upload_staging.size + 15u) & ~size_t{15u};
            if (!m_upload_staging.empty() && aligned_offset + size_bytes > kMaxBatchStagingBytes)
                FlushUploadChunk();
        }
        else
        {
            ExecuteImmediateTextureUpload(dst, width, height, depth, mip_level, layer, data, size_bytes,
                                          generate_mipmaps);
            return;
        }
    }

    const uint32_t aligned = m_upload_staging.append(data, size_bytes, 16u);
    m_texture_uploads.push_back(
        TextureUploadOp{dst, width, height, depth, mip_level, layer, aligned, size_bytes, generate_mipmaps});
}

void SdlGpuCommandTape::RecordClearRT(SDL_GPUTexture* rt, const SDL_FColor& color)
{
    if (!m_device || !rt)
        return;

    if (!m_recording)
    {
        ExecuteImmediateClearRT(rt, color);
        return;
    }

    for (auto& entry : m_pending_color_clears)
    {
        if (entry.rt == rt)
        {
            entry.color = color;
            return;
        }
    }
    m_pending_color_clears.push_back(PendingColorClear{rt, color});
}

void SdlGpuCommandTape::RecordClearZB(SDL_GPUTexture* zb, float depth, bool clear_stencil, uint8_t stencil)
{
    if (!m_device || !zb)
        return;

    if (!m_recording)
    {
        ExecuteImmediateClearZB(zb, depth, clear_stencil, stencil);
        return;
    }

    for (auto& entry : m_pending_depth_clears)
    {
        if (entry.zb == zb)
        {
            entry.clear_depth = true;
            entry.depth = depth;
            if (clear_stencil)
            {
                entry.clear_stencil = true;
                entry.stencil = stencil;
            }
            return;
        }
    }
    m_pending_depth_clears.push_back(PendingDepthClear{zb, depth, true, clear_stencil, stencil});
}

void SdlGpuCommandTape::RecordBlit(SDL_GPUTexture* src, uint32_t src_w, uint32_t src_h, SDL_GPUTexture* dst,
                                   uint32_t dst_w, uint32_t dst_h)
{
    if (!m_device || !src || !dst || src_w == 0 || src_h == 0 || dst_w == 0 || dst_h == 0)
        return;
    FlushPendingClearForTexture(src);
    if (dst != src)
        FlushPendingClearForTexture(dst);
    m_ops.push_back(TapeOp{TapeOp::Kind::Blit, static_cast<uint32_t>(m_blits.size())});
    m_blits.push_back(BlitOp{src, src_w, src_h, dst, dst_w, dst_h});
}

bool ClampDrawRectsToTarget(SdlGpuDrawRecord& draw, uint32_t rt_w, uint32_t rt_h) noexcept
{
    if (rt_w == 0 || rt_h == 0)
        return false;

    const float max_w = static_cast<float>(rt_w);
    const float max_h = static_cast<float>(rt_h);
    const float vx0 = std::clamp(draw.viewport.x, 0.0f, max_w);
    const float vy0 = std::clamp(draw.viewport.y, 0.0f, max_h);
    const float vx1 = std::clamp(draw.viewport.x + draw.viewport.w, vx0, max_w);
    const float vy1 = std::clamp(draw.viewport.y + draw.viewport.h, vy0, max_h);
    draw.viewport.x = vx0;
    draw.viewport.y = vy0;
    draw.viewport.w = vx1 - vx0;
    draw.viewport.h = vy1 - vy0;
    if (draw.viewport.w <= 0.0f || draw.viewport.h <= 0.0f)
        return false;

    if (draw.has_scissor)
    {
        const int max_iw = static_cast<int>(rt_w);
        const int max_ih = static_cast<int>(rt_h);
        const int sx0 = std::clamp(draw.scissor.x, 0, max_iw);
        const int sy0 = std::clamp(draw.scissor.y, 0, max_ih);
        const int sx1 = std::clamp(draw.scissor.x + draw.scissor.w, sx0, max_iw);
        const int sy1 = std::clamp(draw.scissor.y + draw.scissor.h, sy0, max_ih);
        draw.scissor.x = sx0;
        draw.scissor.y = sy0;
        draw.scissor.w = sx1 - sx0;
        draw.scissor.h = sy1 - sy0;
        if (draw.scissor.w <= 0 || draw.scissor.h <= 0)
            return false;
    }

    return true;
}

void SdlGpuCommandTape::RecordDraw(const SdlGpuPassTargetKey& targets, SdlGpuDrawRecord draw, const void* vs_ubo_data,
                                   uint32_t vs_ubo_size, bool vs_ubo_dirty, const void* ps_ubo_data,
                                   uint32_t ps_ubo_size, bool ps_ubo_dirty,
                                   const SDL_GPUTextureSamplerBinding* vs_samplers, uint32_t vs_sampler_count,
                                   const SDL_GPUTextureSamplerBinding* ps_samplers, uint32_t ps_sampler_count)
{
    if (!m_recording || !draw.pipeline)
        return;

    if (targets.color[0] == nullptr && targets.color[1] == nullptr && targets.color[2] == nullptr &&
        targets.color[3] == nullptr && targets.depth == nullptr)
    {
        return;
    }

    if (targets.target_w > 0 && targets.target_h > 0 &&
        !ClampDrawRectsToTarget(draw, targets.target_w, targets.target_h))
        return;

    if (!m_pending_color_clears.empty() || !m_pending_depth_clears.empty())
    {
        auto is_active_attachment = [&targets](SDL_GPUTexture* tex) noexcept
        {
            return tex != nullptr && (tex == targets.depth || tex == targets.color[0] || tex == targets.color[1] ||
                                      tex == targets.color[2] || tex == targets.color[3]);
        };
        if (vs_samplers)
        {
            for (uint32_t i = 0; i < vs_sampler_count; ++i)
            {
                SDL_GPUTexture* tex = vs_samplers[i].texture;
                if (tex && !is_active_attachment(tex))
                    FlushPendingClearForTexture(tex);
            }
        }
        if (ps_samplers)
        {
            for (uint32_t i = 0; i < ps_sampler_count; ++i)
            {
                SDL_GPUTexture* tex = ps_samplers[i].texture;
                if (tex && !is_active_attachment(tex))
                    FlushPendingClearForTexture(tex);
            }
        }
    }

    if (vs_ubo_data && vs_ubo_size > 0)
    {
        const bool same_as_last =
            m_has_last_vs_ubo && m_last_vs_ubo_size == vs_ubo_size &&
            ((!vs_ubo_dirty && m_last_vs_ubo_src == vs_ubo_data) ||
             std::memcmp(m_ubo_arena.data() + m_last_vs_ubo_offset, vs_ubo_data, vs_ubo_size) == 0);
        if (!same_as_last)
        {
            m_last_vs_ubo_offset = m_ubo_arena.append(vs_ubo_data, vs_ubo_size, 16u);
            m_last_vs_ubo_size = vs_ubo_size;
            m_has_last_vs_ubo = true;
        }
        m_last_vs_ubo_src = vs_ubo_data;
        draw.vs_ubo_offset = m_last_vs_ubo_offset;
        draw.vs_ubo_size = vs_ubo_size;
    }

    if (ps_ubo_data && ps_ubo_size > 0)
    {
        const bool same_as_last =
            m_has_last_ps_ubo && m_last_ps_ubo_size == ps_ubo_size &&
            ((!ps_ubo_dirty && m_last_ps_ubo_src == ps_ubo_data) ||
             std::memcmp(m_ubo_arena.data() + m_last_ps_ubo_offset, ps_ubo_data, ps_ubo_size) == 0);
        if (!same_as_last)
        {
            m_last_ps_ubo_offset = m_ubo_arena.append(ps_ubo_data, ps_ubo_size, 16u);
            m_last_ps_ubo_size = ps_ubo_size;
            m_has_last_ps_ubo = true;
        }
        m_last_ps_ubo_src = ps_ubo_data;
        draw.ps_ubo_offset = m_last_ps_ubo_offset;
        draw.ps_ubo_size = ps_ubo_size;
    }

    if (vs_samplers && vs_sampler_count > 0)
    {
        const bool same_as_last =
            m_has_last_vs_samplers && m_last_vs_sampler_count == vs_sampler_count &&
            SamplerBindingsEqual(m_sampler_arena.data() + m_last_vs_sampler_start, vs_samplers, vs_sampler_count);
        if (!same_as_last)
        {
            m_last_vs_sampler_start = static_cast<uint32_t>(m_sampler_arena.size());
            m_last_vs_sampler_count = vs_sampler_count;
            m_sampler_arena.insert(m_sampler_arena.end(), vs_samplers, vs_samplers + vs_sampler_count);
            m_has_last_vs_samplers = true;
        }
        draw.vs_sampler_start = m_last_vs_sampler_start;
        draw.vs_sampler_count = m_last_vs_sampler_count;
    }
    if (ps_samplers && ps_sampler_count > 0)
    {
        const bool same_as_last =
            m_has_last_ps_samplers && m_last_ps_sampler_count == ps_sampler_count &&
            SamplerBindingsEqual(m_sampler_arena.data() + m_last_ps_sampler_start, ps_samplers, ps_sampler_count);
        if (!same_as_last)
        {
            m_last_ps_sampler_start = static_cast<uint32_t>(m_sampler_arena.size());
            m_last_ps_sampler_count = ps_sampler_count;
            m_sampler_arena.insert(m_sampler_arena.end(), ps_samplers, ps_samplers + ps_sampler_count);
            m_has_last_ps_samplers = true;
        }
        draw.ps_sampler_start = m_last_ps_sampler_start;
        draw.ps_sampler_count = m_last_ps_sampler_count;
    }

    const bool has_pending_target_clear =
        (!m_pending_color_clears.empty() || !m_pending_depth_clears.empty()) && HasPendingClearForTargets(targets);
    const bool need_new_pass = m_ops.empty() || m_ops.back().kind != TapeOp::Kind::RenderPass || m_passes.empty() ||
                               !(m_passes.back().key == targets) ||
                               (has_pending_target_clear && !m_passes.back().draws.empty());
    if (need_new_pass)
    {
        RenderPassNode node{};
        node.key = targets;
        m_ops.push_back(TapeOp{TapeOp::Kind::RenderPass, static_cast<uint32_t>(m_passes.size())});
        m_passes.push_back(std::move(node));
    }

    if (has_pending_target_clear)
        FoldPendingClearsIntoPass(m_passes.back());

    m_passes.back().draws.push_back(draw);
}

bool SdlGpuCommandTape::Flush(SDL_Window* window, bool window_claimed, SDL_GPUTexture* present_src, uint32_t present_w,
                              uint32_t present_h, ImDrawData* imgui_draw_data)
{
    if (!m_device)
    {
        CancelFrame();
        return false;
    }

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (!cmd)
    {
        Msg("! [sdl][gpu][error]: SdlGpuCommandTape::Flush SDL_AcquireGPUCommandBuffer failed: %s", SDL_GetError());
        CancelFrame();
        return false;
    }

    SDL_GPUTexture* swapchain_tex = nullptr;
    Uint32 sw_w = 0;
    Uint32 sw_h = 0;
    if (window_claimed && window)
    {
        if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &swapchain_tex, &sw_w, &sw_h))
        {
            Msg("! [sdl][gpu][error]: SDL_WaitAndAcquireGPUSwapchainTexture failed: %s", SDL_GetError());
            swapchain_tex = nullptr;
        }
    }

    // Step 1: ImGui draw data preparation (uploads ImGui VB/IB before render passes).
    bool imgui_prepared = false;
    if (imgui_draw_data && imgui_draw_data->Valid && imgui_draw_data->TotalVtxCount > 0 && swapchain_tex && sw_w > 0 &&
        sw_h > 0 && ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().BackendRendererUserData != nullptr)
    {
        const int fb_width = static_cast<int>(imgui_draw_data->DisplaySize.x * imgui_draw_data->FramebufferScale.x);
        const int fb_height = static_cast<int>(imgui_draw_data->DisplaySize.y * imgui_draw_data->FramebufferScale.y);
        bool textures_ok = (imgui_draw_data->Textures != nullptr);
        if (textures_ok)
        {
            for (const ImTextureData* tex : *imgui_draw_data->Textures)
            {
                if (tex && tex->Status == ImTextureStatus_Destroyed)
                {
                    textures_ok = false;
                    break;
                }
            }
        }
        if (fb_width > 0 && fb_height > 0 && textures_ok)
        {
            ImGui_ImplSDLGPU3_PrepareDrawData(imgui_draw_data, cmd);
            bool post_textures_ok = (imgui_draw_data->Textures != nullptr);
            if (post_textures_ok)
            {
                for (const ImTextureData* tex : *imgui_draw_data->Textures)
                {
                    if (tex && (tex->Status != ImTextureStatus_OK || tex->GetTexID() == ImTextureID_Invalid))
                    {
                        post_textures_ok = false;
                        break;
                    }
                }
            }
            imgui_prepared = post_textures_ok;
        }
    }

    // Step 2: Single batched SDL_GPUCopyPass (stream rings + staging buffers + textures/Theora).
    const bool has_staging_uploads = !m_upload_staging.empty();
    if (has_staging_uploads)
    {
        const uint32_t needed = static_cast<uint32_t>(m_upload_staging.size);
        if (m_upload_transfer_caps[m_ring_index] < needed)
        {
            if (m_upload_transfers[m_ring_index])
                SDL_ReleaseGPUTransferBuffer(m_device, m_upload_transfers[m_ring_index]);

            SDL_GPUTransferBufferCreateInfo tb_info{};
            tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            tb_info.size = std::max(needed, 65536u);
            m_upload_transfers[m_ring_index] = SDL_CreateGPUTransferBuffer(m_device, &tb_info);
            m_upload_transfer_caps[m_ring_index] = m_upload_transfers[m_ring_index] ? tb_info.size : 0u;
        }

        if (m_upload_transfers[m_ring_index])
        {
            void* mapped = SDL_MapGPUTransferBuffer(m_device, m_upload_transfers[m_ring_index], false);
            if (mapped)
            {
                std::memcpy(mapped, m_upload_staging.data(), needed);
                SDL_UnmapGPUTransferBuffer(m_device, m_upload_transfers[m_ring_index]);
            }
        }
    }

    SDL_GPUCopyPass* copy_pass = SDL_BeginGPUCopyPass(cmd);
    if (copy_pass)
    {
        for (SdlGpuStreamRing* ring : m_stream_rings)
            ring->FlushToCopyPass(m_device, copy_pass);

        SDL_GPUTransferBuffer* staging_tb = m_upload_transfers[m_ring_index];
        if (staging_tb)
        {
            for (const auto& op : m_buffer_uploads)
            {
                const SDL_GPUTransferBufferLocation src{staging_tb, op.src_offset};
                const SDL_GPUBufferRegion dst{op.dst, op.dst_offset, op.size};
                SDL_UploadToGPUBuffer(copy_pass, &src, &dst, op.cycle);
            }
            for (const auto& op : m_texture_uploads)
            {
                SDL_GPUTextureTransferInfo src{};
                src.transfer_buffer = staging_tb;
                src.offset = op.src_offset;
                // 0, 0 = tightly packed (avoids Vulkan bufferRowLength block-alignment UB on 1x1/2x2 BCn mips).
                src.pixels_per_row = 0;
                src.rows_per_layer = 0;

                SDL_GPUTextureRegion dst{};
                dst.texture = op.dst;
                dst.mip_level = op.mip_level;
                dst.layer = op.layer;
                dst.w = op.width;
                dst.h = op.height;
                dst.d = op.depth;
                SDL_UploadToGPUTexture(copy_pass, &src, &dst, false);
            }
        }

        SDL_EndGPUCopyPass(copy_pass);
    }

    for (const auto& op : m_texture_uploads)
    {
        if (op.generate_mipmaps && op.dst)
            SDL_GenerateMipmapsForGPUTexture(cmd, op.dst);
    }

    // Step 3: Chronological sequence of coalesced SDL_GPURenderPass nodes and mid-frame blits/resolves.
    FlushAllPendingClears();
    for (const auto& tape_op : m_ops)
    {
        if (tape_op.kind == TapeOp::Kind::Blit)
        {
            const auto& blit = m_blits[tape_op.index];
            SDL_GPUBlitInfo info{};
            info.source.texture = blit.src;
            info.source.w = blit.src_w;
            info.source.h = blit.src_h;
            info.destination.texture = blit.dst;
            info.destination.w = blit.dst_w;
            info.destination.h = blit.dst_h;
            info.load_op = SDL_GPU_LOADOP_DONT_CARE;
            info.flip_mode = SDL_FLIP_NONE;
            info.filter = SDL_GPU_FILTER_NEAREST;
            SDL_BlitGPUTexture(cmd, &info);
            continue;
        }

        const auto& node = m_passes[tape_op.index];
        bool any_clear = node.clears.clear_depth || node.clears.clear_stencil;
        uint32_t num_colors = 0;
        for (uint32_t i = 0; i < 4; ++i)
        {
            if (node.key.color[i] != nullptr)
                num_colors = i + 1;
            if (node.clears.clear_color[i])
                any_clear = true;
        }
        if (node.draws.empty() && !any_clear)
            continue;

        SDL_GPUColorTargetInfo color_infos[4]{};
        for (uint32_t i = 0; i < num_colors; ++i)
        {
            color_infos[i].texture = node.key.color[i];
            color_infos[i].clear_color = node.clears.clear_colors[i];
            color_infos[i].load_op = node.clears.clear_color[i] ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            color_infos[i].store_op = SDL_GPU_STOREOP_STORE;
            color_infos[i].cycle = false;
        }

        SDL_GPUDepthStencilTargetInfo depth_info{};
        const bool has_depth = (node.key.depth != nullptr);
        if (has_depth)
        {
            depth_info.texture = node.key.depth;
            depth_info.clear_depth = node.clears.depth_value;
            depth_info.clear_stencil = node.clears.stencil_value;
            depth_info.load_op = node.clears.clear_depth ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            depth_info.store_op = SDL_GPU_STOREOP_STORE;
            depth_info.stencil_load_op = node.clears.clear_stencil ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            depth_info.stencil_store_op = SDL_GPU_STOREOP_STORE;
            depth_info.cycle = false;
        }

        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, num_colors ? color_infos : nullptr, num_colors,
                                                         has_depth ? &depth_info : nullptr);
        if (!pass)
            continue;

        SDL_GPUGraphicsPipeline* cur_pipe = nullptr;
        bool has_cur_viewport = false;
        SDL_GPUViewport cur_viewport{};
        bool has_cur_scissor = false;
        SDL_Rect cur_scissor{};
        bool has_cur_stencil_ref = false;
        uint8_t cur_stencil_ref = 0;
        bool has_cur_vb = false;
        SDL_GPUBuffer* cur_vb = nullptr;
        uint32_t cur_vb_offset = 0;
        bool has_cur_ib = false;
        SDL_GPUBuffer* cur_ib = nullptr;
        bool has_cur_vs_ubo = false;
        uint32_t cur_vs_ubo_offset = 0;
        uint32_t cur_vs_ubo_size = 0;
        bool has_cur_ps_ubo = false;
        uint32_t cur_ps_ubo_offset = 0;
        uint32_t cur_ps_ubo_size = 0;
        bool has_cur_vs_samplers = false;
        uint32_t cur_vs_sampler_start = 0;
        uint32_t cur_vs_sampler_count = 0;
        bool has_cur_ps_samplers = false;
        uint32_t cur_ps_sampler_start = 0;
        uint32_t cur_ps_sampler_count = 0;

        for (const auto& dc : node.draws)
        {
            if (dc.pipeline != cur_pipe)
            {
                SDL_BindGPUGraphicsPipeline(pass, dc.pipeline);
                cur_pipe = dc.pipeline;
            }

            if (!has_cur_viewport || dc.viewport.x != cur_viewport.x || dc.viewport.y != cur_viewport.y ||
                dc.viewport.w != cur_viewport.w || dc.viewport.h != cur_viewport.h ||
                dc.viewport.min_depth != cur_viewport.min_depth || dc.viewport.max_depth != cur_viewport.max_depth)
            {
                SDL_SetGPUViewport(pass, &dc.viewport);
                cur_viewport = dc.viewport;
                has_cur_viewport = true;
            }

            const SDL_Rect scissor = dc.has_scissor
                                         ? dc.scissor
                                         : SDL_Rect{static_cast<int>(dc.viewport.x), static_cast<int>(dc.viewport.y),
                                                    static_cast<int>(dc.viewport.w), static_cast<int>(dc.viewport.h)};
            if (!has_cur_scissor || scissor.x != cur_scissor.x || scissor.y != cur_scissor.y ||
                scissor.w != cur_scissor.w || scissor.h != cur_scissor.h)
            {
                SDL_SetGPUScissor(pass, &scissor);
                cur_scissor = scissor;
                has_cur_scissor = true;
            }

            if (dc.has_stencil_ref && (!has_cur_stencil_ref || dc.stencil_ref != cur_stencil_ref))
            {
                SDL_SetGPUStencilReference(pass, dc.stencil_ref);
                cur_stencil_ref = dc.stencil_ref;
                has_cur_stencil_ref = true;
            }

            if (dc.vb && (!has_cur_vb || dc.vb != cur_vb || dc.vb_offset != cur_vb_offset))
            {
                const SDL_GPUBufferBinding vb_bind{dc.vb, dc.vb_offset};
                SDL_BindGPUVertexBuffers(pass, 0, &vb_bind, 1);
                cur_vb = dc.vb;
                cur_vb_offset = dc.vb_offset;
                has_cur_vb = true;
            }

            if (dc.vs_ubo_size > 0 &&
                (!has_cur_vs_ubo || dc.vs_ubo_offset != cur_vs_ubo_offset || dc.vs_ubo_size != cur_vs_ubo_size))
            {
                SDL_PushGPUVertexUniformData(cmd, 0, m_ubo_arena.data() + dc.vs_ubo_offset, dc.vs_ubo_size);
                cur_vs_ubo_offset = dc.vs_ubo_offset;
                cur_vs_ubo_size = dc.vs_ubo_size;
                has_cur_vs_ubo = true;
            }
            if (dc.ps_ubo_size > 0 &&
                (!has_cur_ps_ubo || dc.ps_ubo_offset != cur_ps_ubo_offset || dc.ps_ubo_size != cur_ps_ubo_size))
            {
                SDL_PushGPUFragmentUniformData(cmd, 0, m_ubo_arena.data() + dc.ps_ubo_offset, dc.ps_ubo_size);
                cur_ps_ubo_offset = dc.ps_ubo_offset;
                cur_ps_ubo_size = dc.ps_ubo_size;
                has_cur_ps_ubo = true;
            }

            if (dc.vs_sampler_count > 0 && (!has_cur_vs_samplers || dc.vs_sampler_start != cur_vs_sampler_start ||
                                            dc.vs_sampler_count != cur_vs_sampler_count))
            {
                SDL_BindGPUVertexSamplers(pass, 0, m_sampler_arena.data() + dc.vs_sampler_start, dc.vs_sampler_count);
                cur_vs_sampler_start = dc.vs_sampler_start;
                cur_vs_sampler_count = dc.vs_sampler_count;
                has_cur_vs_samplers = true;
            }
            if (dc.ps_sampler_count > 0 && (!has_cur_ps_samplers || dc.ps_sampler_start != cur_ps_sampler_start ||
                                            dc.ps_sampler_count != cur_ps_sampler_count))
            {
                SDL_BindGPUFragmentSamplers(pass, 0, m_sampler_arena.data() + dc.ps_sampler_start, dc.ps_sampler_count);
                cur_ps_sampler_start = dc.ps_sampler_start;
                cur_ps_sampler_count = dc.ps_sampler_count;
                has_cur_ps_samplers = true;
            }

            if (dc.indexed && dc.ib)
            {
                if (!has_cur_ib || dc.ib != cur_ib)
                {
                    const SDL_GPUBufferBinding ib_bind{dc.ib, 0};
                    SDL_BindGPUIndexBuffer(pass, &ib_bind, SDL_GPU_INDEXELEMENTSIZE_16BIT);
                    cur_ib = dc.ib;
                    has_cur_ib = true;
                }
                SDL_DrawGPUIndexedPrimitives(pass, dc.index_count, 1, dc.first_index, dc.vertex_offset, 0);
            }
            else
            {
                SDL_DrawGPUPrimitives(pass, dc.vertex_count, 1, dc.first_vertex, 0);
            }
        }

        SDL_EndGPURenderPass(pass);
    }

    // Step 4: Blit offscreen backbuffer into swapchain texture with SDL_FLIP_VERTICAL.
    if (swapchain_tex && sw_w > 0 && sw_h > 0)
    {
        if (present_src && present_w > 0 && present_h > 0)
        {
            SDL_GPUBlitInfo blit{};
            blit.source.texture = present_src;
            blit.source.w = present_w;
            blit.source.h = present_h;
            blit.destination.texture = swapchain_tex;
            blit.destination.w = sw_w;
            blit.destination.h = sw_h;
            blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
            blit.flip_mode = SDL_FLIP_VERTICAL;
            blit.filter = (present_w == sw_w && present_h == sw_h) ? SDL_GPU_FILTER_NEAREST : SDL_GPU_FILTER_LINEAR;
            SDL_BlitGPUTexture(cmd, &blit);
        }

        // Step 5: Swapchain SDL_GPURenderPass running ImGui overlay.
        if (imgui_prepared)
        {
            SDL_GPUColorTargetInfo sw_info{};
            sw_info.texture = swapchain_tex;
            sw_info.clear_color = SDL_FColor{0.f, 0.f, 0.f, 1.f};
            sw_info.load_op = present_src ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR;
            sw_info.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPURenderPass* sw_pass = SDL_BeginGPURenderPass(cmd, &sw_info, 1, nullptr);
            if (sw_pass)
            {
                ImGui_ImplSDLGPU3_RenderDrawData(imgui_draw_data, cmd, sw_pass);
                SDL_EndGPURenderPass(sw_pass);
            }
        }
    }

    m_frame_fences[m_ring_index] = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!m_frame_fences[m_ring_index])
        Msg("! [sdl][gpu][error]: SDL_SubmitGPUCommandBufferAndAcquireFence failed: %s", SDL_GetError());

    m_ring_index = (m_ring_index + 1) % RING_COUNT;
    m_ops.clear();
    m_passes.clear();
    m_pending_color_clears.clear();
    m_pending_depth_clears.clear();
    m_buffer_uploads.clear();
    m_texture_uploads.clear();
    m_blits.clear();
    m_upload_staging.clear();
    m_ubo_arena.clear();
    m_sampler_arena.clear();
    ResetDedupState();
    m_recording = false;
    return true;
}

void SdlGpuCommandTape::ExecuteImmediateClearRT(SDL_GPUTexture* rt, const SDL_FColor& color)
{
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (!cmd)
        return;
    SDL_GPUColorTargetInfo ci{};
    ci.texture = rt;
    ci.clear_color = color;
    ci.load_op = SDL_GPU_LOADOP_CLEAR;
    ci.store_op = SDL_GPU_STOREOP_STORE;
    if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ci, 1, nullptr))
        SDL_EndGPURenderPass(pass);
    SDL_SubmitGPUCommandBuffer(cmd);
}

void SdlGpuCommandTape::ExecuteImmediateClearZB(SDL_GPUTexture* zb, float depth, bool clear_stencil, uint8_t stencil)
{
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (!cmd)
        return;
    SDL_GPUDepthStencilTargetInfo di{};
    di.texture = zb;
    di.clear_depth = depth;
    di.clear_stencil = stencil;
    di.load_op = SDL_GPU_LOADOP_CLEAR;
    di.store_op = SDL_GPU_STOREOP_STORE;
    di.stencil_load_op = clear_stencil ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
    di.stencil_store_op = SDL_GPU_STOREOP_STORE;
    if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &di))
        SDL_EndGPURenderPass(pass);
    SDL_SubmitGPUCommandBuffer(cmd);
}

void SdlGpuCommandTape::ExecuteImmediateBufferUpload(SDL_GPUBuffer* dst, uint32_t dst_offset, const void* data,
                                                     uint32_t size, bool cycle)
{
    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = std::max<uint32_t>(size, 4u);
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(m_device, &tb_info);
    if (!tb)
        return;
    if (void* mapped = SDL_MapGPUTransferBuffer(m_device, tb, false))
    {
        std::memcpy(mapped, data, size);
        SDL_UnmapGPUTransferBuffer(m_device, tb);
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (cmd)
    {
        if (SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd))
        {
            const SDL_GPUTransferBufferLocation src{tb, 0};
            const SDL_GPUBufferRegion region{dst, dst_offset, size};
            SDL_UploadToGPUBuffer(copy, &src, &region, cycle);
            SDL_EndGPUCopyPass(copy);
        }
        SDL_SubmitGPUCommandBuffer(cmd);
    }
    SDL_ReleaseGPUTransferBuffer(m_device, tb);
}

void SdlGpuCommandTape::ExecuteImmediateTextureUpload(SDL_GPUTexture* dst, uint32_t width, uint32_t height,
                                                      uint32_t depth, uint32_t mip_level, uint32_t layer,
                                                      const void* data, uint32_t size, bool generate_mipmaps)
{
    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = std::max<uint32_t>(size, 4u);
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(m_device, &tb_info);
    if (!tb)
        return;
    if (void* mapped = SDL_MapGPUTransferBuffer(m_device, tb, false))
    {
        std::memcpy(mapped, data, size);
        SDL_UnmapGPUTransferBuffer(m_device, tb);
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (cmd)
    {
        if (SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd))
        {
            SDL_GPUTextureTransferInfo src{};
            src.transfer_buffer = tb;
            src.offset = 0;
            src.pixels_per_row = 0;
            src.rows_per_layer = 0;

            SDL_GPUTextureRegion region{};
            region.texture = dst;
            region.mip_level = mip_level;
            region.layer = layer;
            region.w = width;
            region.h = height;
            region.d = depth;
            SDL_UploadToGPUTexture(copy, &src, &region, false);
            SDL_EndGPUCopyPass(copy);
        }
        if (generate_mipmaps)
            SDL_GenerateMipmapsForGPUTexture(cmd, dst);
        if (SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd))
        {
            SDL_WaitForGPUFences(m_device, true, &fence, 1);
            SDL_ReleaseGPUFence(m_device, fence);
        }
    }
    SDL_ReleaseGPUTransferBuffer(m_device, tb);
}
} // namespace xray::render
