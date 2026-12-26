#pragma once

// L2 `render` / backend_sdl_gpu (M5.A-6 #102, ADR-0006):
// Graphics pipeline (PSO) cache keyed by shader stages, vertex layout, raster/depth/blend state,
// and render-target formats, with `"<vs>+<ps>[<canonical>]"` debug labels.

#include "render/backend_sdl_gpu/SdlGpuShaderCache.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace xray::render
{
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

class SdlGpuPsoCache
{
public:
    SdlGpuPsoCache() = default;
    ~SdlGpuPsoCache();

    SdlGpuPsoCache(const SdlGpuPsoCache&) = delete;
    SdlGpuPsoCache& operator=(const SdlGpuPsoCache&) = delete;

    using PipelineCreateFn = SDL_GPUGraphicsPipeline* (*)(SDL_GPUDevice*, const SDL_GPUGraphicsPipelineCreateInfo*,
                                                          void*);

    void Initialize(SDL_GPUDevice* device);
    void Shutdown();
    void Clear();
    void SetPipelineCreateHookForTesting(PipelineCreateFn fn, void* userdata = nullptr) noexcept;

    [[nodiscard]] SDL_GPUGraphicsPipeline* GetOrCreate(const SdlGpuPsoDesc& desc, std::string* out_error = nullptr);
    [[nodiscard]] std::string GetDebugLabel(SDL_GPUGraphicsPipeline* pipeline) const;
    [[nodiscard]] size_t CachedPipelineCount() const noexcept { return m_valid_pipeline_count; }

private:
    struct Entry
    {
        SDL_GPUGraphicsPipeline* pipeline{};
        std::string debug_label;
        std::string error;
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
    size_t m_valid_pipeline_count{};
};
} // namespace xray::render
