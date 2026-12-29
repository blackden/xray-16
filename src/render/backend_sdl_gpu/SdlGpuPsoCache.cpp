#include "stdafx.h"

#include "render/backend_sdl_gpu/SdlGpuPsoCache.hpp"

#include <cstring>
#include <utility>

namespace xray::render
{
namespace
{
void HashCombine(size_t& seed, size_t value) noexcept
{
    seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U);
}

void HashFloat(size_t& seed, float f) noexcept
{
    uint32_t bits = 0;
    static_assert(sizeof(bits) == sizeof(f));
    std::memcpy(&bits, &f, sizeof(bits));
    HashCombine(seed, std::hash<uint32_t>{}(bits));
}

bool StencilEqual(const SDL_GPUStencilOpState& a, const SDL_GPUStencilOpState& b) noexcept
{
    return a.fail_op == b.fail_op && a.pass_op == b.pass_op && a.depth_fail_op == b.depth_fail_op &&
           a.compare_op == b.compare_op;
}

void HashStencil(size_t& seed, const SDL_GPUStencilOpState& s) noexcept
{
    HashCombine(seed, static_cast<size_t>(s.fail_op));
    HashCombine(seed, static_cast<size_t>(s.pass_op));
    HashCombine(seed, static_cast<size_t>(s.depth_fail_op));
    HashCombine(seed, static_cast<size_t>(s.compare_op));
}
} // namespace

std::string FormatPsoDebugLabel(std::string_view vs_name, std::string_view ps_name, std::string_view vs_canonical,
                                std::string_view ps_canonical)
{
    std::string label;
    label.reserve(vs_name.size() + ps_name.size() + vs_canonical.size() + ps_canonical.size() + 8);
    label.append(vs_name);
    label.push_back('+');
    label.append(ps_name);
    label.push_back('[');
    if (!vs_canonical.empty() && (ps_canonical.empty() || vs_canonical == ps_canonical))
    {
        label.append(vs_canonical);
    }
    else if (vs_canonical.empty() && !ps_canonical.empty())
    {
        label.append(ps_canonical);
    }
    else
    {
        label.append(vs_canonical);
        label.push_back('|');
        label.append(ps_canonical);
    }
    label.push_back(']');
    return label;
}

SDL_GPUColorTargetDescription MakeDefaultColorTargetDesc(SDL_GPUTextureFormat format) noexcept
{
    SDL_GPUColorTargetDescription desc{};
    desc.format = format;
    desc.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    desc.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    desc.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    desc.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    desc.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    desc.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    desc.blend_state.color_write_mask =
        SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G | SDL_GPU_COLORCOMPONENT_B | SDL_GPU_COLORCOMPONENT_A;
    desc.blend_state.enable_blend = false;
    desc.blend_state.enable_color_write_mask = false;
    return desc;
}

SDL_GPURasterizerState MakeDefaultRasterizerState() noexcept
{
    SDL_GPURasterizerState rs{};
    rs.fill_mode = SDL_GPU_FILLMODE_FILL;
    rs.cull_mode = SDL_GPU_CULLMODE_NONE;
    rs.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    rs.enable_depth_clip = true;
    return rs;
}

SDL_GPUMultisampleState MakeDefaultMultisampleState() noexcept
{
    SDL_GPUMultisampleState ms{};
    ms.sample_count = SDL_GPU_SAMPLECOUNT_1;
    return ms;
}

SDL_GPUDepthStencilState MakeDefaultDepthStencilState(bool enable_depth_test, bool enable_depth_write) noexcept
{
    SDL_GPUDepthStencilState ds{};
    ds.compare_op = enable_depth_test ? SDL_GPU_COMPAREOP_LESS : SDL_GPU_COMPAREOP_ALWAYS;
    ds.front_stencil_state.fail_op = SDL_GPU_STENCILOP_KEEP;
    ds.front_stencil_state.pass_op = SDL_GPU_STENCILOP_KEEP;
    ds.front_stencil_state.depth_fail_op = SDL_GPU_STENCILOP_KEEP;
    ds.front_stencil_state.compare_op = SDL_GPU_COMPAREOP_ALWAYS;
    ds.back_stencil_state = ds.front_stencil_state;
    ds.compare_mask = 0xFF;
    ds.write_mask = 0xFF;
    ds.enable_depth_test = enable_depth_test;
    ds.enable_depth_write = enable_depth_write;
    ds.enable_stencil_test = false;
    return ds;
}

