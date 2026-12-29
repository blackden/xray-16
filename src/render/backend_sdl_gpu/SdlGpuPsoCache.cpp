#include "stdafx.h"

#include "render/backend_sdl_gpu/SdlGpuPsoCache.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unordered_set>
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

constexpr size_t kMaxManifestStringBytes = 4096u;
constexpr uint32_t kMaxManifestSubItems = 64u;

struct ManifestHeader
{
    uint32_t magic{};
    uint32_t manifest_schema{};
    uint32_t shader_cache_schema{};
    uint32_t target_format{};
    uint32_t entry_count{};
    uint32_t payload_crc32{};
};
static_assert(sizeof(ManifestHeader) == 24u);

struct ManifestRecord
{
    SdlGpuPsoStageKey vs;
    SdlGpuPsoStageKey ps;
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

template <typename T> void AppendPod(std::vector<uint8_t>& out, const T& val)
{
    static_assert(std::is_trivially_copyable_v<T>);
    const auto* p = reinterpret_cast<const uint8_t*>(&val);
    out.insert(out.end(), p, p + sizeof(T));
}

void AppendString(std::vector<uint8_t>& out, std::string_view sv)
{
    const uint32_t len = static_cast<uint32_t>(std::min(sv.size(), kMaxManifestStringBytes));
    AppendPod(out, len);
    if (len > 0)
        out.insert(out.end(), reinterpret_cast<const uint8_t*>(sv.data()),
                   reinterpret_cast<const uint8_t*>(sv.data()) + len);
}

void AppendStageKey(std::vector<uint8_t>& out, const SdlGpuPsoStageKey& key)
{
    AppendString(out, key.logical_name);
    AppendString(out, key.canonical_file);
    const uint8_t st = static_cast<uint8_t>(key.stage);
    AppendPod(out, st);
    AppendString(out, key.cache_key);
}

void AppendStencil(std::vector<uint8_t>& out, const SDL_GPUStencilOpState& s)
{
    AppendPod(out, static_cast<uint32_t>(s.fail_op));
    AppendPod(out, static_cast<uint32_t>(s.pass_op));
    AppendPod(out, static_cast<uint32_t>(s.depth_fail_op));
    AppendPod(out, static_cast<uint32_t>(s.compare_op));
}

std::vector<uint8_t> SerializeRecord(const ManifestRecord& rec)
{
    std::vector<uint8_t> out;
    out.reserve(256);
    AppendStageKey(out, rec.vs);
    AppendStageKey(out, rec.ps);

    const uint32_t vb_count = static_cast<uint32_t>(std::min<size_t>(rec.vertex_buffers.size(), kMaxManifestSubItems));
    AppendPod(out, vb_count);
    for (uint32_t i = 0; i < vb_count; ++i)
    {
        const auto& vb = rec.vertex_buffers[i];
        AppendPod(out, static_cast<uint32_t>(vb.slot));
        AppendPod(out, static_cast<uint32_t>(vb.pitch));
        AppendPod(out, static_cast<uint32_t>(vb.input_rate));
        AppendPod(out, static_cast<uint32_t>(vb.instance_step_rate));
    }

    const uint32_t va_count =
        static_cast<uint32_t>(std::min<size_t>(rec.vertex_attributes.size(), kMaxManifestSubItems));
    AppendPod(out, va_count);
    for (uint32_t i = 0; i < va_count; ++i)
    {
        const auto& va = rec.vertex_attributes[i];
        AppendPod(out, static_cast<uint32_t>(va.location));
        AppendPod(out, static_cast<uint32_t>(va.buffer_slot));
        AppendPod(out, static_cast<uint32_t>(va.format));
        AppendPod(out, static_cast<uint32_t>(va.offset));
    }

    AppendPod(out, static_cast<uint32_t>(rec.primitive_type));
    AppendPod(out, static_cast<uint32_t>(rec.rasterizer_state.fill_mode));
    AppendPod(out, static_cast<uint32_t>(rec.rasterizer_state.cull_mode));
    AppendPod(out, static_cast<uint32_t>(rec.rasterizer_state.front_face));
    AppendPod(out, rec.rasterizer_state.depth_bias_constant_factor);
    AppendPod(out, rec.rasterizer_state.depth_bias_clamp);
    AppendPod(out, rec.rasterizer_state.depth_bias_slope_factor);
    AppendPod(out, static_cast<uint8_t>(rec.rasterizer_state.enable_depth_bias ? 1u : 0u));
    AppendPod(out, static_cast<uint8_t>(rec.rasterizer_state.enable_depth_clip ? 1u : 0u));

    AppendPod(out, static_cast<uint32_t>(rec.multisample_state.sample_count));
    AppendPod(out, static_cast<uint32_t>(rec.multisample_state.sample_mask));
    AppendPod(out, static_cast<uint8_t>(rec.multisample_state.enable_mask ? 1u : 0u));
    AppendPod(out, static_cast<uint8_t>(rec.multisample_state.enable_alpha_to_coverage ? 1u : 0u));

    AppendPod(out, static_cast<uint32_t>(rec.depth_stencil_state.compare_op));
    AppendStencil(out, rec.depth_stencil_state.front_stencil_state);
    AppendStencil(out, rec.depth_stencil_state.back_stencil_state);
    AppendPod(out, static_cast<uint8_t>(rec.depth_stencil_state.compare_mask));
    AppendPod(out, static_cast<uint8_t>(rec.depth_stencil_state.write_mask));
    AppendPod(out, static_cast<uint8_t>(rec.depth_stencil_state.enable_depth_test ? 1u : 0u));
    AppendPod(out, static_cast<uint8_t>(rec.depth_stencil_state.enable_depth_write ? 1u : 0u));
    AppendPod(out, static_cast<uint8_t>(rec.depth_stencil_state.enable_stencil_test ? 1u : 0u));

    const uint32_t ct_count = static_cast<uint32_t>(std::min<size_t>(rec.color_targets.size(), kMaxManifestSubItems));
    AppendPod(out, ct_count);
    for (uint32_t i = 0; i < ct_count; ++i)
    {
        const auto& ct = rec.color_targets[i];
        AppendPod(out, static_cast<uint32_t>(ct.format));
        AppendPod(out, static_cast<uint32_t>(ct.blend_state.src_color_blendfactor));
        AppendPod(out, static_cast<uint32_t>(ct.blend_state.dst_color_blendfactor));
        AppendPod(out, static_cast<uint32_t>(ct.blend_state.color_blend_op));
        AppendPod(out, static_cast<uint32_t>(ct.blend_state.src_alpha_blendfactor));
        AppendPod(out, static_cast<uint32_t>(ct.blend_state.dst_alpha_blendfactor));
        AppendPod(out, static_cast<uint32_t>(ct.blend_state.alpha_blend_op));
        AppendPod(out, static_cast<uint8_t>(ct.blend_state.color_write_mask));
        AppendPod(out, static_cast<uint8_t>(ct.blend_state.enable_blend ? 1u : 0u));
        AppendPod(out, static_cast<uint8_t>(ct.blend_state.enable_color_write_mask ? 1u : 0u));
    }

    AppendPod(out, static_cast<uint32_t>(rec.depth_stencil_format));
    AppendPod(out, static_cast<uint8_t>(rec.has_depth_stencil_target ? 1u : 0u));
    AppendString(out, rec.debug_label);
    return out;
}

class BinarySpanReader
{
public:
    BinarySpanReader(const uint8_t* data, size_t size) noexcept : m_data(data), m_size(size) {}

