#pragma once

// L2 `render` / backend_sdl_gpu (M5.A-6 #102, ADR-0006):
// Shader cache backed by xrShaderCompiler. Enforces `m_shader_fallback_allowed == false`
// (missing or failing shaders never silently degrade to `stub_default`).

#include "render/shader_compiler/ShaderCompiler.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace xray::render
{
struct SdlGpuCompiledStage
{
    SDL_GPUShader* gpu_shader{};
    shader_compiler::CompiledShader metadata;
    std::string logical_name;
    std::string canonical_file;
    std::string debug_label;
};

[[nodiscard]] std::string FormatShaderDebugLabel(std::string_view logical_name, std::string_view canonical_file);

class SdlGpuShaderCache
{
public:
    SdlGpuShaderCache() = default;
    ~SdlGpuShaderCache();

    SdlGpuShaderCache(const SdlGpuShaderCache&) = delete;
    SdlGpuShaderCache& operator=(const SdlGpuShaderCache&) = delete;

    void Initialize(SDL_GPUDevice* device, shader_compiler::TargetFormat target_format);
    void Shutdown();

    void SetVariantTable(const shader_compiler::VariantTable* variants) noexcept { m_variants = variants; }
    void SetBaseCompileOptions(const shader_compiler::CompileOptions& options);

    // Non-negotiable M5.A invariant: missing shaders must fail deterministically (0 stub_default).
    [[nodiscard]] bool IsFallbackAllowed() const noexcept { return m_shader_fallback_allowed; }

    [[nodiscard]] const SdlGpuCompiledStage*
    GetOrCompileFile(std::string_view logical_or_file, shader_compiler::ShaderStage stage,
                     const shader_compiler::CompileOptions* override_opts = nullptr, std::string* out_error = nullptr,
                     bool quiet_probe = false);

    [[nodiscard]] const SdlGpuCompiledStage*
    GetOrCompileSource(std::string_view source_name, std::string_view glsl_source, shader_compiler::ShaderStage stage,
                       const shader_compiler::CompileOptions* override_opts = nullptr,
                       std::string* out_error = nullptr);

    void Clear();

    [[nodiscard]] size_t CachedShaderCount() const noexcept { return m_shaders.size(); }

private:
    const SdlGpuCompiledStage* StoreCompiled(std::string cache_id, std::string logical_name, std::string canonical_file,
                                             shader_compiler::CompiledShader&& compiled, std::string* out_error);

    SDL_GPUDevice* m_device{};
    shader_compiler::TargetFormat m_target_format{shader_compiler::TargetFormat::SPIRV};
    shader_compiler::ShaderCompiler m_compiler;
    shader_compiler::CompileOptions m_base_options;
    const shader_compiler::VariantTable* m_variants{};
    bool m_shader_fallback_allowed{false};
    std::unordered_map<std::string, std::unique_ptr<SdlGpuCompiledStage>> m_shaders;
};
} // namespace xray::render