size_t SdlGpuPsoCache::KeyHash::operator()(const SdlGpuPsoDesc& k) const noexcept
{
    size_t seed = 0;
    HashCombine(seed, std::hash<const void*>{}(k.vertex_shader ? k.vertex_shader->gpu_shader : nullptr));
    HashCombine(seed, std::hash<const void*>{}(k.fragment_shader ? k.fragment_shader->gpu_shader : nullptr));

    HashCombine(seed, k.vertex_buffers.size());
    for (const auto& vb : k.vertex_buffers)
    {
        HashCombine(seed, vb.slot);
        HashCombine(seed, vb.pitch);
        HashCombine(seed, static_cast<size_t>(vb.input_rate));
        HashCombine(seed, vb.instance_step_rate);
    }

    HashCombine(seed, k.vertex_attributes.size());
    for (const auto& va : k.vertex_attributes)
    {
        HashCombine(seed, va.location);
        HashCombine(seed, va.buffer_slot);
        HashCombine(seed, static_cast<size_t>(va.format));
        HashCombine(seed, va.offset);
    }

    HashCombine(seed, static_cast<size_t>(k.primitive_type));
    HashCombine(seed, static_cast<size_t>(k.rasterizer_state.fill_mode));
    HashCombine(seed, static_cast<size_t>(k.rasterizer_state.cull_mode));
    HashCombine(seed, static_cast<size_t>(k.rasterizer_state.front_face));
    HashFloat(seed, k.rasterizer_state.depth_bias_constant_factor);
    HashFloat(seed, k.rasterizer_state.depth_bias_clamp);
    HashFloat(seed, k.rasterizer_state.depth_bias_slope_factor);
    HashCombine(seed, k.rasterizer_state.enable_depth_bias ? 1u : 0u);
    HashCombine(seed, k.rasterizer_state.enable_depth_clip ? 1u : 0u);

    HashCombine(seed, static_cast<size_t>(k.multisample_state.sample_count));
    HashCombine(seed, k.multisample_state.sample_mask);
    HashCombine(seed, k.multisample_state.enable_mask ? 1u : 0u);
    HashCombine(seed, k.multisample_state.enable_alpha_to_coverage ? 1u : 0u);

    HashCombine(seed, static_cast<size_t>(k.depth_stencil_state.compare_op));
    HashStencil(seed, k.depth_stencil_state.front_stencil_state);
    HashStencil(seed, k.depth_stencil_state.back_stencil_state);
    HashCombine(seed, k.depth_stencil_state.compare_mask);
    HashCombine(seed, k.depth_stencil_state.write_mask);
    HashCombine(seed, k.depth_stencil_state.enable_depth_test ? 1u : 0u);
    HashCombine(seed, k.depth_stencil_state.enable_depth_write ? 1u : 0u);
    HashCombine(seed, k.depth_stencil_state.enable_stencil_test ? 1u : 0u);

    HashCombine(seed, k.color_targets.size());
    for (const auto& ct : k.color_targets)
    {
        HashCombine(seed, static_cast<size_t>(ct.format));
        HashCombine(seed, static_cast<size_t>(ct.blend_state.src_color_blendfactor));
        HashCombine(seed, static_cast<size_t>(ct.blend_state.dst_color_blendfactor));
        HashCombine(seed, static_cast<size_t>(ct.blend_state.color_blend_op));
        HashCombine(seed, static_cast<size_t>(ct.blend_state.src_alpha_blendfactor));
        HashCombine(seed, static_cast<size_t>(ct.blend_state.dst_alpha_blendfactor));
        HashCombine(seed, static_cast<size_t>(ct.blend_state.alpha_blend_op));
        HashCombine(seed, ct.blend_state.color_write_mask);
        HashCombine(seed, ct.blend_state.enable_blend ? 1u : 0u);
        HashCombine(seed, ct.blend_state.enable_color_write_mask ? 1u : 0u);
    }

    HashCombine(seed, static_cast<size_t>(k.depth_stencil_format));
    HashCombine(seed, k.has_depth_stencil_target ? 1u : 0u);
    return seed;
}