    template <typename T> bool ReadPod(T& out) noexcept
    {
        static_assert(std::is_trivially_copyable_v<T>);
        if (m_offset + sizeof(T) > m_size)
            return false;
        std::memcpy(&out, m_data + m_offset, sizeof(T));
        m_offset += sizeof(T);
        return true;
    }

    bool ReadString(std::string& out)
    {
        uint32_t len = 0;
        if (!ReadPod(len) || len > kMaxManifestStringBytes || m_offset + len > m_size)
            return false;
        out.assign(reinterpret_cast<const char*>(m_data + m_offset), len);
        m_offset += len;
        return true;
    }

    bool ReadStageKey(SdlGpuPsoStageKey& out)
    {
        uint8_t st = 0;
        if (!ReadString(out.logical_name) || !ReadString(out.canonical_file) || !ReadPod(st) ||
            !ReadString(out.cache_key))
            return false;
        if (st > static_cast<uint8_t>(shader_compiler::ShaderStage::Pixel))
            return false;
        out.stage = static_cast<shader_compiler::ShaderStage>(st);
        return true;
    }

    bool ReadStencil(SDL_GPUStencilOpState& s) noexcept
    {
        uint32_t fail_op = 0, pass_op = 0, depth_fail_op = 0, compare_op = 0;
        if (!ReadPod(fail_op) || !ReadPod(pass_op) || !ReadPod(depth_fail_op) || !ReadPod(compare_op))
            return false;
        s.fail_op = static_cast<SDL_GPUStencilOp>(fail_op);
        s.pass_op = static_cast<SDL_GPUStencilOp>(pass_op);
        s.depth_fail_op = static_cast<SDL_GPUStencilOp>(depth_fail_op);
        s.compare_op = static_cast<SDL_GPUCompareOp>(compare_op);
        return true;
    }

