#include "render/shader_compiler/ShaderCompiler.hpp"

#include "Sha256.hpp"
#include "SpirvPatcher.hpp"

#include "vfs/vfs.h"

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#if defined(XRAY_GLSLANG_FETCHED)
#include <SPIRV/GlslangToSpv.h>
#elif __has_include(<glslang/SPIRV/GlslangToSpv.h>)
#include <glslang/SPIRV/GlslangToSpv.h>
#else
#include <SPIRV/GlslangToSpv.h>
#endif

#if defined(XRAY_SPIRV_CROSS_FETCHED)
#include <spirv_cross.hpp>
#include <spirv_msl.hpp>
#elif __has_include(<spirv_cross/spirv_cross.hpp>)
#include <spirv_cross/spirv_cross.hpp>
#include <spirv_cross/spirv_msl.hpp>
#else
#include <spirv_cross.hpp>
#include <spirv_msl.hpp>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <exception>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace xray::render::shader_compiler
{
namespace
{
std::atomic<bool> g_glslang_torn_down{false};

struct GlslangLifetime
{
    std::mutex mutex;
    uint32_t refcount{0};

    ~GlslangLifetime()
    {
        // Only mark torn down; do not call glslang::FinalizeProcess() during static
        // teardown where libglslang internal statics may already be destroyed.
        g_glslang_torn_down.store(true, std::memory_order_release);
    }
};

GlslangLifetime& glslang_lifetime()
{
    static GlslangLifetime state;
    return state;
}

void acquire_glslang()
{
    if (g_glslang_torn_down.load(std::memory_order_acquire))
        return;
    auto& state = glslang_lifetime();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.refcount == 0)
        glslang::InitializeProcess();
    ++state.refcount;
}

void release_glslang()
{
    if (g_glslang_torn_down.load(std::memory_order_acquire))
        return;
    auto& state = glslang_lifetime();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.refcount > 0 && --state.refcount == 0)
        glslang::FinalizeProcess();
}

std::string normalize_rel_path(std::string_view raw)
{
    std::string s(raw);
    std::replace(s.begin(), s.end(), '\\', '/');
    std::filesystem::path p(s);
    std::string norm = p.lexically_normal().generic_string();
    while (norm.size() >= 2 && norm[0] == '.' && norm[1] == '/')
        norm.erase(0, 2);
    return norm;
}

std::string parent_dir_of(std::string_view path)
{
    const size_t pos = path.rfind('/');
    if (pos == std::string_view::npos)
        return {};
    return std::string(path.substr(0, pos));
}

bool read_disk_file(const std::filesystem::path& path, std::string& out_text)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
        return false;
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    std::ostringstream oss;
    oss << in.rdbuf();
    out_text = oss.str();
    return true;
}

bool read_vfs_file(std::string_view vfs_root, std::string_view rel_path, std::string& out_text,
                   std::string& out_resolved_name)
{
    if (!xr_FS || vfs_root.empty())
        return false;
    std::string full(vfs_root);
    std::replace(full.begin(), full.end(), '\\', '/');
    if (!full.empty() && full.back() != '/')
        full.push_back('/');
    full += rel_path;

    IReader* reader = FS.r_open(full.c_str());
    if (!reader)
        return false;
    const size_t len = reader->length();
    out_text.resize(len);
    if (len > 0)
        reader->r(out_text.data(), len);
    FS.r_close(reader);
    out_resolved_name = normalize_rel_path(rel_path);
    return true;
}

bool load_shader_file(std::string_view rel_path, const CompileOptions& options, std::string& out_text,
                      std::string& out_resolved_name)
{
    const std::string norm = normalize_rel_path(rel_path);
    if (norm.empty() || norm.rfind("..", 0) == 0)
        return false;

    if (options.custom_resolver && options.custom_resolver(norm, out_text, out_resolved_name))
    {
        if (out_resolved_name.empty())
            out_resolved_name = norm;
        else
            out_resolved_name = normalize_rel_path(out_resolved_name);
        return true;
    }

    if (!options.shader_root.empty())
    {
        const std::filesystem::path candidate = options.shader_root / norm;
        if (read_disk_file(candidate, out_text))
        {
            out_resolved_name = norm;
            return true;
        }
    }

    if (read_vfs_file(options.vfs_shader_root, norm, out_text, out_resolved_name))
        return true;

    return false;
}

std::string normalize_newlines(std::string_view src)
{
    std::string out;
    out.reserve(src.size());
    for (size_t i = 0; i < src.size(); ++i)
    {
        if (src[i] == '\r')
        {
            out.push_back('\n');
            if (i + 1 < src.size() && src[i + 1] == '\n')
                ++i;
        }
        else
        {
            out.push_back(src[i]);
        }
    }
    return out;
}

