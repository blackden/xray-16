#include "stdafx.h"

#include "render/backend_sdl_gpu/SdlGpuShaderCache.hpp"

#include <utility>

namespace xray::render
{
namespace
{
std::string MakeCacheId(std::string_view kind, std::string_view key_name, shader_compiler::ShaderStage stage,
                        const shader_compiler::CompileOptions& opts)
{
    std::string id;
    id.reserve(key_name.size() + 64);
    id += kind;
    id.push_back(':');
    id += std::to_string(static_cast<unsigned>(opts.target));
    id.push_back(':');
    id += std::to_string(static_cast<unsigned>(stage));
    id.push_back(':');
    id += key_name;
    for (const auto& d : opts.global_defines)
    {
        id.push_back('|');
        if (d.undef)
            id.push_back('!');
        id += d.name;
        if (!d.undef)
        {
            id.push_back('=');
            id += d.value;
        }
    }
    return id;
}

shader_compiler::CompileOptions MergeOptions(const shader_compiler::CompileOptions& base,
                                             const shader_compiler::CompileOptions* override_opts,
                                             shader_compiler::TargetFormat target)
{
    shader_compiler::CompileOptions merged = override_opts ? *override_opts : base;
    if (override_opts && !base.global_defines.empty())
    {
        std::vector<shader_compiler::MacroDefine> combined = base.global_defines;
        for (const auto& def : override_opts->global_defines)
        {
            bool replaced = false;
            for (auto& existing : combined)
            {
                if (existing.name == def.name)
                {
                    existing = def;
                    replaced = true;
                    break;
                }
            }
            if (!replaced)
                combined.push_back(def);
        }
        merged.global_defines = std::move(combined);
    }
    merged.target = target;
    return merged;
}
} // namespace

std::string FormatShaderDebugLabel(std::string_view logical_name, std::string_view canonical_file)
{
    std::string out(logical_name);
    if (!canonical_file.empty())
    {
        out.push_back('[');
        out.append(canonical_file);
        out.push_back(']');
    }
    return out;
}

SdlGpuShaderCache::~SdlGpuShaderCache()
{
    Shutdown();
}

void SdlGpuShaderCache::Initialize(SDL_GPUDevice* device, shader_compiler::TargetFormat target_format)
{
    Shutdown();
    m_device = device;
    m_target_format = target_format;
    m_base_options.target = target_format;
    m_shader_fallback_allowed = false;
}

void SdlGpuShaderCache::Shutdown()
{
    Clear();
    m_device = nullptr;
    m_variants = nullptr;
}

void SdlGpuShaderCache::SetBaseCompileOptions(const shader_compiler::CompileOptions& options)
{
    m_base_options = options;
    m_base_options.target = m_target_format;
}

void SdlGpuShaderCache::Clear()
{
    if (m_device)
    {
        for (auto& [key, entry] : m_shaders)
        {
            (void)key;
            if (entry && entry->gpu_shader)
            {
                SDL_ReleaseGPUShader(m_device, entry->gpu_shader);
                entry->gpu_shader = nullptr;
            }
        }
    }
    m_shaders.clear();
}

const SdlGpuCompiledStage* SdlGpuShaderCache::GetOrCompileFile(std::string_view logical_or_file,
                                                               shader_compiler::ShaderStage stage,
                                                               const shader_compiler::CompileOptions* override_opts,
                                                               std::string* out_error, bool quiet_probe)
{
    if (!m_device)
    {
        if (out_error)
            *out_error = "SDL_GPU device not initialized";
        return nullptr;
    }

    const shader_compiler::CompileOptions opts = MergeOptions(m_base_options, override_opts, m_target_format);
    std::string cache_id = MakeCacheId("file", logical_or_file, stage, opts);
    if (const auto it = m_shaders.find(cache_id); it != m_shaders.end())
        return it->second.get();

    // Non-negotiable invariant: m_shader_fallback_allowed is false; missing shaders never fall back to stub_default.
    std::string canonical_file(logical_or_file);
    if (m_variants)
    {
        if (const auto resolved = m_variants->Resolve(logical_or_file, stage))
            canonical_file = resolved->canonical_file;
    }

    shader_compiler::CompileResult res = m_compiler.CompileFile(logical_or_file, stage, m_variants, opts);
    if (!res.ok)
    {
        if (!m_shader_fallback_allowed && !quiet_probe)
        {
            Msg("! [sdl][gpu][error]: CreateShader '%s' missing or failed: %s", std::string(logical_or_file).c_str(),
                res.error.c_str());
        }
        if (out_error)
            *out_error = res.error;
        return nullptr;
    }

    render_sdlgpu::HW.RecordShaderTiming(res.shader.from_cache, res.cache_read_ns, res.compile_ns);

    return StoreCompiled(std::move(cache_id), std::string(logical_or_file), std::move(canonical_file),
                         std::move(res.shader), out_error);
}

const SdlGpuCompiledStage* SdlGpuShaderCache::GetOrCompileSource(std::string_view source_name,
                                                                 std::string_view glsl_source,
                                                                 shader_compiler::ShaderStage stage,
                                                                 const shader_compiler::CompileOptions* override_opts,
                                                                 std::string* out_error)
{
    if (!m_device)
    {
        if (out_error)
            *out_error = "SDL_GPU device not initialized";
        return nullptr;
    }

    const shader_compiler::CompileOptions opts = MergeOptions(m_base_options, override_opts, m_target_format);
    shader_compiler::CompileResult res = m_compiler.CompileSource(source_name, glsl_source, stage, opts);
    if (!res.ok)
    {
        Msg("! [sdl][gpu][error]: CreateShader source '%s' failed: %s", std::string(source_name).c_str(),
            res.error.c_str());
        if (out_error)
            *out_error = res.error;
        return nullptr;
    }

    render_sdlgpu::HW.RecordShaderTiming(res.shader.from_cache, res.cache_read_ns, res.compile_ns);

    std::string cache_id = MakeCacheId("src:" + res.shader.cache_key, source_name, stage, opts);
    if (const auto it = m_shaders.find(cache_id); it != m_shaders.end())
        return it->second.get();

    return StoreCompiled(std::move(cache_id), std::string(source_name), std::string(source_name), std::move(res.shader),
                         out_error);
}

const SdlGpuCompiledStage* SdlGpuShaderCache::StoreCompiled(std::string cache_id, std::string logical_name,
                                                            std::string canonical_file,
                                                            shader_compiler::CompiledShader&& compiled,
                                                            std::string* out_error)
{
    std::string debug_label = FormatShaderDebugLabel(logical_name, canonical_file);

    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props)
        SDL_SetStringProperty(props, SDL_PROP_GPU_SHADER_CREATE_NAME_STRING, debug_label.c_str());