    [[nodiscard]] size_t Remaining() const noexcept { return m_size - m_offset; }

private:
    const uint8_t* m_data{};
    size_t m_size{};
    size_t m_offset{};
};

bool ReadManifestFile(const std::filesystem::path& path, shader_compiler::TargetFormat target_format,
                      std::vector<ManifestRecord>& out_records)
{
    out_records.clear();
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec))
        return false;

    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open())
        return false;

    const std::streamoff file_size = in.tellg();
    if (file_size < static_cast<std::streamoff>(sizeof(ManifestHeader)) ||
        file_size > 64 * 1024 * 1024) // hard sanity bound (64 MiB)
        return false;

    std::vector<uint8_t> raw(static_cast<size_t>(file_size));
    in.seekg(0, std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(raw.data()), file_size))
        return false;

    ManifestHeader hdr{};
    std::memcpy(&hdr, raw.data(), sizeof(hdr));
    if (hdr.magic != SdlGpuPsoCache::MANIFEST_MAGIC || hdr.manifest_schema != SdlGpuPsoCache::MANIFEST_SCHEMA_VERSION ||
        hdr.shader_cache_schema != shader_compiler::ShaderCompiler::CACHE_SCHEMA_VERSION ||
        hdr.target_format != static_cast<uint32_t>(target_format) ||
        hdr.entry_count > SdlGpuPsoCache::MANIFEST_MAX_ENTRIES)
    {
        return false;
    }

    const uint8_t* payload = raw.data() + sizeof(ManifestHeader);
    const size_t payload_size = raw.size() - sizeof(ManifestHeader);
    const uint32_t actual_crc = (payload_size > 0) ? crc32(payload, static_cast<u32>(payload_size)) : 0u;
    if (actual_crc != hdr.payload_crc32)
        return false;

    BinarySpanReader reader(payload, payload_size);
    out_records.reserve(hdr.entry_count);
    for (uint32_t i = 0; i < hdr.entry_count; ++i)
    {
        ManifestRecord rec{};
        if (!reader.ReadStageKey(rec.vs) || !reader.ReadStageKey(rec.ps))
        {
            out_records.clear();
            return false;
        }

        uint32_t vb_count = 0;
        if (!reader.ReadPod(vb_count) || vb_count > kMaxManifestSubItems)
        {
            out_records.clear();
            return false;
        }
        rec.vertex_buffers.resize(vb_count);
        for (uint32_t j = 0; j < vb_count; ++j)
        {
            uint32_t slot = 0, pitch = 0, rate = 0, step = 0;
            if (!reader.ReadPod(slot) || !reader.ReadPod(pitch) || !reader.ReadPod(rate) || !reader.ReadPod(step))
            {
                out_records.clear();
                return false;
            }
            rec.vertex_buffers[j].slot = slot;
            rec.vertex_buffers[j].pitch = pitch;
            rec.vertex_buffers[j].input_rate = static_cast<SDL_GPUVertexInputRate>(rate);
            rec.vertex_buffers[j].instance_step_rate = step;
        }

        uint32_t va_count = 0;
        if (!reader.ReadPod(va_count) || va_count > kMaxManifestSubItems)
        {
            out_records.clear();
            return false;
        }
        rec.vertex_attributes.resize(va_count);
        for (uint32_t j = 0; j < va_count; ++j)
        {
            uint32_t loc = 0, slot = 0, fmt = 0, off = 0;
            if (!reader.ReadPod(loc) || !reader.ReadPod(slot) || !reader.ReadPod(fmt) || !reader.ReadPod(off))
            {
                out_records.clear();
                return false;
            }
            rec.vertex_attributes[j].location = loc;
            rec.vertex_attributes[j].buffer_slot = slot;
            rec.vertex_attributes[j].format = static_cast<SDL_GPUVertexElementFormat>(fmt);
            rec.vertex_attributes[j].offset = off;
        }

        uint32_t prim = 0, fill = 0, cull = 0, ff = 0, sc = 0, sm = 0, cmp = 0;
        uint8_t dbias = 0, dclip = 0, emask = 0, atoc = 0, ztest = 0, zwrite = 0, stest = 0;
        if (!reader.ReadPod(prim) || !reader.ReadPod(fill) || !reader.ReadPod(cull) || !reader.ReadPod(ff) ||
            !reader.ReadPod(rec.rasterizer_state.depth_bias_constant_factor) ||
            !reader.ReadPod(rec.rasterizer_state.depth_bias_clamp) ||
            !reader.ReadPod(rec.rasterizer_state.depth_bias_slope_factor) || !reader.ReadPod(dbias) ||
            !reader.ReadPod(dclip) || !reader.ReadPod(sc) || !reader.ReadPod(sm) || !reader.ReadPod(emask) ||
            !reader.ReadPod(atoc) || !reader.ReadPod(cmp) ||
            !reader.ReadStencil(rec.depth_stencil_state.front_stencil_state) ||
            !reader.ReadStencil(rec.depth_stencil_state.back_stencil_state) ||
            !reader.ReadPod(rec.depth_stencil_state.compare_mask) ||
            !reader.ReadPod(rec.depth_stencil_state.write_mask) || !reader.ReadPod(ztest) || !reader.ReadPod(zwrite) ||
            !reader.ReadPod(stest))
        {
            out_records.clear();
            return false;
        }

        rec.primitive_type = static_cast<SDL_GPUPrimitiveType>(prim);
        rec.rasterizer_state.fill_mode = static_cast<SDL_GPUFillMode>(fill);
        rec.rasterizer_state.cull_mode = static_cast<SDL_GPUCullMode>(cull);
        rec.rasterizer_state.front_face = static_cast<SDL_GPUFrontFace>(ff);
        rec.rasterizer_state.enable_depth_bias = (dbias != 0);
        rec.rasterizer_state.enable_depth_clip = (dclip != 0);
        rec.multisample_state.sample_count = static_cast<SDL_GPUSampleCount>(sc);
        rec.multisample_state.sample_mask = sm;
        rec.multisample_state.enable_mask = (emask != 0);
        rec.multisample_state.enable_alpha_to_coverage = (atoc != 0);
        rec.depth_stencil_state.compare_op = static_cast<SDL_GPUCompareOp>(cmp);
        rec.depth_stencil_state.enable_depth_test = (ztest != 0);
        rec.depth_stencil_state.enable_depth_write = (zwrite != 0);
        rec.depth_stencil_state.enable_stencil_test = (stest != 0);

        uint32_t ct_count = 0;
        if (!reader.ReadPod(ct_count) || ct_count > kMaxManifestSubItems)
        {
            out_records.clear();
            return false;
        }
        rec.color_targets.resize(ct_count);
        for (uint32_t j = 0; j < ct_count; ++j)
        {
            uint32_t cfmt = 0, scb = 0, dcb = 0, cop = 0, sab = 0, dab = 0, aop = 0;
            uint8_t cwm = 0, ebl = 0, ecwm = 0;
            if (!reader.ReadPod(cfmt) || !reader.ReadPod(scb) || !reader.ReadPod(dcb) || !reader.ReadPod(cop) ||
                !reader.ReadPod(sab) || !reader.ReadPod(dab) || !reader.ReadPod(aop) || !reader.ReadPod(cwm) ||
                !reader.ReadPod(ebl) || !reader.ReadPod(ecwm))
            {
                out_records.clear();
                return false;
            }
            auto& ct = rec.color_targets[j];
            ct.format = static_cast<SDL_GPUTextureFormat>(cfmt);
            ct.blend_state.src_color_blendfactor = static_cast<SDL_GPUBlendFactor>(scb);
            ct.blend_state.dst_color_blendfactor = static_cast<SDL_GPUBlendFactor>(dcb);
            ct.blend_state.color_blend_op = static_cast<SDL_GPUBlendOp>(cop);
            ct.blend_state.src_alpha_blendfactor = static_cast<SDL_GPUBlendFactor>(sab);
            ct.blend_state.dst_alpha_blendfactor = static_cast<SDL_GPUBlendFactor>(dab);
            ct.blend_state.alpha_blend_op = static_cast<SDL_GPUBlendOp>(aop);
            ct.blend_state.color_write_mask = cwm;
            ct.blend_state.enable_blend = (ebl != 0);
            ct.blend_state.enable_color_write_mask = (ecwm != 0);
        }

        uint32_t dsfmt = 0;
        uint8_t has_ds = 0;
        if (!reader.ReadPod(dsfmt) || !reader.ReadPod(has_ds) || !reader.ReadString(rec.debug_label))
        {
            out_records.clear();
            return false;
        }
        rec.depth_stencil_format = static_cast<SDL_GPUTextureFormat>(dsfmt);
        rec.has_depth_stencil_target = (has_ds != 0);
        out_records.push_back(std::move(rec));
    }

    if (reader.Remaining() != 0)
    {
        out_records.clear();
        return false;
    }
    return true;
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