std::string prepare_glsl_source(std::string_view raw_source, const std::vector<MacroDefine>& defines)
{
    const std::string src = normalize_newlines(raw_source);

    // Locate optional #version directive (after any leading comments/whitespace) so
    // GL_GOOGLE_include_directive and #define/#undef lines are injected right after #version.
    size_t i = 0;
    size_t line_num = 1;
    bool found_version = false;
    size_t version_end = 0;
    size_t next_line_num = 1;

    while (i < src.size())
    {
        const char c = src[i];
        if (c == ' ' || c == '\t')
        {
            ++i;
            continue;
        }
        if (c == '\n')
        {
            ++line_num;
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '/')
        {
            i += 2;
            while (i < src.size() && src[i] != '\n')
                ++i;
            continue;
        }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '*')
        {
            i += 2;
            while (i + 1 < src.size() && !(src[i] == '*' && src[i + 1] == '/'))
            {
                if (src[i] == '\n')
                    ++line_num;
                ++i;
            }
            if (i + 1 < src.size())
                i += 2;
            else
                i = src.size();
            continue;
        }
        if (c == '#')
        {
            size_t j = i + 1;
            while (j < src.size() && (src[j] == ' ' || src[j] == '\t'))
                ++j;
            if (src.compare(j, 7, "version") == 0 &&
                (j + 7 == src.size() || std::isspace(static_cast<unsigned char>(src[j + 7])) != 0))
            {
                found_version = true;
                size_t eol = src.find('\n', j);
                if (eol == std::string::npos)
                    eol = src.size();
                version_end = eol;
                next_line_num = line_num + 1;
            }
        }
        break;
    }

    std::string out;
    out.reserve(src.size() + 256);

    if (found_version)
    {
        out.append(src, 0, version_end);
        out.push_back('\n');
    }
    else
    {
        out += "#version 450\n";
    }

    out += "#extension GL_GOOGLE_include_directive : enable\n";
    for (const auto& d : defines)
    {
        if (d.undef)
        {
            out += "#undef ";
            out += d.name;
            out.push_back('\n');
        }
        else
        {
            out += "#define ";
            out += d.name;
            if (!d.value.empty())
            {
                out.push_back(' ');
                out += d.value;
            }
            out.push_back('\n');
        }
    }

    if (found_version)
    {
        out += "#line ";
        out += std::to_string(next_line_num);
        out.push_back('\n');
        if (version_end < src.size() && src[version_end] == '\n')
            out.append(src, version_end + 1, src.size() - (version_end + 1));
        else if (version_end < src.size())
            out.append(src, version_end, src.size() - version_end);
    }
    else
    {
        out += "#line 1\n";
        out.append(src);
    }

    return out;
}

class ShaderIncluder final : public glslang::TShader::Includer
{
public:
    struct RecordedInclude
    {
        std::string name;
        std::string content;
    };

    explicit ShaderIncluder(const CompileOptions& options) : m_options(options) {}

    IncludeResult* includeLocal(const char* headerName, const char* includerName, size_t) override
    {
        return resolve(headerName, includerName);
    }

    IncludeResult* includeSystem(const char* headerName, const char* includerName, size_t) override
    {
        return resolve(headerName, includerName);
    }

    void releaseInclude(IncludeResult* result) override { delete result; }

    const std::vector<RecordedInclude>& RecordedIncludes() const noexcept { return m_recorded; }

private:
    IncludeResult* resolve(const char* headerName, const char* includerName)
    {
        if (!headerName || headerName[0] == '\0')
            return nullptr;

        const std::string req = normalize_rel_path(headerName);
        std::vector<std::string> candidates;
        if (includerName && includerName[0] != '\0')
        {
            const std::string inc_norm = normalize_rel_path(includerName);
            const std::string dir = parent_dir_of(inc_norm);
            if (!dir.empty())
                candidates.push_back(normalize_rel_path(dir + "/" + req));
        }
        candidates.push_back(req);

        for (const auto& cand : candidates)
        {
            std::string content;
            std::string resolved_name;
            if (load_shader_file(cand, m_options, content, resolved_name))
            {
                auto storage = std::make_unique<std::string>(normalize_newlines(content));
                const char* ptr = storage->data();
                const size_t len = storage->size();

                if (m_seen_names.insert(resolved_name).second)
                    m_recorded.push_back(RecordedInclude{resolved_name, *storage});

                m_owned_buffers.push_back(std::move(storage));
                return new IncludeResult(resolved_name, ptr, len, nullptr);
            }
        }
        return nullptr;
    }

    const CompileOptions& m_options;
    std::vector<std::unique_ptr<std::string>> m_owned_buffers;
    std::vector<RecordedInclude> m_recorded;
    std::unordered_set<std::string> m_seen_names;
};

std::string compute_cache_key(const std::string& prepared_source,
                              const std::vector<ShaderIncluder::RecordedInclude>& includes, ShaderStage stage,
                              const CompileOptions& options)
{
    detail::Sha256 hasher;
    hasher.UpdateU32(ShaderCompiler::CACHE_SCHEMA_VERSION);
    hasher.UpdateU8(static_cast<uint8_t>(options.target));
    hasher.UpdateU8(static_cast<uint8_t>(stage));
    hasher.UpdateU8(
        (stage == ShaderStage::Vertex && options.target == TargetFormat::MSL && options.flip_vert_y_msl) ? 1u : 0u);
    hasher.UpdateU8(
        (stage == ShaderStage::Vertex && options.target == TargetFormat::SPIRV && options.flip_vert_y_spirv) ? 1u : 0u);
    hasher.UpdateU32(static_cast<uint32_t>(prepared_source.size()));
    hasher.Update(prepared_source);
    hasher.UpdateU32(static_cast<uint32_t>(includes.size()));
    for (const auto& inc : includes)
    {
        hasher.UpdateU32(static_cast<uint32_t>(inc.name.size()));
        hasher.Update(inc.name);
        hasher.UpdateU32(static_cast<uint32_t>(inc.content.size()));
        hasher.Update(inc.content);
    }
    return hasher.FinalizeHex();
}

