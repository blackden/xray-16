#pragma once

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct ImDrawData;

namespace xray::render
{
class SdlGpuCommandTape;

class SdlGpuStreamRing
{
public:
    static constexpr uint32_t RING_COUNT = 3;

    SdlGpuStreamRing() = default;
    ~SdlGpuStreamRing();

    SdlGpuStreamRing(const SdlGpuStreamRing&) = delete;
    SdlGpuStreamRing& operator=(const SdlGpuStreamRing&) = delete;

    bool Create(SDL_GPUDevice* device, SDL_GPUBufferUsageFlags usage, uint32_t size_bytes, const char* debug_name);
    void Destroy(SDL_GPUDevice* device);

    void BeginFrame(uint32_t ring_index) noexcept;
    void* Map(SDL_GPUDevice* device, uint32_t offset, uint32_t size_bytes, bool flush);
    void Unmap(SDL_GPUDevice* device);

    void FlushToCopyPass(SDL_GPUDevice* device, SDL_GPUCopyPass* copy_pass);

    [[nodiscard]] SDL_GPUBuffer* Buffer() const noexcept { return m_gpu_buffer; }
    [[nodiscard]] uint32_t Size() const noexcept { return m_size; }
    [[nodiscard]] bool IsValid() const noexcept { return m_gpu_buffer != nullptr; }

private:
    SDL_GPUBuffer* m_gpu_buffer{};
    std::array<SDL_GPUTransferBuffer*, RING_COUNT> m_transfers{};
    uint32_t m_size{};
    uint32_t m_ring_index{};
    uint32_t m_dirty_end{};
    uint8_t* m_mapped_ptr{};
};

struct SdlGpuPassTargetKey
{
    std::array<SDL_GPUTexture*, 4> color{};
    SDL_GPUTexture* depth{};
    uint32_t target_w{};
    uint32_t target_h{};

    bool operator==(const SdlGpuPassTargetKey& o) const noexcept { return color == o.color && depth == o.depth; }
};

struct SdlGpuDrawRecord
{
    SDL_GPUGraphicsPipeline* pipeline{};
    SDL_GPUViewport viewport{};
    bool has_scissor{};
    SDL_Rect scissor{};
    bool has_stencil_ref{};
    uint8_t stencil_ref{};

    SDL_GPUBuffer* vb{};
    uint32_t vb_offset{};
    SDL_GPUBuffer* ib{};

    uint32_t vs_ubo_offset{};
    uint32_t vs_ubo_size{};
    uint32_t ps_ubo_offset{};
    uint32_t ps_ubo_size{};

    uint32_t vs_sampler_start{};
    uint32_t vs_sampler_count{};
    uint32_t ps_sampler_start{};
    uint32_t ps_sampler_count{};

    bool indexed{};
    uint32_t index_count{};
    uint32_t first_index{};
    int32_t vertex_offset{};
    uint32_t vertex_count{};
    uint32_t first_vertex{};
};

[[nodiscard]] bool ClampDrawRectsToTarget(SdlGpuDrawRecord& draw, uint32_t rt_w, uint32_t rt_h) noexcept;

class SdlGpuCommandTape
{
public:
    static constexpr uint32_t RING_COUNT = SdlGpuStreamRing::RING_COUNT;
    static constexpr uint32_t kMaxBatchStagingBytes = 64u * 1024u * 1024u;

    SdlGpuCommandTape() = default;
    ~SdlGpuCommandTape();

    SdlGpuCommandTape(const SdlGpuCommandTape&) = delete;
    SdlGpuCommandTape& operator=(const SdlGpuCommandTape&) = delete;

    void Initialize(SDL_GPUDevice* device);
    void Shutdown();

    void RegisterStreamRing(SdlGpuStreamRing* ring);
    void UnregisterStreamRing(SdlGpuStreamRing* ring);

    void BeginUploadBatch();
    void EndUploadBatch();
    [[nodiscard]] bool IsUploadBatchActive() const noexcept { return m_upload_batch_active; }

    void BeginFrame();
    [[nodiscard]] bool IsRecording() const noexcept { return m_recording; }
    [[nodiscard]] uint32_t RingIndex() const noexcept { return m_ring_index; }

    void QueueBufferUpload(SDL_GPUBuffer* dst, uint32_t dst_offset, const void* data, uint32_t size_bytes, bool cycle);
    void QueueTextureUpload(SDL_GPUTexture* dst, uint32_t width, uint32_t height, uint32_t depth, uint32_t mip_level,
                            uint32_t layer, const void* data, uint32_t size_bytes, bool generate_mipmaps = false);

    void RecordClearRT(SDL_GPUTexture* rt, const SDL_FColor& color);
    void RecordClearZB(SDL_GPUTexture* zb, float depth, bool clear_stencil, uint8_t stencil);
    void RecordBlit(SDL_GPUTexture* src, uint32_t src_w, uint32_t src_h, SDL_GPUTexture* dst, uint32_t dst_w,
                    uint32_t dst_h);

    void RecordDraw(const SdlGpuPassTargetKey& targets, SdlGpuDrawRecord draw, const void* vs_ubo_data,
                    uint32_t vs_ubo_size, bool vs_ubo_dirty, const void* ps_ubo_data, uint32_t ps_ubo_size,
                    bool ps_ubo_dirty, const SDL_GPUTextureSamplerBinding* vs_samplers, uint32_t vs_sampler_count,
                    const SDL_GPUTextureSamplerBinding* ps_samplers, uint32_t ps_sampler_count);