SDL_GPUGraphicsPipeline* SdlGpuPsoCache::GetOrCreate(const SdlGpuPsoDesc& desc, std::string* out_error,
                                                     bool quiet_probe)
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
        if (out_error)
            *out_error = err;
        if (quiet_probe)
            return nullptr;
        Msg("! [sdl][gpu][error]: %s", err.c_str());
        Msg("! [sdl][gpu][pso]: %s: %s", label.c_str(), err.c_str());
        m_pipelines.emplace(desc, Entry{nullptr, std::move(label), std::move(err)});
        return nullptr;
    }

    m_pipelines.emplace(desc, Entry{pipeline, std::move(label), {}});
    ++m_valid_pipeline_count;
    return pipeline;
}

bool SdlGpuPsoCache::SaveManifest(const std::filesystem::path& path, shader_compiler::TargetFormat target_format,
                                  size_t max_entries) const
{
    if (path.empty())
        return false;

    const size_t cap = std::min(max_entries, MANIFEST_MAX_ENTRIES);
    if (cap == 0)
        return false;

    std::vector<std::vector<uint8_t>> serialized_entries;
    std::unordered_set<std::string> seen_blobs;

    auto try_add_record = [&](const ManifestRecord& rec)
    {
        if (serialized_entries.size() >= cap)
            return;
        if (rec.vs.logical_name.empty() && rec.vs.canonical_file.empty())
            return;
        if (rec.ps.logical_name.empty() && rec.ps.canonical_file.empty())
            return;
        std::vector<uint8_t> blob = SerializeRecord(rec);
        std::string blob_key(reinterpret_cast<const char*>(blob.data()), blob.size());
        if (seen_blobs.insert(std::move(blob_key)).second)
            serialized_entries.push_back(std::move(blob));
    };

    for (const auto& [desc, entry] : m_pipelines)
    {
        if (!entry.pipeline || !desc.vertex_shader || !desc.fragment_shader)
            continue;
        ManifestRecord rec{};
        rec.vs = {desc.vertex_shader->logical_name, desc.vertex_shader->canonical_file,
                  desc.vertex_shader->metadata.stage, desc.vertex_shader->metadata.cache_key};
        rec.ps = {desc.fragment_shader->logical_name, desc.fragment_shader->canonical_file,
                  desc.fragment_shader->metadata.stage, desc.fragment_shader->metadata.cache_key};
        rec.vertex_buffers = desc.vertex_buffers;
        rec.vertex_attributes = desc.vertex_attributes;
        rec.primitive_type = desc.primitive_type;
        rec.rasterizer_state = desc.rasterizer_state;
        rec.multisample_state = desc.multisample_state;
        rec.depth_stencil_state = desc.depth_stencil_state;
        rec.color_targets = desc.color_targets;
        rec.depth_stencil_format = desc.depth_stencil_format;
        rec.has_depth_stencil_target = desc.has_depth_stencil_target;
        rec.debug_label = entry.debug_label;
        try_add_record(rec);
    }

    if (serialized_entries.empty())
        return false;

    // Merge prior valid manifest entries up to cap so level transitions accumulate without clobbering.
    std::vector<ManifestRecord> existing;
    if (ReadManifestFile(path, target_format, existing))
    {
        for (const auto& rec : existing)
        {
            if (serialized_entries.size() >= cap)
                break;
            try_add_record(rec);
        }
    }

    std::vector<uint8_t> payload;
    for (const auto& blob : serialized_entries)
        payload.insert(payload.end(), blob.begin(), blob.end());

    ManifestHeader hdr{};
    hdr.magic = MANIFEST_MAGIC;
    hdr.manifest_schema = MANIFEST_SCHEMA_VERSION;
    hdr.shader_cache_schema = shader_compiler::ShaderCompiler::CACHE_SCHEMA_VERSION;
    hdr.target_format = static_cast<uint32_t>(target_format);
    hdr.entry_count = static_cast<uint32_t>(serialized_entries.size());
    hdr.payload_crc32 = payload.empty() ? 0u : crc32(payload.data(), static_cast<u32>(payload.size()));

    std::error_code ec;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);

    std::filesystem::path tmp_path = path;
    tmp_path += ".tmp";

    std::FILE* f = std::fopen(tmp_path.c_str(), "wb");
    if (!f)
        return false;

    bool ok = std::fwrite(&hdr, sizeof(hdr), 1, f) == 1;
    if (ok && !payload.empty())
        ok = std::fwrite(payload.data(), 1, payload.size(), f) == payload.size();
    ok = (std::fflush(f) == 0) && ok;
    ok = (std::fclose(f) == 0) && ok;

    if (ok)
    {
        std::filesystem::rename(tmp_path, path, ec);
        ok = !ec;
    }
    if (!ok)
        std::filesystem::remove(tmp_path, ec);
    return ok;
}