void setup_glslang_shader(glslang::TShader& shader, EShLanguage lang, const char* const* source_ptr,
                          const int* source_len, const char* const* source_name)
{
    shader.setStringsWithLengthsAndNames(source_ptr, source_len, source_name, 1);
    shader.setEntryPoint("main");
    shader.setSourceEntryPoint("main");
    shader.setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
    shader.setAutoMapBindings(true);
    shader.setAutoMapLocations(true);
}

// glslang::TShader::setInvertY() is HLSL-only (a no-op for EShSourceGlsl), so for SPIR-V vertex shaders
// with flip_vert_y_spirv enabled we negate BuiltIn Position.y directly in the SPIR-V stream before OpReturn.
bool invert_spirv_position_y(std::vector<uint32_t>& spirv, std::string* error)
{
    constexpr uint32_t kSpirvMagic = 0x07230203u;
    constexpr uint16_t kOpEntryPoint = 15u;
    constexpr uint16_t kOpTypeInt = 21u;
    constexpr uint16_t kOpTypeFloat = 22u;
    constexpr uint16_t kOpTypePointer = 32u;
    constexpr uint16_t kOpConstant = 43u;
    constexpr uint16_t kOpFunction = 54u;
    constexpr uint16_t kOpFunctionEnd = 56u;
    constexpr uint16_t kOpVariable = 59u;
    constexpr uint16_t kOpLoad = 61u;
    constexpr uint16_t kOpStore = 62u;
    constexpr uint16_t kOpAccessChain = 65u;
    constexpr uint16_t kOpDecorate = 71u;
    constexpr uint16_t kOpMemberDecorate = 72u;
    constexpr uint16_t kOpFNegate = 127u;
    constexpr uint16_t kOpReturn = 253u;

    constexpr uint32_t kExecutionModelVertex = 0u;
    constexpr uint32_t kStorageClassOutput = 3u;
    constexpr uint32_t kDecorationBuiltIn = 11u;
    constexpr uint32_t kBuiltInPosition = 0u;

    if (spirv.size() < 5 || spirv[0] != kSpirvMagic)
    {
        if (error)
            *error = "Invalid SPIR-V header for Y-inversion";
        return false;
    }

    uint32_t vertex_entry_fn = 0;
    uint32_t float32_type_id = 0;
    uint32_t int32_type_id = 0;
    uint32_t uint32_type_id = 0;
    uint32_t output_ptr_float_id = 0;
    size_t first_function_idx = spirv.size();

    std::unordered_set<uint32_t> direct_pos_vars;
    std::unordered_map<uint32_t, uint32_t> struct_pos_member; // struct_type_id -> member_idx
    struct PtrTypeInfo
    {
        uint32_t storage_class{};
        uint32_t pointee_type{};
    };
    std::unordered_map<uint32_t, PtrTypeInfo> ptr_types;
    struct OutputVar
    {
        uint32_t var_id{};
        uint32_t ptr_type_id{};
    };
    std::vector<OutputVar> output_vars;
    struct ConstKey
    {
        uint32_t type_id{};
        uint32_t value{};
    };
    std::vector<std::pair<ConstKey, uint32_t>> constants_32;

    size_t idx = 5;
    while (idx < spirv.size())
    {
        const uint32_t inst = spirv[idx];
        const uint32_t wc = inst >> 16;
        const uint16_t op = static_cast<uint16_t>(inst & 0xFFFFu);
        if (wc == 0 || idx + wc > spirv.size())
        {
            if (error)
                *error = "Malformed SPIR-V instruction stream during Y-inversion";
            return false;
        }

        if (op == kOpFunction && first_function_idx == spirv.size())
            first_function_idx = idx;

        if (op == kOpEntryPoint && wc >= 4 && spirv[idx + 1] == kExecutionModelVertex)
            vertex_entry_fn = spirv[idx + 2];
        else if (op == kOpDecorate && wc >= 4 && spirv[idx + 2] == kDecorationBuiltIn &&
                 spirv[idx + 3] == kBuiltInPosition)
            direct_pos_vars.insert(spirv[idx + 1]);
        else if (op == kOpMemberDecorate && wc >= 5 && spirv[idx + 3] == kDecorationBuiltIn &&
                 spirv[idx + 4] == kBuiltInPosition)
            struct_pos_member[spirv[idx + 1]] = spirv[idx + 2];
        else if (op == kOpTypeFloat && wc >= 3 && spirv[idx + 2] == 32u)
            float32_type_id = spirv[idx + 1];
        else if (op == kOpTypeInt && wc >= 4 && spirv[idx + 2] == 32u)
        {
            if (spirv[idx + 3] == 1u)
                int32_type_id = spirv[idx + 1];
            else if (spirv[idx + 3] == 0u)
                uint32_type_id = spirv[idx + 1];
        }
        else if (op == kOpTypePointer && wc == 4)
        {
            ptr_types[spirv[idx + 1]] = PtrTypeInfo{spirv[idx + 2], spirv[idx + 3]};
            if (spirv[idx + 2] == kStorageClassOutput && float32_type_id != 0 && spirv[idx + 3] == float32_type_id)
                output_ptr_float_id = spirv[idx + 1];
        }
        else if (op == kOpConstant && wc == 4)
            constants_32.push_back({ConstKey{spirv[idx + 1], spirv[idx + 3]}, spirv[idx + 2]});
        else if (op == kOpVariable && wc >= 4 && spirv[idx + 3] == kStorageClassOutput)
            output_vars.push_back(OutputVar{spirv[idx + 2], spirv[idx + 1]});

        idx += wc;
    }

    if (first_function_idx == spirv.size() || vertex_entry_fn == 0 || float32_type_id == 0)
        return true;

    // Re-check output_ptr_float_id in case OpTypePointer appeared before OpTypeFloat in any stream.
    if (output_ptr_float_id == 0)
    {
        for (const auto& [pid, pinfo] : ptr_types)
        {
            if (pinfo.storage_class == kStorageClassOutput && pinfo.pointee_type == float32_type_id)
            {
                output_ptr_float_id = pid;
                break;
            }
        }
    }

    uint32_t pos_var_id = 0;
    bool pos_is_struct = false;
    uint32_t pos_member_idx = 0;
    for (const auto& ov : output_vars)
    {
        if (direct_pos_vars.count(ov.var_id) != 0)
        {
            pos_var_id = ov.var_id;
            pos_is_struct = false;
            break;
        }
        const auto pt_it = ptr_types.find(ov.ptr_type_id);
        if (pt_it != ptr_types.end())
        {
            const auto sm_it = struct_pos_member.find(pt_it->second.pointee_type);
            if (sm_it != struct_pos_member.end())
            {
                pos_var_id = ov.var_id;
                pos_is_struct = true;
                pos_member_idx = sm_it->second;
                break;
            }
        }
    }

    if (pos_var_id == 0)
        return true;

    uint32_t next_id = spirv[3];
    std::vector<uint32_t> new_globals;

    if (output_ptr_float_id == 0)
    {
        output_ptr_float_id = next_id++;
        new_globals.push_back((4u << 16) | kOpTypePointer);
        new_globals.push_back(output_ptr_float_id);
        new_globals.push_back(kStorageClassOutput);
        new_globals.push_back(float32_type_id);
    }

    uint32_t index_int_type_id = int32_type_id != 0 ? int32_type_id : uint32_type_id;
    if (index_int_type_id == 0)
    {
        index_int_type_id = next_id++;
        new_globals.push_back((4u << 16) | kOpTypeInt);
        new_globals.push_back(index_int_type_id);
        new_globals.push_back(32u);
        new_globals.push_back(1u);
    }

    auto find_or_emit_const = [&](uint32_t val) -> uint32_t
    {
        for (const auto& [k, cid] : constants_32)
        {
            if (k.type_id == index_int_type_id && k.value == val)
                return cid;
        }
        const uint32_t cid = next_id++;
        new_globals.push_back((4u << 16) | kOpConstant);
        new_globals.push_back(index_int_type_id);
        new_globals.push_back(cid);
        new_globals.push_back(val);
        constants_32.push_back({ConstKey{index_int_type_id, val}, cid});
        return cid;
    };

    const uint32_t const_member_id = pos_is_struct ? find_or_emit_const(pos_member_idx) : 0u;
    const uint32_t const_y_id = find_or_emit_const(1u);

    std::vector<uint32_t> patched;
    patched.reserve(spirv.size() + new_globals.size() + 32);
    patched.insert(patched.end(), spirv.begin(), spirv.begin() + static_cast<std::ptrdiff_t>(first_function_idx));
    patched.insert(patched.end(), new_globals.begin(), new_globals.end());

    bool in_entry_fn = false;
    idx = first_function_idx;
    while (idx < spirv.size())
    {
        const uint32_t inst = spirv[idx];
        const uint32_t wc = inst >> 16;
        const uint16_t op = static_cast<uint16_t>(inst & 0xFFFFu);
        if (wc == 0 || idx + wc > spirv.size())
        {
            if (error)
                *error = "Malformed SPIR-V function stream during Y-inversion";
            return false;
        }

        if (op == kOpFunction && wc >= 3)
            in_entry_fn = (spirv[idx + 2] == vertex_entry_fn);
        else if (op == kOpFunctionEnd)
            in_entry_fn = false;

        if (in_entry_fn && op == kOpReturn)
        {
            const uint32_t pos_y_ptr = next_id++;
            const uint32_t pos_y = next_id++;
            const uint32_t neg_y = next_id++;

            if (pos_is_struct)
            {
                patched.push_back((6u << 16) | kOpAccessChain);
                patched.push_back(output_ptr_float_id);
                patched.push_back(pos_y_ptr);
                patched.push_back(pos_var_id);
                patched.push_back(const_member_id);
                patched.push_back(const_y_id);
            }
            else
            {
                patched.push_back((5u << 16) | kOpAccessChain);
                patched.push_back(output_ptr_float_id);
                patched.push_back(pos_y_ptr);
                patched.push_back(pos_var_id);
                patched.push_back(const_y_id);
            }

            patched.push_back((4u << 16) | kOpLoad);
            patched.push_back(float32_type_id);
            patched.push_back(pos_y);
            patched.push_back(pos_y_ptr);

            patched.push_back((4u << 16) | kOpFNegate);
            patched.push_back(float32_type_id);
            patched.push_back(neg_y);
            patched.push_back(pos_y);

            patched.push_back((3u << 16) | kOpStore);
            patched.push_back(pos_y_ptr);
            patched.push_back(neg_y);
        }

        patched.insert(patched.end(), spirv.begin() + static_cast<std::ptrdiff_t>(idx),
                       spirv.begin() + static_cast<std::ptrdiff_t>(idx + wc));
        idx += wc;
    }

    patched[3] = next_id;
    spirv = std::move(patched);
    return true;
}