bool SdlGpuPsoCache::KeyEqual::operator()(const SdlGpuPsoDesc& a, const SdlGpuPsoDesc& b) const noexcept
{
    if ((a.vertex_shader ? a.vertex_shader->gpu_shader : nullptr) !=
            (b.vertex_shader ? b.vertex_shader->gpu_shader : nullptr) ||
        (a.fragment_shader ? a.fragment_shader->gpu_shader : nullptr) !=
            (b.fragment_shader ? b.fragment_shader->gpu_shader : nullptr))
    {
        return false;
    }

    if (a.vertex_buffers.size() != b.vertex_buffers.size() ||
        a.vertex_attributes.size() != b.vertex_attributes.size() || a.color_targets.size() != b.color_targets.size())
    {
        return false;
    }

    for (size_t i = 0; i < a.vertex_buffers.size(); ++i)
    {
        const auto& va = a.vertex_buffers[i];
        const auto& vb = b.vertex_buffers[i];
        if (va.slot != vb.slot || va.pitch != vb.pitch || va.input_rate != vb.input_rate ||
            va.instance_step_rate != vb.instance_step_rate)
        {
            return false;
        }
    }

    for (size_t i = 0; i < a.vertex_attributes.size(); ++i)
    {
        const auto& aa = a.vertex_attributes[i];
        const auto& ab = b.vertex_attributes[i];
        if (aa.location != ab.location || aa.buffer_slot != ab.buffer_slot || aa.format != ab.format ||
            aa.offset != ab.offset)
        {
            return false;
        }
    }

    if (a.primitive_type != b.primitive_type || a.depth_stencil_format != b.depth_stencil_format ||
        a.has_depth_stencil_target != b.has_depth_stencil_target)
    {
        return false;
    }

    if (a.rasterizer_state.fill_mode != b.rasterizer_state.fill_mode ||
        a.rasterizer_state.cull_mode != b.rasterizer_state.cull_mode ||
        a.rasterizer_state.front_face != b.rasterizer_state.front_face ||
        a.rasterizer_state.depth_bias_constant_factor != b.rasterizer_state.depth_bias_constant_factor ||
        a.rasterizer_state.depth_bias_clamp != b.rasterizer_state.depth_bias_clamp ||
        a.rasterizer_state.depth_bias_slope_factor != b.rasterizer_state.depth_bias_slope_factor ||
        a.rasterizer_state.enable_depth_bias != b.rasterizer_state.enable_depth_bias ||
        a.rasterizer_state.enable_depth_clip != b.rasterizer_state.enable_depth_clip)
    {
        return false;
    }

    if (a.multisample_state.sample_count != b.multisample_state.sample_count ||
        a.multisample_state.sample_mask != b.multisample_state.sample_mask ||
        a.multisample_state.enable_mask != b.multisample_state.enable_mask ||
        a.multisample_state.enable_alpha_to_coverage != b.multisample_state.enable_alpha_to_coverage)
    {
        return false;
    }

    if (a.depth_stencil_state.compare_op != b.depth_stencil_state.compare_op ||
        !StencilEqual(a.depth_stencil_state.front_stencil_state, b.depth_stencil_state.front_stencil_state) ||
        !StencilEqual(a.depth_stencil_state.back_stencil_state, b.depth_stencil_state.back_stencil_state) ||
        a.depth_stencil_state.compare_mask != b.depth_stencil_state.compare_mask ||
        a.depth_stencil_state.write_mask != b.depth_stencil_state.write_mask ||
        a.depth_stencil_state.enable_depth_test != b.depth_stencil_state.enable_depth_test ||
        a.depth_stencil_state.enable_depth_write != b.depth_stencil_state.enable_depth_write ||
        a.depth_stencil_state.enable_stencil_test != b.depth_stencil_state.enable_stencil_test)
    {
        return false;
    }

    for (size_t i = 0; i < a.color_targets.size(); ++i)
    {
        const auto& ca = a.color_targets[i];
        const auto& cb = b.color_targets[i];
        if (ca.format != cb.format || ca.blend_state.src_color_blendfactor != cb.blend_state.src_color_blendfactor ||
            ca.blend_state.dst_color_blendfactor != cb.blend_state.dst_color_blendfactor ||
            ca.blend_state.color_blend_op != cb.blend_state.color_blend_op ||
            ca.blend_state.src_alpha_blendfactor != cb.blend_state.src_alpha_blendfactor ||
            ca.blend_state.dst_alpha_blendfactor != cb.blend_state.dst_alpha_blendfactor ||
            ca.blend_state.alpha_blend_op != cb.blend_state.alpha_blend_op ||
            ca.blend_state.color_write_mask != cb.blend_state.color_write_mask ||
            ca.blend_state.enable_blend != cb.blend_state.enable_blend ||
            ca.blend_state.enable_color_write_mask != cb.blend_state.enable_color_write_mask)
        {
            return false;
        }
    }

    return true;
}