    SDL_GPUShaderCreateInfo info{};
    info.code_size = compiled.bytecode.size();
    info.code = compiled.bytecode.data();
    info.entrypoint = compiled.entry_point.c_str();
    info.format =
        (compiled.format == shader_compiler::TargetFormat::MSL) ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV;
    info.stage = (compiled.stage == shader_compiler::ShaderStage::Vertex) ? SDL_GPU_SHADERSTAGE_VERTEX
                                                                          : SDL_GPU_SHADERSTAGE_FRAGMENT;
    info.num_samplers = static_cast<Uint32>(compiled.samplers.size());
    info.num_storage_textures = 0;
    info.num_storage_buffers = 0;
    info.num_uniform_buffers = compiled.has_uniform_buffer ? 1u : 0u;
    info.props = props;

    SDL_GPUShader* gpu_shader = SDL_CreateGPUShader(m_device, &info);
    if (props)
        SDL_DestroyProperties(props);

    if (!gpu_shader)
    {
        const char* sdl_err = SDL_GetError();
        std::string err =
            std::string("SDL_CreateGPUShader failed for '") + debug_label + "': " + (sdl_err ? sdl_err : "unknown");
        Msg("! [sdl][gpu][error]: %s", err.c_str());
        if (out_error)
            *out_error = std::move(err);
        return nullptr;
    }

    auto entry = std::make_unique<SdlGpuCompiledStage>();
    entry->gpu_shader = gpu_shader;
    entry->metadata = std::move(compiled);
    entry->logical_name = std::move(logical_name);
    entry->canonical_file = std::move(canonical_file);
    entry->debug_label = std::move(debug_label);

    const SdlGpuCompiledStage* ptr = entry.get();
    m_shaders.emplace(std::move(cache_id), std::move(entry));
    return ptr;
}
} // namespace xray::render