ReflectedTextureType map_texture_type(const spirv_cross::SPIRType& type) noexcept
{
    if (type.basetype != spirv_cross::SPIRType::SampledImage && type.basetype != spirv_cross::SPIRType::Image)
        return ReflectedTextureType::Unknown;
    switch (type.image.dim)
    {
    case spv::Dim1D:
        return ReflectedTextureType::Texture1D;
    case spv::Dim2D:
        return type.image.arrayed ? ReflectedTextureType::Texture2DArray : ReflectedTextureType::Texture2D;
    case spv::Dim3D:
        return ReflectedTextureType::Texture3D;
    case spv::DimCube:
        return type.image.arrayed ? ReflectedTextureType::TextureCubeArray : ReflectedTextureType::TextureCube;
    case spv::DimBuffer:
        return ReflectedTextureType::Buffer;
    default:
        return ReflectedTextureType::Unknown;
    }
}

std::string resolve_resource_name(const spirv_cross::Compiler& compiler, const spirv_cross::Resource& res)
{
    if (!res.name.empty())
        return res.name;
    const std::string& by_id = compiler.get_name(res.id);
    if (!by_id.empty())
        return by_id;
    return compiler.get_name(res.base_type_id);
}
} // namespace

ShaderCompiler::ShaderCompiler()
{
    acquire_glslang();
}