SdlGpuPsoCache::~SdlGpuPsoCache()
{
    Shutdown();
}

void SdlGpuPsoCache::Initialize(SDL_GPUDevice* device)
{
    Shutdown();
    m_device = device;
}

void SdlGpuPsoCache::Shutdown()
{
    Clear();
    m_device = nullptr;
    m_create_fn = nullptr;
    m_create_userdata = nullptr;
}

void SdlGpuPsoCache::SetPipelineCreateHookForTesting(PipelineCreateFn fn, void* userdata) noexcept
{
    m_create_fn = fn;
    m_create_userdata = userdata;
}

size_t SdlGpuPsoCache::FastHash::operator()(const SdlGpuFastPsoKey& k) const noexcept
{
    static_assert(sizeof(SdlGpuFastPsoKey) % sizeof(uint64_t) == 0);
    constexpr size_t kWords = sizeof(SdlGpuFastPsoKey) / sizeof(uint64_t);
    uint64_t words[kWords]{};
    std::memcpy(words, &k, sizeof(k));
    size_t seed = 0;
    for (uint64_t w : words)
        HashCombine(seed, static_cast<size_t>(w ^ (w >> 32U)));
    return seed;
}

bool SdlGpuPsoCache::FastEqual::operator()(const SdlGpuFastPsoKey& a, const SdlGpuFastPsoKey& b) const noexcept
{
    return std::memcmp(&a, &b, sizeof(SdlGpuFastPsoKey)) == 0;
}

void SdlGpuPsoCache::ClearFast() noexcept
{
    m_fast_pipelines.clear();
    m_has_fast_mru = false;
    m_fast_mru_pipeline = nullptr;
    std::memset(&m_fast_mru_key, 0, sizeof(m_fast_mru_key));
}

bool SdlGpuPsoCache::FindFast(const SdlGpuFastPsoKey& key, SDL_GPUGraphicsPipeline*& out_pipeline) noexcept
{
    if (m_has_fast_mru && std::memcmp(&m_fast_mru_key, &key, sizeof(SdlGpuFastPsoKey)) == 0)
    {
        out_pipeline = m_fast_mru_pipeline;
        return true;
    }

    const auto it = m_fast_pipelines.find(key);
    if (it == m_fast_pipelines.end())
        return false;

    out_pipeline = it->second.pipeline;
    m_has_fast_mru = true;
    m_fast_mru_key = key;
    m_fast_mru_pipeline = out_pipeline;
    return true;
}

void SdlGpuPsoCache::RememberFast(const SdlGpuFastPsoKey& key, SDL_GPUGraphicsPipeline* pipeline)
{
    m_fast_pipelines[key] = FastEntry{pipeline};
    m_has_fast_mru = true;
    m_fast_mru_key = key;
    m_fast_mru_pipeline = pipeline;
}

void SdlGpuPsoCache::Clear()
{
    if (m_device)
    {
        for (auto& [key, entry] : m_pipelines)
        {
            (void)key;
            if (entry.pipeline)
                SDL_ReleaseGPUGraphicsPipeline(m_device, entry.pipeline);
        }
    }
    m_pipelines.clear();
    ClearFast();
    m_valid_pipeline_count = 0;
}

