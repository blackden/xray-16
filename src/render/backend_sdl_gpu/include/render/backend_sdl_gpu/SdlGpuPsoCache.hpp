#pragma once

// L2 `render` / backend_sdl_gpu (M5.A-6 #102, ADR-0006):
// Graphics pipeline (PSO) cache keyed by shader stages, vertex layout, raster/depth/blend state,
// and render-target formats, with `"<vs>+<ps>[<canonical>]"` debug labels.

#include "render/backend_sdl_gpu/SdlGpuShaderCache.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace xray::render
{
// Fixed-size, zero-padding POD key for steady-state PSO lookups without building SdlGpuPsoDesc vectors.
// Fast entries are invalidated via ClearFast() on Clear(), shader meta unregister, and widened VB
// unregister/destroy; decl_attrs_hash guards against SDeclaration address reuse across allocations.
struct alignas(8) SdlGpuFastPsoKey
{
    const void* vs_stage{};
    const void* ps_stage{};
    const void* decl_ptr{};
    const void* widened_vb_ptr{};
    uint64_t decl_attrs_hash{};
    uint32_t active_stride{};
    uint32_t color_formats[4]{};
    uint32_t depth_format{};
    uint8_t num_color_targets{};
    uint8_t has_depth{};
    uint8_t primitive_type{};
    uint8_t fill_mode{};
    uint8_t cull_mode{};
    uint8_t z_flags{}; // bit 0: z_enable, bit 1: z_write, bit 2: stencil_enable
    uint8_t z_func{};
    uint8_t color_write_mask{};
    uint8_t stencil_mask{};
    uint8_t stencil_writemask{};
    uint8_t stencil_fail{};
    uint8_t stencil_pass{};
    uint8_t stencil_zfail{};
    uint8_t stencil_func{};
    uint8_t blend_enable{};
    uint8_t blend_color_op{};
    uint8_t blend_src_color{};
    uint8_t blend_dst_color{};
    uint8_t blend_alpha_op{};
    uint8_t blend_src_alpha{};
    uint8_t blend_dst_alpha{};
    uint8_t reserved[3]{};
};
static_assert(sizeof(SdlGpuFastPsoKey) == 88);
static_assert(alignof(SdlGpuFastPsoKey) == 8);
static_assert(std::is_trivially_copyable_v<SdlGpuFastPsoKey>);
static_assert(std::has_unique_object_representations_v<SdlGpuFastPsoKey>);
[[nodiscard]] std::string FormatPsoDebugLabel(std::string_view vs_name, std::string_view ps_name,
                                              std::string_view vs_canonical, std::string_view ps_canonical);

[[nodiscard]] SDL_GPUColorTargetDescription
MakeDefaultColorTargetDesc(SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM) noexcept;

[[nodiscard]] SDL_GPURasterizerState MakeDefaultRasterizerState() noexcept;
[[nodiscard]] SDL_GPUMultisampleState MakeDefaultMultisampleState() noexcept;
[[nodiscard]] SDL_GPUDepthStencilState MakeDefaultDepthStencilState(bool enable_depth_test = false,
                                                                    bool enable_depth_write = false) noexcept;

struct SdlGpuPsoDesc
{
    const SdlGpuCompiledStage* vertex_shader{};
    const SdlGpuCompiledStage* fragment_shader{};
    std::vector<SDL_GPUVertexBufferDescription> vertex_buffers;
    std::vector<SDL_GPUVertexAttribute> vertex_attributes;
    SDL_GPUPrimitiveType primitive_type{SDL_GPU_PRIMITIVETYPE_TRIANGLELIST};
    SDL_GPURasterizerState rasterizer_state{MakeDefaultRasterizerState()};
    SDL_GPUMultisampleState multisample_state{MakeDefaultMultisampleState()};
    SDL_GPUDepthStencilState depth_stencil_state{MakeDefaultDepthStencilState()};
    std::vector<SDL_GPUColorTargetDescription> color_targets;
    SDL_GPUTextureFormat depth_stencil_format{SDL_GPU_TEXTUREFORMAT_INVALID};
    bool has_depth_stencil_target{false};
    std::string debug_label;
};

struct SdlGpuPsoStageKey
{
    std::string logical_name;
    std::string canonical_file;
    shader_compiler::ShaderStage stage{shader_compiler::ShaderStage::Vertex};
    std::string cache_key;
};

struct SdlGpuPsoManifestStats
{
    size_t loaded{};
    size_t warmed{};
    size_t skipped{};
    bool ok{};
};

class SdlGpuPsoCache
{
public:
    static constexpr uint32_t MANIFEST_MAGIC = 0x4D505258u; // 'XRPM'
    static constexpr uint32_t MANIFEST_SCHEMA_VERSION = 1u;
    static constexpr size_t MANIFEST_MAX_ENTRIES = 4096u;

    SdlGpuPsoCache() = default;
    ~SdlGpuPsoCache();

    SdlGpuPsoCache(const SdlGpuPsoCache&) = delete;
    SdlGpuPsoCache& operator=(const SdlGpuPsoCache&) = delete;

    using PipelineCreateFn = SDL_GPUGraphicsPipeline* (*)(SDL_GPUDevice*, const SDL_GPUGraphicsPipelineCreateInfo*,
                                                          void*);
    using StageResolveFn = std::function<const SdlGpuCompiledStage*(const SdlGpuPsoStageKey&)>;

    void Initialize(SDL_GPUDevice* device);
    void Shutdown();
    void Clear();
    void ClearFast() noexcept;
    void InvalidateShaderStage(const SdlGpuCompiledStage* stage);
    void SetPipelineCreateHookForTesting(PipelineCreateFn fn, void* userdata = nullptr) noexcept;

    [[nodiscard]] bool FindFast(const SdlGpuFastPsoKey& key, SDL_GPUGraphicsPipeline*& out_pipeline) noexcept;
    void RememberFast(const SdlGpuFastPsoKey& key, SDL_GPUGraphicsPipeline* pipeline);

    [[nodiscard]] SDL_GPUGraphicsPipeline* GetOrCreate(const SdlGpuPsoDesc& desc, std::string* out_error = nullptr,
                                                       bool quiet_probe = false);
    [[nodiscard]] bool SaveManifest(const std::filesystem::path& path, shader_compiler::TargetFormat target_format,
                                    size_t max_entries = MANIFEST_MAX_ENTRIES) const;
    [[nodiscard]] SdlGpuPsoManifestStats WarmupFromManifest(const std::filesystem::path& path,
                                                            shader_compiler::TargetFormat target_format,
                                                            const StageResolveFn& resolve_stage);
    [[nodiscard]] std::string GetDebugLabel(SDL_GPUGraphicsPipeline* pipeline) const;
    [[nodiscard]] size_t CachedPipelineCount() const noexcept { return m_valid_pipeline_count; }

private:
    struct Entry
    {
        SDL_GPUGraphicsPipeline* pipeline{};
        std::string debug_label;
        std::string error;
    };

    struct FastEntry
    {
        SDL_GPUGraphicsPipeline* pipeline{};
    };

    struct FastHash
    {
        size_t operator()(const SdlGpuFastPsoKey& k) const noexcept;
    };

    struct FastEqual
    {
        bool operator()(const SdlGpuFastPsoKey& a, const SdlGpuFastPsoKey& b) const noexcept;
    };

    struct KeyHash
    {
        size_t operator()(const SdlGpuPsoDesc& k) const noexcept;
    };

    struct KeyEqual
    {
        bool operator()(const SdlGpuPsoDesc& a, const SdlGpuPsoDesc& b) const noexcept;
    };

    SDL_GPUDevice* m_device{};
    PipelineCreateFn m_create_fn{};
    void* m_create_userdata{};
    std::unordered_map<SdlGpuPsoDesc, Entry, KeyHash, KeyEqual> m_pipelines;
    std::unordered_map<SdlGpuFastPsoKey, FastEntry, FastHash, FastEqual> m_fast_pipelines;
    SdlGpuFastPsoKey m_fast_mru_key{};
    SDL_GPUGraphicsPipeline* m_fast_mru_pipeline{};
    bool m_has_fast_mru{};
    size_t m_valid_pipeline_count{};
};
} // namespace xray::render