SdlGpuPsoManifestStats SdlGpuPsoCache::WarmupFromManifest(const std::filesystem::path& path,
                                                          shader_compiler::TargetFormat target_format,
                                                          const StageResolveFn& resolve_stage)
{
    SdlGpuPsoManifestStats stats{};
    if (!m_device || !resolve_stage)
        return stats;

    std::vector<ManifestRecord> records;
    if (!ReadManifestFile(path, target_format, records))
        return stats;

    stats.ok = true;
    stats.loaded = records.size();

    for (auto& rec : records)
    {
        const SdlGpuCompiledStage* vs = resolve_stage(rec.vs);
        const SdlGpuCompiledStage* ps = resolve_stage(rec.ps);
        if (!vs || !ps || !vs->gpu_shader || !ps->gpu_shader)
        {
            ++stats.skipped;
            continue;
        }

        SdlGpuPsoDesc desc{};
        desc.vertex_shader = vs;
        desc.fragment_shader = ps;
        desc.vertex_buffers = std::move(rec.vertex_buffers);
        desc.vertex_attributes = std::move(rec.vertex_attributes);
        desc.primitive_type = rec.primitive_type;
        desc.rasterizer_state = rec.rasterizer_state;
        desc.multisample_state = rec.multisample_state;
        desc.depth_stencil_state = rec.depth_stencil_state;
        desc.color_targets = std::move(rec.color_targets);
        desc.depth_stencil_format = rec.depth_stencil_format;
        desc.has_depth_stencil_target = rec.has_depth_stencil_target;
        desc.debug_label = std::move(rec.debug_label);

        const size_t before = m_valid_pipeline_count;
        std::string err;
        SDL_GPUGraphicsPipeline* pso = GetOrCreate(desc, &err, /*quiet_probe=*/true);
        if (pso)
        {
            if (m_valid_pipeline_count > before)
                ++stats.warmed;
        }
        else
        {
            ++stats.skipped;
        }
    }

    return stats;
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
