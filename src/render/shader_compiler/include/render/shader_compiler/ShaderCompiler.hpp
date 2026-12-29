#pragma once

// L2 `render` / shader_compiler (M5.A-2 #98, ADR-0006):
// Public contract for `#version 450` GLSL -> SPIR-V 1.3 / MSL 2.4 compilation,
// declarative `variants.ltx` resolution, `SPIRV-Cross` reflection, and `.xsgc` disk caching.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xray::render::shader_compiler
{
enum class ShaderStage : uint8_t
{
    Vertex = 0,
    Pixel = 1,
};

enum class TargetFormat : uint8_t
{
    SPIRV = 0,
    MSL = 1,
};

enum class ReflectedTextureType : uint8_t
{
    Unknown = 0,
    Texture1D,
    Texture2D,
    Texture2DArray,
    Texture3D,
    TextureCube,
    TextureCubeArray,
    Buffer,
};

struct ReflectedSampler
{
    std::string name;
    uint32_t slot{};
    uint32_t set{};
    ReflectedTextureType texture_type{ReflectedTextureType::Texture2D};
    bool is_shadow_compare{};
};

struct ReflectedConstant
{
    std::string name;
    uint32_t offset{};
    uint32_t size{};
    uint32_t array_elements{1};
    uint32_t array_stride{};
    uint32_t matrix_columns{1};
    uint32_t matrix_rows{1};
    uint32_t matrix_stride{};
    bool is_row_major{};
    bool is_integer{};
};

struct ReflectedUniformBuffer
{
    std::string name;
    uint32_t set{};
    uint32_t binding{};
    uint32_t byte_size{};
    std::vector<ReflectedConstant> constants;
};

struct CompiledShader
{
    TargetFormat format{TargetFormat::SPIRV};
    ShaderStage stage{ShaderStage::Vertex};
    std::string entry_point;
    std::vector<uint8_t> bytecode;
    std::vector<ReflectedSampler> samplers;
    ReflectedUniformBuffer uniform_buffer;
    bool has_uniform_buffer{};
    std::string cache_key;
    bool from_cache{};
};

struct MacroDefine
{
    std::string name;
    std::string value;
    bool undef{};
};

struct VariantEntry
{
    std::string logical_name;
    std::string canonical_file;
    std::vector<MacroDefine> defines;
};

class VariantTable
{
public:
    bool LoadFromMemory(std::string_view text, std::string* error = nullptr);
    bool LoadFromFile(const std::filesystem::path& path, std::string* error = nullptr);
    bool LoadFromVfs(std::string_view vfs_path, std::string* error = nullptr);

    void Clear() noexcept;

    [[nodiscard]] std::optional<VariantEntry> Resolve(std::string_view logical_name, ShaderStage stage) const;
    [[nodiscard]] bool Contains(std::string_view logical_name, ShaderStage stage) const;
    [[nodiscard]] size_t Size() const noexcept;
    [[nodiscard]] std::vector<std::string> LogicalNames() const;
    [[nodiscard]] std::string CanonicalDigestInput(std::string_view logical_name, ShaderStage stage) const;

private:
    std::vector<VariantEntry> m_entries;
};

struct CompileOptions
{
    using IncludeResolver =
        std::function<bool(std::string_view rel_path, std::string& out_source, std::string& out_resolved_name)>;

    TargetFormat target{TargetFormat::SPIRV};
    std::filesystem::path shader_root;
    std::string vfs_shader_root;
    std::filesystem::path cache_dir;
    std::vector<MacroDefine> global_defines;
    IncludeResolver custom_resolver;
    bool enable_disk_cache{true};
    bool enable_hot_reload{true};
    bool flip_vert_y_msl{true};
    bool flip_vert_y_spirv{true};
    uint32_t max_ubo_bytes{32768};
};

struct CompileResult
{
    bool ok{};
    CompiledShader shader;
    std::string error;
    std::vector<std::string> resolved_includes;
    uint64_t cache_read_ns{0};
    uint64_t compile_ns{0};
};

class ShaderCompiler
{
public:
    static constexpr uint32_t MAX_UBO_BYTES = 32768;
    static constexpr uint32_t CACHE_SCHEMA_VERSION = 2;

    ShaderCompiler();
    ~ShaderCompiler();

    ShaderCompiler(const ShaderCompiler&) = delete;
    ShaderCompiler& operator=(const ShaderCompiler&) = delete;
    ShaderCompiler(ShaderCompiler&&) = delete;
    ShaderCompiler& operator=(ShaderCompiler&&) = delete;

    [[nodiscard]] CompileResult CompileFile(std::string_view logical_or_file, ShaderStage stage,
                                            const VariantTable* variants, const CompileOptions& options) const;

    [[nodiscard]] CompileResult CompileSource(std::string_view source_name, std::string_view glsl_source,
                                              ShaderStage stage, const CompileOptions& options) const;

    [[nodiscard]] static bool ReadCacheFile(const std::filesystem::path& path, CompiledShader& out_shader,
                                            std::string* error = nullptr);
    [[nodiscard]] static bool WriteCacheFile(const std::filesystem::path& path, const CompiledShader& shader,
                                             std::string* error = nullptr);
    [[nodiscard]] static bool ValidateSpirvStageInterface(const std::vector<uint8_t>& vs_spirv,
                                                          const std::vector<uint8_t>& ps_spirv,
                                                          std::string* error = nullptr);
};
} // namespace xray::render::shader_compiler