    bool Flush(SDL_Window* window, bool window_claimed, SDL_GPUTexture* present_src, uint32_t present_w,
               uint32_t present_h, ImDrawData* imgui_draw_data);

    void CancelFrame();

private:
    struct ClearState
    {
        std::array<bool, 4> clear_color{};
        std::array<SDL_FColor, 4> clear_colors{};
        bool clear_depth{};
        float depth_value{1.0f};
        bool clear_stencil{};
        uint8_t stencil_value{0};
    };

    struct RenderPassNode
    {
        SdlGpuPassTargetKey key;
        ClearState clears;
        std::vector<SdlGpuDrawRecord> draws;
    };

    struct BufferUploadOp
    {
        SDL_GPUBuffer* dst{};
        uint32_t dst_offset{};
        uint32_t src_offset{};
        uint32_t size{};
        bool cycle{};
    };

    struct TextureUploadOp
    {
        SDL_GPUTexture* dst{};
        uint32_t width{};
        uint32_t height{};
        uint32_t depth{1};
        uint32_t mip_level{};
        uint32_t layer{};
        uint32_t src_offset{};
        uint32_t size{};
        bool generate_mipmaps{};
    };

    struct BlitOp
    {
        SDL_GPUTexture* src{};
        uint32_t src_w{};
        uint32_t src_h{};
        SDL_GPUTexture* dst{};
        uint32_t dst_w{};
        uint32_t dst_h{};
    };

    struct TapeOp
    {
        enum class Kind : uint8_t
        {
            RenderPass = 0,
            Blit = 1,
        };
        Kind kind{Kind::RenderPass};
        uint32_t index{};
    };

    struct PendingColorClear
    {
        SDL_GPUTexture* rt{};
        SDL_FColor color{};
    };

    struct PendingDepthClear
    {
        SDL_GPUTexture* zb{};
        float depth{1.0f};
        bool clear_depth{};
        bool clear_stencil{};
        uint8_t stencil{0};
    };

    struct RawByteSlab
    {
        std::unique_ptr<uint8_t[]> ptr;
        size_t size{};
        size_t capacity{};

        [[nodiscard]] uint8_t* data() noexcept { return ptr.get(); }
        [[nodiscard]] const uint8_t* data() const noexcept { return ptr.get(); }
        [[nodiscard]] bool empty() const noexcept { return size == 0; }
        void clear() noexcept { size = 0; }
        void release() noexcept;
        uint32_t append(const void* src, uint32_t bytes, size_t alignment = 1);
    };

    void ResetDedupState() noexcept;
    void FlushPendingClearForTexture(SDL_GPUTexture* tex);
    void FlushAllPendingClears();
    void FlushUploadChunk();
    [[nodiscard]] bool HasPendingClearForTargets(const SdlGpuPassTargetKey& targets) const noexcept;
    void FoldPendingClearsIntoPass(RenderPassNode& pass);

    void ExecuteImmediateClearRT(SDL_GPUTexture* rt, const SDL_FColor& color);
    void ExecuteImmediateClearZB(SDL_GPUTexture* zb, float depth, bool clear_stencil, uint8_t stencil);
    void ExecuteImmediateBufferUpload(SDL_GPUBuffer* dst, uint32_t dst_offset, const void* data, uint32_t size,
                                      bool cycle);
    void ExecuteImmediateTextureUpload(SDL_GPUTexture* dst, uint32_t width, uint32_t height, uint32_t depth,
                                       uint32_t mip_level, uint32_t layer, const void* data, uint32_t size,
                                       bool generate_mipmaps);

    SDL_GPUDevice* m_device{};
    std::array<SDL_GPUFence*, RING_COUNT> m_frame_fences{};
    std::array<SDL_GPUTransferBuffer*, RING_COUNT> m_upload_transfers{};
    std::array<uint32_t, RING_COUNT> m_upload_transfer_caps{};
    uint32_t m_ring_index{};
    bool m_recording{};
    bool m_upload_batch_active{};

    std::vector<SdlGpuStreamRing*> m_stream_rings;

    RawByteSlab m_upload_staging;
    std::vector<BufferUploadOp> m_buffer_uploads;
    std::vector<TextureUploadOp> m_texture_uploads;
    std::vector<BlitOp> m_blits;
    std::vector<RenderPassNode> m_passes;
    std::vector<TapeOp> m_ops;
    std::vector<PendingColorClear> m_pending_color_clears;
    std::vector<PendingDepthClear> m_pending_depth_clears;

    RawByteSlab m_ubo_arena;
    std::vector<SDL_GPUTextureSamplerBinding> m_sampler_arena;
    const void* m_last_vs_ubo_src{};
    uint32_t m_last_vs_ubo_offset{};
    uint32_t m_last_vs_ubo_size{};
    bool m_has_last_vs_ubo{};
    const void* m_last_ps_ubo_src{};
    uint32_t m_last_ps_ubo_offset{};
    uint32_t m_last_ps_ubo_size{};
    bool m_has_last_ps_ubo{};
    uint32_t m_last_vs_sampler_start{};
    uint32_t m_last_vs_sampler_count{};
    bool m_has_last_vs_samplers{};
    uint32_t m_last_ps_sampler_start{};
    uint32_t m_last_ps_sampler_count{};
    bool m_has_last_ps_samplers{};
};
} // namespace xray::render
