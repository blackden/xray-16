#pragma once

#include "render/backend_sdl_gpu/SdlGpuCommandTape.hpp"
#include "render/backend_sdl_gpu/SdlGpuDevice.hpp"
#include "render/backend_sdl_gpu/SdlGpuPsoCache.hpp"
#include "render/backend_sdl_gpu/SdlGpuShaderCache.hpp"
#include "shared/HWCaps.h"
#include "SdlGpuState.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <unordered_map>

struct ImDrawData;

namespace xray::render::RENDER_NAMESPACE
{
// TSan-safe lock-free single-slot MRU using an atomic-payload seqlock (zero mutex, zero _tlv_get_addr).
template <typename KeyT, typename ValT> struct SdlGpuLockFreeMru
{
    mutable std::atomic<u64> seq{0}; // even = stable, odd = updating
    mutable std::atomic<KeyT> key{nullptr};
    mutable std::atomic<ValT> val{nullptr};

    [[nodiscard]] ValT Lookup(KeyT k) const noexcept
    {
        if (!k)
            return nullptr;
        const u64 s1 = seq.load(std::memory_order_acquire);
        if (s1 & 1u)
            return nullptr;
        const KeyT cached_k = key.load(std::memory_order_relaxed);
        const ValT cached_v = val.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        const u64 s2 = seq.load(std::memory_order_relaxed);
        if (s1 == s2 && cached_k == k)
            return cached_v;
        return nullptr;
    }

    void Store(KeyT k, ValT v) const noexcept
    {
        u64 s = seq.load(std::memory_order_relaxed);
        if ((s & 1u) || !seq.compare_exchange_weak(s, s + 1u, std::memory_order_acquire, std::memory_order_relaxed))
            return;
        key.store(k, std::memory_order_relaxed);
        val.store(v, std::memory_order_relaxed);
        seq.store(s + 2u, std::memory_order_release);
    }

    void Invalidate() const noexcept
    {
        u64 s = seq.load(std::memory_order_relaxed);
        while (true)
        {
            if (s & 1u)
            {
                s = seq.load(std::memory_order_relaxed);
                continue;
            }
            if (seq.compare_exchange_weak(s, s + 1u, std::memory_order_acquire, std::memory_order_relaxed))
                break;
        }
        key.store(nullptr, std::memory_order_relaxed);
        val.store(nullptr, std::memory_order_relaxed);
        seq.store(s + 2u, std::memory_order_release);
    }
};

struct SdlGpuTextureMeta
{
    SDL_GPUTextureFormat format{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM};
    SDL_GPUTextureType type{SDL_GPU_TEXTURETYPE_2D};
    u32 width{};
    u32 height{};
    bool is_depth{};
};

struct SdlGpuWidenedVB
{
    SDL_GPUBuffer* buffer{};
    xr_vector<SDL_GPUVertexAttribute> attrs;
    u32 stride{};
};

struct SdlGpuContextState
{
    BOOL z_write{TRUE};
    SdlGpuBlendDesc blend{};
    SdlGpuSamplerKey samplers[CTexture::mtMaxCombinedShaderTextures]{};
    SDL_GPUSampler* resolved_samplers[CTexture::mtMaxCombinedShaderTextures]{};
    u64 resolved_sampler_gen[CTexture::mtMaxCombinedShaderTextures]{};
    float resolved_lod_bias[CTexture::mtMaxCombinedShaderTextures]{};
    bool resolved_sampler_valid[CTexture::mtMaxCombinedShaderTextures]{};
    SDL_GPUViewport viewport{};
    bool has_viewport{false};
    SDL_Rect scissor{};
    bool has_scissor{false};