ShaderCompiler::~ShaderCompiler()
{
    release_glslang();
}

CompileResult ShaderCompiler::CompileFile(std::string_view logical_or_file, ShaderStage stage,
                                          const VariantTable* variants, const CompileOptions& options) const
{
    std::string target_file = normalize_rel_path(logical_or_file);
    CompileOptions effective_options = options;

    bool resolved_from_variants = false;
    if (variants)
    {
        if (const auto resolved = variants->Resolve(logical_or_file, stage))
        {
            target_file = resolved->canonical_file;
            effective_options.global_defines.insert(effective_options.global_defines.end(), resolved->defines.begin(),
                                                    resolved->defines.end());
            resolved_from_variants = true;
        }
    }

    const size_t last_slash = target_file.rfind('/');
    const size_t last_dot = target_file.rfind('.');
    const bool has_ext = (last_dot != std::string::npos) && (last_slash == std::string::npos || last_dot > last_slash);
    if (!resolved_from_variants && !target_file.empty() && !has_ext)
        target_file.append((stage == ShaderStage::Vertex) ? ".vs" : ".ps");

    std::string source_text;
    std::string resolved_name;
    if (!load_shader_file(target_file, effective_options, source_text, resolved_name))
    {
        CompileResult res;
        res.error = "Failed to load shader source: " + target_file;
        return res;
    }

    return CompileSource(resolved_name, source_text, stage, effective_options);
}