void SdlGpuPsoCache::InvalidateShaderStage(const SdlGpuCompiledStage* stage)
{
    ClearFast();
    if (!stage)
        return;

    for (auto it = m_pipelines.begin(); it != m_pipelines.end();)
    {
        if (it->first.vertex_shader == stage || it->first.fragment_shader == stage)
        {
            if (it->second.pipeline)
            {
                if (m_device)
                    SDL_ReleaseGPUGraphicsPipeline(m_device, it->second.pipeline);
                if (m_valid_pipeline_count > 0)
                    --m_valid_pipeline_count;
            }
            it = m_pipelines.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

SDL_GPUGraphicsPipeline* SdlGpuPsoCache::GetOrCreate(const SdlGpuPsoDesc& desc, std::string* out_error)
{
    if (!m_device || !desc.vertex_shader || !desc.fragment_shader || !desc.vertex_shader->gpu_shader ||
        !desc.fragment_shader->gpu_shader)
    {
        if (out_error)
            *out_error = "Invalid SDL_GPU device or shader stage for PSO creation";
        return nullptr;
    }

    if (const auto it = m_pipelines.find(desc); it != m_pipelines.end())
    {
        if (!it->second.pipeline && out_error)
            *out_error = it->second.error;
        return it->second.pipeline;
    }

    std::string label =
        desc.debug_label.empty()
            ? FormatPsoDebugLabel(desc.vertex_shader->logical_name, desc.fragment_shader->logical_name,
                                  desc.vertex_shader->canonical_file, desc.fragment_shader->canonical_file)
            : desc.debug_label;

    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props)
        SDL_SetStringProperty(props, SDL_PROP_GPU_GRAPHICSPIPELINE_CREATE_NAME_STRING, label.c_str());

    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = desc.vertex_shader->gpu_shader;
    info.fragment_shader = desc.fragment_shader->gpu_shader;
    info.vertex_input_state.vertex_buffer_descriptions =
        desc.vertex_buffers.empty() ? nullptr : desc.vertex_buffers.data();
    info.vertex_input_state.num_vertex_buffers = static_cast<Uint32>(desc.vertex_buffers.size());
    info.vertex_input_state.vertex_attributes =
        desc.vertex_attributes.empty() ? nullptr : desc.vertex_attributes.data();
    info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(desc.vertex_attributes.size());
    info.primitive_type = desc.primitive_type;
    info.rasterizer_state = desc.rasterizer_state;
    info.multisample_state = desc.multisample_state;
    info.depth_stencil_state = desc.depth_stencil_state;
    info.target_info.color_target_descriptions = desc.color_targets.empty() ? nullptr : desc.color_targets.data();
    info.target_info.num_color_targets = static_cast<Uint32>(desc.color_targets.size());
    info.target_info.depth_stencil_format = desc.depth_stencil_format;
    info.target_info.has_depth_stencil_target = desc.has_depth_stencil_target;
    info.props = props;

    SDL_GPUGraphicsPipeline* pipeline =
        m_create_fn ? m_create_fn(m_device, &info, m_create_userdata) : SDL_CreateGPUGraphicsPipeline(m_device, &info);
    if (props)
        SDL_DestroyProperties(props);

    if (!pipeline)
    {
        const char* sdl_err = SDL_GetError();
        std::string err =
            std::string("SDL_CreateGPUGraphicsPipeline failed for '") + label + "': " + (sdl_err ? sdl_err : "unknown");
        Msg("! [sdl][gpu][error]: %s", err.c_str());
        Msg("! [sdl][gpu][pso]: %s: %s", label.c_str(), err.c_str());
        if (out_error)
            *out_error = err;
        m_pipelines.emplace(desc, Entry{nullptr, std::move(label), std::move(err)});
        return nullptr;
    }

    m_pipelines.emplace(desc, Entry{pipeline, std::move(label), {}});
    ++m_valid_pipeline_count;
    return pipeline;
}

std::string SdlGpuPsoCache::GetDebugLabel(SDL_GPUGraphicsPipeline* pipeline) const
{
    for (const auto& [key, entry] : m_pipelines)
    {
        (void)key;
        if (entry.pipeline == pipeline)
            return entry.debug_label;
    }
    return {};
}
} // namespace xray::render