    void Reset() noexcept
    {
        z_write = TRUE;
        blend = SdlGpuBlendDesc{};
        for (u32 i = 0; i < CTexture::mtMaxCombinedShaderTextures; ++i)
        {
            samplers[i] = SdlGpuSamplerKey{};
            resolved_samplers[i] = nullptr;
            resolved_sampler_gen[i] = 0;
            resolved_lod_bias[i] = 0.f;
            resolved_sampler_valid[i] = false;
        }
        viewport = SDL_GPUViewport{};
        has_viewport = false;
        scissor = SDL_Rect{};
        has_scissor = false;
    }
};

class CHW final : public ::xray::render::SdlGpuHW
{
public:
    static constexpr u32 IMM_CTX_ID = 0;

    CHW() = default;
    ~CHW();

    bool CreateDevice(SDL_Window* sdl_window, bool debug_mode = DEFAULT_DEBUG_MODE);
    void DestroyDevice();
    void Reset();
    void UpdateSwapchainPresentMode();

    static std::pair<u32, u32> GetSurfaceSize();

    void BeginScene();
    void EndScene();
    void Present();

    void BeginPixEvent(pcstr name) const;
    void EndPixEvent() const;

    [[nodiscard]] SDL_GPUDevice* GetGpuDevice() const noexcept { return GpuDevice(); }

    void InitImGui();
    void ShutdownImGui();
    [[nodiscard]] bool IsImGuiInitialized() const noexcept { return m_imgui_initialized; }
    [[nodiscard]] bool IsImGuiFrameReady() const noexcept { return m_imgui_frame_ready; }
    [[nodiscard]] bool HasQueuedImGuiDrawData() const noexcept { return m_queued_imgui_draw_data != nullptr; }
    void MarkImGuiFrameReady() noexcept { m_imgui_frame_ready = true; }
    void QueueImGuiDrawData(ImDrawData* data);

    SdlGpuContextState& MutableState(u32 ctx_id) noexcept
    {
        return m_ctx_states[ctx_id < R__NUM_CONTEXTS ? ctx_id : 0u];
    }
    const SdlGpuContextState& ActiveState(u32 ctx_id) const noexcept
    {
        return m_ctx_states[ctx_id < R__NUM_CONTEXTS ? ctx_id : 0u];
    }

    [[nodiscard]] SdlGpuCommandTape& Tape() noexcept { return m_tape; }
    [[nodiscard]] SdlGpuPsoCache& PsoCache() noexcept { return m_pso_cache; }
    [[nodiscard]] std::filesystem::path PsoManifestPath() const;
    void WarmupPsoManifest();
    void SavePsoManifest() const;
    [[nodiscard]] shader_compiler::ShaderCompiler& Compiler();
    [[nodiscard]] const shader_compiler::VariantTable& Variants();
    void InvalidateVariants() noexcept { m_variants_loaded = false; }

    void RegisterShaderMeta(SDL_GPUShader* sh, std::unique_ptr<SdlGpuCompiledStage> meta);
    void UnregisterShaderMeta(SDL_GPUShader* sh);
    [[nodiscard]] const SdlGpuCompiledStage* FindShaderMeta(SDL_GPUShader* sh) const noexcept;

    void RegisterTextureMeta(SDL_GPUTexture* tex, SdlGpuTextureMeta meta);
    void UnregisterTextureMeta(SDL_GPUTexture* tex);
    [[nodiscard]] const SdlGpuTextureMeta* FindTextureMeta(SDL_GPUTexture* tex) const noexcept;

    [[nodiscard]] SDL_GPUSampler* GetOrCreateSampler(const SdlGpuSamplerKey& key);
    [[nodiscard]] u64 SamplerGeneration() const noexcept { return m_sampler_gen; }
    [[nodiscard]] SDL_GPUTexture* GetDummyTexture(shader_compiler::ReflectedTextureType type);

    void RegisterWidenedVB(SDL_GPUBuffer* orig_vb, SdlGpuWidenedVB widened);
    void UnregisterWidenedVB(SDL_GPUBuffer* orig_vb);
    [[nodiscard]] const SdlGpuWidenedVB* FindWidenedVB(SDL_GPUBuffer* orig_vb) const noexcept;