CompileResult ShaderCompiler::CompileSource(std::string_view source_name, std::string_view glsl_source,
                                            ShaderStage stage, const CompileOptions& options) const
{
    CompileResult result;
    const auto compile_start = std::chrono::steady_clock::now();

    const std::string norm_name = source_name.empty() ? std::string("shader") : normalize_rel_path(source_name);
    const std::string prepared_source = prepare_glsl_source(glsl_source, options.global_defines);

    const EShLanguage lang = (stage == ShaderStage::Vertex) ? EShLangVertex : EShLangFragment;
    const EShMessages messages = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
    const TBuiltInResource* resources = GetDefaultResources();

    const char* src_ptr = prepared_source.c_str();
    const int src_len = static_cast<int>(prepared_source.size());
    const char* name_ptr = norm_name.c_str();

    std::filesystem::path cache_file_path;
    const bool use_disk_cache = options.enable_disk_cache && !options.cache_dir.empty();
    if (use_disk_cache)
    {
        const auto cache_start = std::chrono::steady_clock::now();
        ShaderIncluder pre_includer(options);
        glslang::TShader pre_shader(lang);
        setup_glslang_shader(pre_shader, lang, &src_ptr, &src_len, &name_ptr);
        std::string preprocessed_discard;
        if (pre_shader.preprocess(resources, 450, ENoProfile, false, false, messages, &preprocessed_discard,
                                  pre_includer))
        {
            const std::string key = compute_cache_key(prepared_source, pre_includer.RecordedIncludes(), stage, options);
            cache_file_path = options.cache_dir / (key + ".xsgc");

            std::error_code ec;
            if (std::filesystem::is_regular_file(cache_file_path, ec))
            {
                CompiledShader cached;
                if (ReadCacheFile(cache_file_path, cached) && cached.cache_key == key &&
                    cached.format == options.target && cached.stage == stage)
                {
                    const auto cache_end = std::chrono::steady_clock::now();
                    cached.from_cache = true;
                    result.ok = true;
                    result.shader = std::move(cached);
                    result.cache_read_ns = static_cast<uint64_t>(
                        std::chrono::duration_cast<std::chrono::nanoseconds>(cache_end - cache_start).count());
                    result.compile_ns = 0;
                    for (const auto& inc : pre_includer.RecordedIncludes())
                        result.resolved_includes.push_back(inc.name);
                    return result;
                }
            }
        }
    }

    ShaderIncluder includer(options);
    glslang::TShader shader(lang);
    setup_glslang_shader(shader, lang, &src_ptr, &src_len, &name_ptr);

    if (!shader.parse(resources, 450, false, messages, includer))
    {
        result.error = "GLSL compile error in '" + norm_name + "':\n" + shader.getInfoLog();
        return result;
    }

    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(messages))
    {
        result.error = "GLSL link error in '" + norm_name + "':\n" + program.getInfoLog();
        return result;
    }

    const glslang::TIntermediate* intermediate = program.getIntermediate(lang);
    if (!intermediate)
    {
        result.error = "Missing glslang intermediate for '" + norm_name + "'";
        return result;
    }

    std::vector<uint32_t> spirv;
    glslang::SpvOptions spv_opts{};
    spv_opts.disableOptimizer = true;
    spv_opts.validate = false;
    glslang::GlslangToSpv(*intermediate, spirv, &spv_opts);

    if (spirv.empty())
    {
        result.error = "GlslangToSpv produced empty SPIR-V for '" + norm_name + "'";
        return result;
    }

    const std::string cache_key = compute_cache_key(prepared_source, includer.RecordedIncludes(), stage, options);
    for (const auto& inc : includer.RecordedIncludes())
        result.resolved_includes.push_back(inc.name);

    try
    {
        spirv_cross::Compiler refl(spirv);
        const auto all_res = refl.get_shader_resources();

        for (const auto& ubo : all_res.uniform_buffers)
        {
            const auto& block_type = refl.get_type(ubo.base_type_id);
            const size_t ubo_bytes = refl.get_declared_struct_size(block_type);
            if (ubo_bytes > options.max_ubo_bytes)
            {
                result.error = "Uniform buffer '" + resolve_resource_name(refl, ubo) + "' byte size (" +
                               std::to_string(ubo_bytes) + ") exceeds SDL_GPU limit (" +
                               std::to_string(options.max_ubo_bytes) + ")";
                return result;
            }
        }

        const auto active_vars = refl.get_active_interface_variables();
        const auto active_res = refl.get_shader_resources(active_vars);

        const uint32_t target_sampler_set = (stage == ShaderStage::Vertex) ? 0u : 2u;
        const uint32_t target_ubo_set = (stage == ShaderStage::Vertex) ? 1u : 3u;

        struct SamplerCandidate
        {
            uint32_t id{};
            uint32_t orig_set{};
            uint32_t orig_binding{};
            std::string name;
            ReflectedTextureType tex_type{ReflectedTextureType::Texture2D};
            bool is_shadow{};
        };

        std::vector<SamplerCandidate> active_samplers;
        active_samplers.reserve(active_res.sampled_images.size());
        std::unordered_set<uint32_t> active_sampler_ids;
        active_sampler_ids.reserve(active_res.sampled_images.size());

        for (const auto& s : active_res.sampled_images)
        {
            const auto& type = refl.get_type(s.type_id);
            SamplerCandidate cand;
            cand.id = s.id;
            cand.orig_set = refl.get_decoration(s.id, spv::DecorationDescriptorSet);
            cand.orig_binding = refl.get_decoration(s.id, spv::DecorationBinding);
            cand.name = resolve_resource_name(refl, s);
            cand.tex_type = map_texture_type(type);
            cand.is_shadow = type.image.depth;
            active_sampler_ids.insert(s.id);
            active_samplers.push_back(std::move(cand));
        }

        std::sort(active_samplers.begin(), active_samplers.end(),
                  [](const SamplerCandidate& a, const SamplerCandidate& b)
                  {
                      return std::tie(a.orig_set, a.orig_binding, a.name, a.id) <
                             std::tie(b.orig_set, b.orig_binding, b.name, b.id);
                  });

        std::vector<detail::SpirvBindingRemap> remaps;
        result.shader.samplers.reserve(active_samplers.size());
        for (uint32_t slot = 0; slot < static_cast<uint32_t>(active_samplers.size()); ++slot)
        {
            const auto& sc = active_samplers[slot];
            remaps.push_back(detail::SpirvBindingRemap{sc.id, target_sampler_set, slot});

            ReflectedSampler rs;
            rs.name = sc.name;
            rs.slot = slot;
            rs.set = target_sampler_set;
            rs.texture_type = sc.tex_type;
            rs.is_shadow_compare = sc.is_shadow;
            result.shader.samplers.push_back(std::move(rs));
        }

        uint32_t inactive_sampler_slot = static_cast<uint32_t>(active_samplers.size());
        for (const auto& s : all_res.sampled_images)
        {
            if (active_sampler_ids.find(s.id) == active_sampler_ids.end())
                remaps.push_back(detail::SpirvBindingRemap{s.id, target_sampler_set, inactive_sampler_slot++});
        }

        // Reflect active UBO (prefer XRayGlobalsVS / XRayGlobalsPS if multiple exist)
        uint32_t primary_ubo_id = 0;
        if (!active_res.uniform_buffers.empty())
        {
            const char* preferred_ubo = (stage == ShaderStage::Vertex) ? "XRayGlobalsVS" : "XRayGlobalsPS";
            size_t chosen_idx = 0;
            for (size_t idx = 0; idx < active_res.uniform_buffers.size(); ++idx)
            {
                if (resolve_resource_name(refl, active_res.uniform_buffers[idx]) == preferred_ubo)
                {
                    chosen_idx = idx;
                    break;
                }
            }

            const auto& ubo = active_res.uniform_buffers[chosen_idx];
            primary_ubo_id = ubo.id;
            remaps.push_back(detail::SpirvBindingRemap{ubo.id, target_ubo_set, 0u});

            const auto& block_type = refl.get_type(ubo.base_type_id);
            result.shader.has_uniform_buffer = true;
            result.shader.uniform_buffer.name = resolve_resource_name(refl, ubo);
            result.shader.uniform_buffer.set = target_ubo_set;
            result.shader.uniform_buffer.binding = 0u;
            result.shader.uniform_buffer.byte_size = static_cast<uint32_t>(refl.get_declared_struct_size(block_type));

            const uint32_t member_count = static_cast<uint32_t>(block_type.member_types.size());
            result.shader.uniform_buffer.constants.reserve(member_count);
            for (uint32_t m = 0; m < member_count; ++m)
            {
                const auto& mtype = refl.get_type(block_type.member_types[m]);
                ReflectedConstant rc;
                rc.name = refl.get_member_name(ubo.base_type_id, m);
                rc.offset = refl.type_struct_member_offset(block_type, m);
                rc.size = static_cast<uint32_t>(refl.get_declared_struct_member_size(block_type, m));
                if (!mtype.array.empty())
                {
                    uint32_t elems = 1;
                    for (uint32_t d : mtype.array)
                        elems *= (d != 0 ? d : 1u);
                    rc.array_elements = elems;
                    rc.array_stride = refl.type_struct_member_array_stride(block_type, m);
                }
                rc.matrix_columns = mtype.columns;
                rc.matrix_rows = mtype.vecsize;
                if (mtype.columns > 1)
                {
                    if (refl.has_member_decoration(ubo.base_type_id, m, spv::DecorationMatrixStride))
                        rc.matrix_stride = refl.type_struct_member_matrix_stride(block_type, m);
                    rc.is_row_major = refl.has_member_decoration(ubo.base_type_id, m, spv::DecorationRowMajor);
                }
                rc.is_integer =
                    (mtype.basetype == spirv_cross::SPIRType::Int || mtype.basetype == spirv_cross::SPIRType::UInt ||
                     mtype.basetype == spirv_cross::SPIRType::Boolean);
                result.shader.uniform_buffer.constants.push_back(std::move(rc));
            }
        }

        uint32_t extra_ubo_binding = result.shader.has_uniform_buffer ? 1u : 0u;
        for (const auto& ubo : all_res.uniform_buffers)
        {
            if (ubo.id != primary_ubo_id)
                remaps.push_back(detail::SpirvBindingRemap{ubo.id, target_ubo_set, extra_ubo_binding++});
        }

        std::string patch_err;
        if (!detail::PatchSpirvBindings(spirv, remaps, &patch_err))
        {
            result.error = patch_err;
            return result;
        }

        result.shader.format = options.target;
        result.shader.stage = stage;
        result.shader.cache_key = cache_key;
        result.shader.from_cache = false;

        if (options.target == TargetFormat::SPIRV)
        {
            if (stage == ShaderStage::Vertex && options.flip_vert_y_spirv)
            {
                std::string flip_err;
                if (!invert_spirv_position_y(spirv, &flip_err))
                {
                    result.error = flip_err;
                    return result;
                }
            }
            result.shader.entry_point = "main";
            const size_t byte_len = spirv.size() * sizeof(uint32_t);
            result.shader.bytecode.resize(byte_len);
            std::memcpy(result.shader.bytecode.data(), spirv.data(), byte_len);
        }
        else
        {
            spirv_cross::CompilerMSL msl(spirv);

            spirv_cross::CompilerMSL::Options msl_opts{};
            msl_opts.platform = spirv_cross::CompilerMSL::Options::macOS;
            msl_opts.set_msl_version(2, 4);
            msl.set_msl_options(msl_opts);

            spirv_cross::CompilerGLSL::Options common_opts = msl.get_common_options();
            common_opts.vertex.flip_vert_y = (stage == ShaderStage::Vertex) && options.flip_vert_y_msl;
            msl.set_common_options(common_opts);

            const spv::ExecutionModel exec_model =
                (stage == ShaderStage::Vertex) ? spv::ExecutionModelVertex : spv::ExecutionModelFragment;

            for (const auto& rs : result.shader.samplers)
            {
                spirv_cross::MSLResourceBinding rb{};
                rb.stage = exec_model;
                rb.desc_set = rs.set;
                rb.binding = rs.slot;
                rb.msl_texture = rs.slot;
                rb.msl_sampler = rs.slot;
                msl.add_msl_resource_binding(rb);
            }

            if (result.shader.has_uniform_buffer)
            {
                spirv_cross::MSLResourceBinding ubo_rb{};
                ubo_rb.stage = exec_model;
                ubo_rb.desc_set = result.shader.uniform_buffer.set;
                ubo_rb.binding = result.shader.uniform_buffer.binding;
                ubo_rb.msl_buffer = 0u;
                msl.add_msl_resource_binding(ubo_rb);
            }

            const std::string msl_src = msl.compile();
            result.shader.entry_point = "main0";
            result.shader.bytecode.assign(msl_src.begin(), msl_src.end());
        }
    }
    catch (const std::exception& ex)
    {
        result.error = std::string("SPIRV-Cross error in '") + norm_name + "': " + ex.what();
        return result;
    }

    if (use_disk_cache)
    {
        if (cache_file_path.empty())
            cache_file_path = options.cache_dir / (cache_key + ".xsgc");
        std::string cache_err;
        if (!WriteCacheFile(cache_file_path, result.shader, &cache_err))
        {
            result.error = cache_err;
            return result;
        }
    }

    const auto compile_end = std::chrono::steady_clock::now();
    result.compile_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(compile_end - compile_start).count());
    result.cache_read_ns = 0;
    result.ok = true;
    return result;
}

bool ShaderCompiler::ValidateSpirvStageInterface(const std::vector<uint8_t>& vs_spirv,
                                                 const std::vector<uint8_t>& ps_spirv, std::string* error)
{
    if (vs_spirv.empty() || (vs_spirv.size() % sizeof(uint32_t)) != 0 || ps_spirv.empty() ||
        (ps_spirv.size() % sizeof(uint32_t)) != 0)
    {
        if (error)
            *error = "Invalid or empty SPIR-V bytecode for stage interface validation";
        return false;
    }

    try
    {
        std::vector<uint32_t> vs_words(vs_spirv.size() / sizeof(uint32_t));
        std::memcpy(vs_words.data(), vs_spirv.data(), vs_spirv.size());
        std::vector<uint32_t> ps_words(ps_spirv.size() / sizeof(uint32_t));
        std::memcpy(ps_words.data(), ps_spirv.data(), ps_spirv.size());

        spirv_cross::Compiler vs_refl(vs_words);
        spirv_cross::Compiler ps_refl(ps_words);

        struct IoDesc
        {
            std::string name;
            spirv_cross::SPIRType::BaseType basetype{};
            uint32_t vecsize{};
            uint32_t columns{};
        };

        std::unordered_map<uint32_t, IoDesc> vs_outputs;
        const auto vs_res = vs_refl.get_shader_resources();
        for (const auto& out_var : vs_res.stage_outputs)
        {
            if (vs_refl.has_decoration(out_var.id, spv::DecorationBuiltIn))
                continue;
            const uint32_t loc = vs_refl.get_decoration(out_var.id, spv::DecorationLocation);
            const auto& t = vs_refl.get_type(out_var.type_id);
            vs_outputs[loc] = IoDesc{resolve_resource_name(vs_refl, out_var), t.basetype, t.vecsize, t.columns};
        }

        const auto ps_res = ps_refl.get_shader_resources();
        for (const auto& in_var : ps_res.stage_inputs)
        {
            if (ps_refl.has_decoration(in_var.id, spv::DecorationBuiltIn))
                continue;
            const uint32_t loc = ps_refl.get_decoration(in_var.id, spv::DecorationLocation);
            const auto& t = ps_refl.get_type(in_var.type_id);
            const std::string in_name = resolve_resource_name(ps_refl, in_var);
            const auto it = vs_outputs.find(loc);
            if (it == vs_outputs.end())
            {
                if (error)
                    *error = "PS input '" + in_name + "' at location " + std::to_string(loc) + " is not written by VS";
                return false;
            }
            if (it->second.basetype != t.basetype || it->second.vecsize != t.vecsize || it->second.columns != t.columns)
            {
                if (error)
                {
                    *error = "Stage interface mismatch at location " + std::to_string(loc) + ": VS '" +
                             it->second.name + "' (vec" + std::to_string(it->second.vecsize) + "x" +
                             std::to_string(it->second.columns) + ") != PS '" + in_name + "' (vec" +
                             std::to_string(t.vecsize) + "x" + std::to_string(t.columns) + ")";
                }
                return false;
            }
        }
        return true;
    }
    catch (const std::exception& ex)
    {
        if (error)
            *error = std::string("SPIRV-Cross interface validation error: ") + ex.what();
        return false;
    }
}
} // namespace xray::render::shader_compiler