    void RegisterStreamRing(SDL_GPUBuffer* buf, std::unique_ptr<SdlGpuStreamRing> ring);
    void UnregisterStreamRing(SDL_GPUBuffer* buf);
    [[nodiscard]] SdlGpuStreamRing* FindStreamRing(SDL_GPUBuffer* buf) const noexcept;

    void RegisterStaticVBData(SDL_GPUBuffer* buf, const void* data, size_t size_bytes);
    void UnregisterStaticVBData(SDL_GPUBuffer* buf);
    [[nodiscard]] const xr_vector<u8>* FindStaticVBData(SDL_GPUBuffer* buf) const noexcept;
    [[nodiscard]] const SdlGpuCompiledStage* NullFragmentStage() const noexcept { return m_null_ps.get(); }

    void RecordShaderTiming(bool from_cache, uint64_t cache_read_ns, uint64_t compile_ns) noexcept;
    void RecordDeferredUploadStats(double cpu_ms, double gpu_ms, u32 textures_uploaded) noexcept;
    [[nodiscard]] RenderLoadStats GetLoadStats() const noexcept;
    void ResetLoadStats() noexcept;

    CHWCaps Caps;
    u32 BackBufferCount{1};
    u32 CurrentBackBuffer{0};
    SDL_Window* m_window{};

private:
    struct SamplerKeyHash
    {
        size_t operator()(const SdlGpuSamplerKey& k) const noexcept;
    };

    void CreateDummyTextures();
    void DestroyDummyTextures();
    void DestroySamplers();
    void DestroyWidenedVBs();

    SdlGpuCommandTape m_tape;
    SdlGpuPsoCache m_pso_cache;
    std::unique_ptr<shader_compiler::ShaderCompiler> m_compiler;
    shader_compiler::VariantTable m_variants;
    bool m_variants_loaded{};

    static constexpr size_t kShaderMruSlots = 4;
    static constexpr size_t kTextureMruSlots = 8;

    static size_t PtrMruSlot(const void* ptr, size_t slot_mask) noexcept
    {
        const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
        return ((addr >> 4U) ^ (addr >> 8U)) & slot_mask;
    }

    std::unordered_map<SDL_GPUShader*, std::unique_ptr<SdlGpuCompiledStage>> m_shader_meta;
    std::unordered_map<SDL_GPUTexture*, SdlGpuTextureMeta> m_texture_meta;
    std::unordered_map<SdlGpuSamplerKey, SDL_GPUSampler*, SamplerKeyHash> m_samplers;
    std::unordered_map<SDL_GPUBuffer*, SdlGpuWidenedVB> m_widened_vbs;
    std::unordered_map<SDL_GPUBuffer*, std::unique_ptr<SdlGpuStreamRing>> m_stream_rings;
    std::unordered_map<SDL_GPUBuffer*, xr_vector<u8>> m_static_vb_data;

    mutable std::array<SdlGpuLockFreeMru<SDL_GPUShader*, const SdlGpuCompiledStage*>, kShaderMruSlots>
        m_shader_meta_mru{};
    mutable std::array<SdlGpuLockFreeMru<SDL_GPUTexture*, const SdlGpuTextureMeta*>, kTextureMruSlots>
        m_texture_meta_mru{};
    mutable SdlGpuLockFreeMru<SDL_GPUBuffer*, const SdlGpuWidenedVB*> m_widened_vb_mru{};
    u64 m_sampler_gen{1};

    SDL_GPUTexture* m_dummy_2d{};
    SDL_GPUTexture* m_dummy_cube{};
    SDL_GPUTexture* m_dummy_3d{};
    SDL_GPUTexture* m_dummy_depth{};
    std::unique_ptr<SdlGpuCompiledStage> m_null_ps;

    SdlGpuContextState m_ctx_states[R__NUM_CONTEXTS]{};
    ImDrawData* m_queued_imgui_draw_data{};
    bool m_imgui_initialized{};
    bool m_imgui_frame_ready{false};
    mutable std::mutex m_load_stats_mutex;
    RenderLoadStats m_load_stats{};
};

extern CHW HW;
} // namespace xray::render::RENDER_NAMESPACE
