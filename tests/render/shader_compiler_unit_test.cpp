// CTest `shader_compiler_unit_test` (M5.A-2 #98):
// Verifies `xrShaderCompiler`: variants.ltx parsing (`MACRO=VAL`, `!UNDEF`, stage keys),
// `#version 450` compilation to SPIR-V 1.3 and MSL 2.4 (`main0`, `flip_vert_y`),
// dense sampler renumbering `0..K-1`, `std140` UBO reflection and `> 32768` byte rejection,
// `.xsgc` cache read/write round-trip, and cache invalidation on source/include/variant edits.

#include "common/xr_test.hpp"

#include "render/shader_compiler/ShaderCompiler.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <string_view>
#include <unordered_map>
#include <vector>

using namespace xray::render::shader_compiler;

namespace
{
struct SpirvBindingPair
{
    uint32_t set{};
    uint32_t binding{};
    bool has_set{};
    bool has_binding{};
};

std::vector<SpirvBindingPair> inspect_spirv_bindings(const std::vector<uint8_t>& bytecode)
{
    std::vector<SpirvBindingPair> result;
    if (bytecode.size() < 20 || (bytecode.size() % 4) != 0)
        return result;

    std::vector<uint32_t> words(bytecode.size() / 4);
    std::memcpy(words.data(), bytecode.data(), bytecode.size());
    if (words[0] != 0x07230203u)
        return result;

    std::unordered_map<uint32_t, SpirvBindingPair> by_id;
    size_t idx = 5;
    while (idx < words.size())
    {
        const uint32_t wc = words[idx] >> 16;
        const uint16_t op = static_cast<uint16_t>(words[idx] & 0xFFFFu);
        if (wc == 0 || idx + wc > words.size())
            break;
        if (op == 71u && wc >= 4) // OpDecorate
        {
            const uint32_t target = words[idx + 1];
            const uint32_t decor = words[idx + 2];
            if (decor == 34u)
            {
                by_id[target].set = words[idx + 3];
                by_id[target].has_set = true;
            }
            else if (decor == 33u)
            {
                by_id[target].binding = words[idx + 3];
                by_id[target].has_binding = true;
            }
        }
        idx += wc;
    }

    for (const auto& [id, pair] : by_id)
    {
        (void)id;
        if (pair.has_set && pair.has_binding)
            result.push_back(pair);
    }
    return result;
}

void write_text_file(const std::filesystem::path& path, std::string_view text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

void test_variants_ltx_parsing()
{
    VariantTable table;
    std::string err;

    const char* valid_ltx = R"(
; Sample variants table
[other_section]
ignored = foo.ps

[variants]
stub_default.vs = stub_default.vs
stub_default.ps = stub_default.ps | QUALITY=2, !MSAA_OPTIMIZATION
accum_spot_fullsize.ps = accum_base.ps | USE_SHADOW, USE_LMAP=1
accum_spot_nomsaa.ps = accum_spot_fullsize.ps | !MSAA_OPTIMIZATION
accum_volumetric_sun_normal.ps = shared\accum_volumetric_sun.ps | !USE_MINMAX_SM
)";

    CHECK(table.LoadFromMemory(valid_ltx, &err));
    CHECK(err.empty());
    CHECK_EQ(table.Size(), 5u);

    const auto vs = table.Resolve("stub_default", ShaderStage::Vertex);
    CHECK(vs.has_value());
    if (vs)
    {
        CHECK_STR(vs->canonical_file, "stub_default.vs");
        CHECK_EQ(vs->defines.size(), 0u);
    }

    const auto ps = table.Resolve("stub_default", ShaderStage::Pixel);
    CHECK(ps.has_value());
    if (ps)
    {
        CHECK_STR(ps->canonical_file, "stub_default.ps");
        CHECK_EQ(ps->defines.size(), 2u);
        if (ps->defines.size() == 2)
        {
            CHECK_STR(ps->defines[0].name, "QUALITY");
            CHECK_STR(ps->defines[0].value, "2");
            CHECK(!ps->defines[0].undef);
            CHECK_STR(ps->defines[1].name, "MSAA_OPTIMIZATION");
            CHECK(ps->defines[1].undef);
        }
    }

    const auto chained = table.Resolve("accum_spot_nomsaa.ps", ShaderStage::Pixel);
    CHECK(chained.has_value());
    if (chained)
    {
        CHECK_STR(chained->canonical_file, "accum_base.ps");
        CHECK_EQ(chained->defines.size(), 3u);
        if (chained->defines.size() == 3)
        {
            CHECK_STR(chained->defines[0].name, "USE_SHADOW");
            CHECK_STR(chained->defines[0].value, "1");
            CHECK_STR(chained->defines[1].name, "USE_LMAP");
            CHECK_STR(chained->defines[2].name, "MSAA_OPTIMIZATION");
            CHECK(chained->defines[2].undef);
        }
    }

    const auto vol = table.Resolve("accum_volumetric_sun_normal", ShaderStage::Pixel);
    CHECK(vol.has_value());
    if (vol)
    {
        CHECK_STR(vol->canonical_file, "shared/accum_volumetric_sun.ps");
        CHECK_EQ(vol->defines.size(), 1u);
        CHECK(vol->defines[0].undef);
    }

    CHECK(!table.Contains("missing_shader", ShaderStage::Pixel));

    // Cycle detection
    VariantTable cyclic;
    CHECK(cyclic.LoadFromMemory("[variants]\na.ps = b.ps | A=1\nb.ps = a.ps | B=1\n", &err));
    CHECK(!cyclic.Resolve("a.ps", ShaderStage::Pixel).has_value());

    // Malformed lines / duplicate keys rejected
    VariantTable bad;
    CHECK(!bad.LoadFromMemory("[variants]\ndup.ps = a.ps\ndup.ps = b.ps\n", &err));
    CHECK(!err.empty());
    CHECK(!bad.LoadFromMemory("[variants]\nbad_undef.ps = a.ps | !123INVALID\n", &err));
    CHECK(!err.empty());
}

void test_compile_spirv_and_dense_samplers()
{
    ShaderCompiler compiler;
    CompileOptions opts;
    opts.target = TargetFormat::SPIRV;
    opts.global_defines = {
        MacroDefine{"DISABLE_DETAIL", "1", false},
    };

    const std::unordered_map<std::string, std::string> virtual_files{
        {"common/globals.h", R"(
layout(std140, set = 3, binding = 0) uniform XRayGlobalsPS
{
    vec4 color_tint;
    mat4 m_view;
    vec4 weights[2];
};
)"},
    };
    opts.custom_resolver = [&](std::string_view rel, std::string& out_src, std::string& out_name)
    {
        const auto it = virtual_files.find(std::string(rel));
        if (it == virtual_files.end())
            return false;
        out_src = it->second;
        out_name = std::string(rel);
        return true;
    };

    // Variant defines USE_TINT and !DISABLE_DETAIL
    opts.global_defines.push_back(MacroDefine{"USE_TINT", "1", false});
    opts.global_defines.push_back(MacroDefine{"DISABLE_DETAIL", "", true});

    const char* ps_src = R"(#version 450
#include "common/globals.h"

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_shadow_uv;
layout(location = 0) out vec4 SV_Target0;

layout(set = 2, binding = 7) uniform sampler2D s_albedo;
layout(set = 2, binding = 4) uniform sampler2D s_unused;
layout(set = 2, binding = 2) uniform sampler2DShadow s_shadow;

void main()
{
#ifdef DISABLE_DETAIL
    SV_Target0 = vec4(1.0, 0.0, 0.0, 1.0);
#else
    vec4 base = texture(s_albedo, v_uv);
    float sh = texture(s_shadow, v_shadow_uv);
#ifdef USE_TINT
    base *= color_tint;
#endif
    base *= (m_view[0][0] + weights[1].x);
    SV_Target0 = vec4(base.rgb * sh, base.a);
#endif
}
)";

    const CompileResult res = compiler.CompileSource("test_ps.ps", ps_src, ShaderStage::Pixel, opts);
    CHECK(res.ok);
    if (!res.ok)
        std::cerr << "SPIRV compile error: " << res.error << "\n";
    CHECK(res.shader.format == TargetFormat::SPIRV);
    CHECK(res.shader.stage == ShaderStage::Pixel);
    CHECK_STR(res.shader.entry_point, "main");
    CHECK(res.shader.bytecode.size() >= 20);
    CHECK_EQ(res.resolved_includes.size(), 1u);

    uint32_t magic = 0;
    if (res.shader.bytecode.size() >= 4)
        std::memcpy(&magic, res.shader.bytecode.data(), 4);
    CHECK_EQ(magic, 0x07230203u);

    // Active samplers: s_shadow (orig binding 2) -> slot 0; s_albedo (orig binding 7) -> slot 1.
    // s_unused is inactive and excluded from reflected active samplers.
    CHECK_EQ(res.shader.samplers.size(), 2u);
    if (res.shader.samplers.size() == 2)
    {
        CHECK_STR(res.shader.samplers[0].name, "s_shadow");
        CHECK_EQ(res.shader.samplers[0].slot, 0u);
        CHECK_EQ(res.shader.samplers[0].set, 2u);
        CHECK(res.shader.samplers[0].is_shadow_compare);
        CHECK(res.shader.samplers[0].texture_type == ReflectedTextureType::Texture2D);

        CHECK_STR(res.shader.samplers[1].name, "s_albedo");
        CHECK_EQ(res.shader.samplers[1].slot, 1u);
        CHECK_EQ(res.shader.samplers[1].set, 2u);
        CHECK(!res.shader.samplers[1].is_shadow_compare);
        CHECK(res.shader.samplers[1].texture_type == ReflectedTextureType::Texture2D);
    }

    // Verify the patched SPIR-V binary itself carries set=2, binding=0 & 1 and UBO set=3, binding=0.
    const auto bindings = inspect_spirv_bindings(res.shader.bytecode);
    bool saw_s0 = false;
    bool saw_s1 = false;
    bool saw_ubo = false;
    for (const auto& b : bindings)
    {
        if (b.set == 2 && b.binding == 0)
            saw_s0 = true;
        if (b.set == 2 && b.binding == 1)
            saw_s1 = true;
        if (b.set == 3 && b.binding == 0)
            saw_ubo = true;
    }
    CHECK(saw_s0);
    CHECK(saw_s1);
    CHECK(saw_ubo);

    // std140 UBO reflection
    CHECK(res.shader.has_uniform_buffer);
    CHECK_STR(res.shader.uniform_buffer.name, "XRayGlobalsPS");
    CHECK_EQ(res.shader.uniform_buffer.set, 3u);
    CHECK_EQ(res.shader.uniform_buffer.binding, 0u);
    CHECK_EQ(res.shader.uniform_buffer.byte_size, 112u);
    CHECK_EQ(res.shader.uniform_buffer.constants.size(), 3u);
    if (res.shader.uniform_buffer.constants.size() == 3)
    {
        const auto& c0 = res.shader.uniform_buffer.constants[0];
        CHECK_STR(c0.name, "color_tint");
        CHECK_EQ(c0.offset, 0u);
        CHECK_EQ(c0.size, 16u);

        const auto& c1 = res.shader.uniform_buffer.constants[1];
        CHECK_STR(c1.name, "m_view");
        CHECK_EQ(c1.offset, 16u);
        CHECK_EQ(c1.matrix_columns, 4u);
        CHECK_EQ(c1.matrix_rows, 4u);
        CHECK_EQ(c1.matrix_stride, 16u);

        const auto& c2 = res.shader.uniform_buffer.constants[2];
        CHECK_STR(c2.name, "weights");
        CHECK_EQ(c2.offset, 80u);
        CHECK_EQ(c2.array_elements, 2u);
        CHECK_EQ(c2.array_stride, 16u);
    }
}

void test_compile_msl_24_and_flip_vert_y()
{
    ShaderCompiler compiler;
    CompileOptions opts;
    opts.target = TargetFormat::MSL;
    opts.flip_vert_y_msl = true;

    const char* vs_src = R"(#version 450
layout(std140, set = 1, binding = 0) uniform XRayGlobalsVS
{
    mat4 m_mvp;
};
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 0) out vec2 v_uv;

layout(set = 0, binding = 3) uniform sampler2D s_disp;

void main()
{
    float d = textureLod(s_disp, a_uv, 0.0).r;
    gl_Position = m_mvp * vec4(a_pos + vec3(0.0, d, 0.0), 1.0);
    v_uv = a_uv;
}
)";

    const CompileResult vs_res = compiler.CompileSource("test_vs.vs", vs_src, ShaderStage::Vertex, opts);
    CHECK(vs_res.ok);
    if (!vs_res.ok)
        std::cerr << "MSL VS compile error: " << vs_res.error << "\n";
    CHECK(vs_res.shader.format == TargetFormat::MSL);
    CHECK_STR(vs_res.shader.entry_point, "main0");
    CHECK_EQ(vs_res.shader.samplers.size(), 1u);
    if (!vs_res.shader.samplers.empty())
    {
        CHECK_EQ(vs_res.shader.samplers[0].slot, 0u);
        CHECK_EQ(vs_res.shader.samplers[0].set, 0u);
    }

    const std::string vs_msl(vs_res.shader.bytecode.begin(), vs_res.shader.bytecode.end());
    CHECK(vs_msl.find("main0(") != std::string::npos);
    CHECK(vs_msl.find("[[buffer(0)]]") != std::string::npos);
    CHECK(vs_msl.find("[[attribute(0)]]") != std::string::npos);
    CHECK(vs_msl.find("[[texture(0)]]") != std::string::npos);
    CHECK(vs_msl.find("[[sampler(0)]]") != std::string::npos);
    CHECK(vs_msl.find("-(out.gl_Position.y)") != std::string::npos);

    const char* ps_src = R"(#version 450
layout(std140, set = 3, binding = 0) uniform XRayGlobalsPS
{
    vec4 tint;
};
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 SV_Target0;
layout(set = 2, binding = 5) uniform sampler2D s_base;
layout(set = 2, binding = 1) uniform sampler2DShadow s_cmp;

void main()
{
    float s = texture(s_cmp, vec3(v_uv, 0.5));
    SV_Target0 = texture(s_base, v_uv) * tint * s;
}
)";

    const CompileResult ps_res = compiler.CompileSource("test_ps.ps", ps_src, ShaderStage::Pixel, opts);
    CHECK(ps_res.ok);
    CHECK_STR(ps_res.shader.entry_point, "main0");
    const std::string ps_msl(ps_res.shader.bytecode.begin(), ps_res.shader.bytecode.end());
    CHECK(ps_msl.find("main0(") != std::string::npos);
    CHECK(ps_msl.find("[[buffer(0)]]") != std::string::npos);
    CHECK(ps_msl.find("[[texture(0)]]") != std::string::npos);
    CHECK(ps_msl.find("[[sampler(0)]]") != std::string::npos);
    CHECK(ps_msl.find("[[texture(1)]]") != std::string::npos);
    CHECK(ps_msl.find("[[sampler(1)]]") != std::string::npos);
    CHECK(ps_msl.find("depth2d") != std::string::npos);
}

void test_ubo_exceeds_32768_rejected()
{
    ShaderCompiler compiler;
    CompileOptions opts;
    opts.target = TargetFormat::SPIRV;

    const char* oversized_vs = R"(#version 450
layout(std140, set = 1, binding = 0) uniform XRayGlobalsVS
{
    vec4 big[2049];
};
layout(location = 0) in vec3 a_pos;
void main()
{
    gl_Position = vec4(a_pos, 1.0) + big[0];
}
)";
    const CompileResult bad_res = compiler.CompileSource("oversized.vs", oversized_vs, ShaderStage::Vertex, opts);
    CHECK(!bad_res.ok);
    CHECK(bad_res.error.find("32768") != std::string::npos);

    const char* exact_limit_vs = R"(#version 450
layout(std140, set = 1, binding = 0) uniform XRayGlobalsVS
{
    vec4 ok_buf[2048];
};
layout(location = 0) in vec3 a_pos;
void main()
{
    gl_Position = vec4(a_pos, 1.0) + ok_buf[0];
}
)";
    const CompileResult ok_res = compiler.CompileSource("limit_ok.vs", exact_limit_vs, ShaderStage::Vertex, opts);
    CHECK(ok_res.ok);
    CHECK_EQ(ok_res.shader.uniform_buffer.byte_size, 32768u);
}

void test_xsgc_disk_cache_hit_and_invalidation()
{
    std::error_code ec;
    const std::filesystem::path tmp_root = std::filesystem::temp_directory_path(ec) / "xray_shader_compiler_test_tmp";
    std::filesystem::remove_all(tmp_root, ec);

    const std::filesystem::path shader_dir = tmp_root / "shaders";
    const std::filesystem::path cache_dir = tmp_root / "cache";

    write_text_file(shader_dir / "inc/helper.h", R"(
vec4 apply_scale(vec4 c, float s)
{
    return c * s;
}
)");

    write_text_file(shader_dir / "base.ps", R"(#version 450
#include "inc/helper.h"
layout(std140, set = 3, binding = 0) uniform XRayGlobalsPS
{
    vec4 tint;
};
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 SV_Target0;
layout(set = 2, binding = 0) uniform sampler2D s_tex;
void main()
{
    SV_Target0 = apply_scale(texture(s_tex, v_uv) * tint, SCALE);
}
)");

    VariantTable vt;
    std::string vt_err;
    CHECK(vt.LoadFromMemory("[variants]\ntinted.ps = base.ps | SCALE=2.0\n", &vt_err));

    ShaderCompiler compiler;
    CompileOptions opts;
    opts.target = TargetFormat::SPIRV;
    opts.shader_root = shader_dir;
    opts.cache_dir = cache_dir;
    opts.enable_disk_cache = true;
    opts.enable_hot_reload = true;

    // 1. Cold compile -> cache miss, writes .xsgc
    const CompileResult r1 = compiler.CompileFile("tinted", ShaderStage::Pixel, &vt, opts);
    CHECK(r1.ok);
    CHECK(!r1.shader.from_cache);
    CHECK(!r1.shader.cache_key.empty());

    const std::filesystem::path expected_xsgc = cache_dir / (r1.shader.cache_key + ".xsgc");
    CHECK(std::filesystem::is_regular_file(expected_xsgc, ec));

    // Direct .xsgc ReadCacheFile / WriteCacheFile round-trip + corrupt rejection
    CompiledShader roundtrip;
    std::string cache_err;
    CHECK(ShaderCompiler::ReadCacheFile(expected_xsgc, roundtrip, &cache_err));
    CHECK_STR(roundtrip.entry_point, r1.shader.entry_point);
    CHECK(roundtrip.bytecode == r1.shader.bytecode);
    CHECK_EQ(roundtrip.samplers.size(), r1.shader.samplers.size());
    CHECK_EQ(roundtrip.uniform_buffer.byte_size, r1.shader.uniform_buffer.byte_size);

    const std::filesystem::path corrupt_path = cache_dir / "corrupt.xsgc";
    write_text_file(corrupt_path, std::string_view("XSGC\x01\x00\x00", 7));
    CompiledShader corrupt_out;
    CHECK(!ShaderCompiler::ReadCacheFile(corrupt_path, corrupt_out, &cache_err));

    // 2. Warm compile -> cache hit
    const CompileResult r2 = compiler.CompileFile("tinted", ShaderStage::Pixel, &vt, opts);
    CHECK(r2.ok);
    CHECK(r2.shader.from_cache);
    CHECK_STR(r2.shader.cache_key, r1.shader.cache_key);
    CHECK(r2.shader.bytecode == r1.shader.bytecode);

    // 3. Edit included header -> invalidates cache
    write_text_file(shader_dir / "inc/helper.h", R"(
vec4 apply_scale(vec4 c, float s)
{
    return vec4(c.rgb * (s * 0.5), c.a);
}
)");
    const CompileResult r3 = compiler.CompileFile("tinted", ShaderStage::Pixel, &vt, opts);
    CHECK(r3.ok);
    CHECK(!r3.shader.from_cache);
    CHECK(r3.shader.cache_key != r1.shader.cache_key);

    // 4. Edit canonical shader source -> invalidates cache
    write_text_file(shader_dir / "base.ps", R"(#version 450
#include "inc/helper.h"
layout(std140, set = 3, binding = 0) uniform XRayGlobalsPS
{
    vec4 tint;
};
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 SV_Target0;
layout(set = 2, binding = 0) uniform sampler2D s_tex;
void main()
{
    SV_Target0 = apply_scale(texture(s_tex, v_uv) + tint, SCALE);
}
)");
    const CompileResult r4 = compiler.CompileFile("tinted", ShaderStage::Pixel, &vt, opts);
    CHECK(r4.ok);
    CHECK(!r4.shader.from_cache);
    CHECK(r4.shader.cache_key != r3.shader.cache_key);

    // 5. Edit variants.ltx macro -> invalidates cache
    CHECK(vt.LoadFromMemory("[variants]\ntinted.ps = base.ps | SCALE=4.0\n", &vt_err));
    const CompileResult r5 = compiler.CompileFile("tinted", ShaderStage::Pixel, &vt, opts);
    CHECK(r5.ok);
    CHECK(!r5.shader.from_cache);
    CHECK(r5.shader.cache_key != r4.shader.cache_key);

    // 6. Disk cache read still hits when enable_hot_reload == false
    CompileOptions no_reload_opts = opts;
    no_reload_opts.enable_hot_reload = false;
    const CompileResult r6 = compiler.CompileFile("tinted", ShaderStage::Pixel, &vt, no_reload_opts);
    CHECK(r6.ok);
    CHECK(r6.shader.from_cache);
    CHECK_STR(r6.shader.cache_key, r5.shader.cache_key);
    CHECK(r6.shader.bytecode == r5.shader.bytecode);

    std::filesystem::remove_all(tmp_root, ec);
}

void test_glslang_lifetime_and_concurrency()
{
    static constexpr const char* kMinimalVs = R"(#version 450
layout(location = 0) in vec3 a_pos;
void main() { gl_Position = vec4(a_pos, 1.0); }
)";

    CompileOptions opts;
    opts.target = TargetFormat::SPIRV;
    opts.enable_disk_cache = false;

    {
        auto c1 = std::make_unique<ShaderCompiler>();
        auto c2 = std::make_unique<ShaderCompiler>();
        c1.reset();
        CHECK(c2->CompileSource("c2.vs", kMinimalVs, ShaderStage::Vertex, opts).ok);
        c2.reset();
        auto c3 = std::make_unique<ShaderCompiler>();
        CHECK(c3->CompileSource("c3.vs", kMinimalVs, ShaderStage::Vertex, opts).ok);
    }

    std::vector<std::thread> threads;
    bool ok_flags[4]{};
    for (int i = 0; i < 4; ++i)
    {
        threads.emplace_back(
            [&ok_flags, &opts, i]()
            {
                ShaderCompiler local;
                ok_flags[i] = local.CompileSource("threaded.vs", kMinimalVs, ShaderStage::Vertex, opts).ok;
            });
    }
    for (auto& t : threads)
        t.join();
    for (bool ok : ok_flags)
        CHECK(ok);
}

void test_default_extension_and_posix_variant_path()
{
    const VariantTable empty_variants;
    CompileOptions opts;
    opts.target = TargetFormat::SPIRV;
    opts.enable_disk_cache = false;

    std::vector<std::string> requested;
    opts.custom_resolver = [&requested](std::string_view rel_path, std::string& out_text,
                                        std::string& out_resolved) -> bool
    {
        requested.emplace_back(rel_path);
        if (rel_path == "stub_default.ps")
        {
            out_resolved = "stub_default.ps";
            out_text = R"(#version 450
layout(location = 0) out vec4 SV_Target0;
void main() { SV_Target0 = vec4(1.0); }
)";
            return true;
        }
        if (rel_path == "sub/custom_stub.vs")
        {
            out_resolved = "sub/custom_stub.vs";
            out_text = R"(#version 450
layout(location = 0) in vec3 a_pos;
void main() { gl_Position = vec4(a_pos, 1.0); }
)";
            return true;
        }
        return false;
    };

    const ShaderCompiler compiler;
    const CompileResult ps_res = compiler.CompileFile("stub_default", ShaderStage::Pixel, &empty_variants, opts);
    CHECK(ps_res.ok);
    CHECK(!requested.empty() && requested.back() == "stub_default.ps");

    const CompileResult vs_res = compiler.CompileFile("sub/custom_stub", ShaderStage::Vertex, &empty_variants, opts);
    CHECK(vs_res.ok);
    CHECK(requested.size() >= 2 && requested.back() == "sub/custom_stub.vs");

    VariantTable mem_vt;
    std::string err;
    CHECK(mem_vt.LoadFromMemory("[variants]\nstub_default.ps = stub_default.ps\n", &err));
    CHECK(mem_vt.Resolve("stub_default", ShaderStage::Pixel).has_value());

#if !defined(_WIN32)
    std::error_code ec;
    const std::filesystem::path tmp_dir = std::filesystem::temp_directory_path(ec) / "xr_variant_posix_backslash_test";
    std::filesystem::remove_all(tmp_dir, ec);
    const std::filesystem::path vt_path = tmp_dir / "variants.ltx";
    write_text_file(vt_path, "[variants]\nstub_default.vs = stub_default.vs\n");

    std::string backslash_path = vt_path.string();
    std::replace(backslash_path.begin(), backslash_path.end(), '/', '\\');

    VariantTable file_vt;
    CHECK(file_vt.LoadFromFile(std::filesystem::path(backslash_path), &err));
    CHECK(file_vt.Resolve("stub_default", ShaderStage::Vertex).has_value());
    std::filesystem::remove_all(tmp_dir, ec);
#endif
}

bool spirv_contains_opcode(const std::vector<uint8_t>& bytecode, uint16_t target_op)
{
    if (bytecode.size() < 20 || (bytecode.size() % 4) != 0)
        return false;
    std::vector<uint32_t> words(bytecode.size() / 4);
    std::memcpy(words.data(), bytecode.data(), bytecode.size());
    if (words[0] != 0x07230203u)
        return false;
    size_t idx = 5;
    while (idx < words.size())
    {
        const uint32_t wc = words[idx] >> 16;
        const uint16_t op = static_cast<uint16_t>(words[idx] & 0xFFFFu);
        if (wc == 0 || idx + wc > words.size())
            break;
        if (op == target_op)
            return true;
        idx += wc;
    }
    return false;
}

void test_compile_spirv_invert_y_and_cache_invalidation()
{
    static constexpr const char* kSimpleVs = R"(#version 450
layout(location = 0) in vec3 a_pos;
void main()
{
    gl_Position = vec4(a_pos, 1.0);
}
)";
    static constexpr const char* kSimplePs = R"(#version 450
layout(location = 0) out vec4 SV_Target0;
void main()
{
    SV_Target0 = vec4(1.0, 0.0, 0.0, 1.0);
}
)";

    std::error_code ec;
    const std::filesystem::path tmp_root =
        std::filesystem::temp_directory_path(ec) / "xray_shader_spirv_invert_y_test_tmp";
    std::filesystem::remove_all(tmp_root, ec);

    ShaderCompiler compiler;
    CompileOptions spirv_true;
    spirv_true.target = TargetFormat::SPIRV;
    spirv_true.cache_dir = tmp_root / "cache";
    spirv_true.enable_disk_cache = true;
    spirv_true.flip_vert_y_spirv = true;

    CompileOptions spirv_false = spirv_true;
    spirv_false.flip_vert_y_spirv = false;

    const CompileResult r_true = compiler.CompileSource("invert_y_test.vs", kSimpleVs, ShaderStage::Vertex, spirv_true);
    CHECK(r_true.ok);
    CHECK(!r_true.shader.from_cache);

    const CompileResult r_false =
        compiler.CompileSource("invert_y_test.vs", kSimpleVs, ShaderStage::Vertex, spirv_false);
    CHECK(r_false.ok);
    CHECK(!r_false.shader.from_cache);

    // SPIR-V vertex shader with flip_vert_y_spirv=true must differ from false and emit OpFNegate (127).
    CHECK(r_true.shader.cache_key != r_false.shader.cache_key);
    CHECK(r_true.shader.bytecode != r_false.shader.bytecode);
    CHECK(spirv_contains_opcode(r_true.shader.bytecode, 127u));
    CHECK(!spirv_contains_opcode(r_false.shader.bytecode, 127u));

    // Warm cache hit preserves flipped bytecode; toggling flip_vert_y_msl must NOT affect SPIR-V key.
    CompileOptions spirv_true_no_msl_flip = spirv_true;
    spirv_true_no_msl_flip.flip_vert_y_msl = false;
    const CompileResult r_true_hit =
        compiler.CompileSource("invert_y_test.vs", kSimpleVs, ShaderStage::Vertex, spirv_true_no_msl_flip);
    CHECK(r_true_hit.ok);
    CHECK(r_true_hit.shader.from_cache);
    CHECK_STR(r_true_hit.shader.cache_key, r_true.shader.cache_key);
    CHECK(r_true_hit.shader.bytecode == r_true.shader.bytecode);

    // Pixel stage must NEVER invert Y or depend on flip_vert_y_spirv.
    const CompileResult ps_true = compiler.CompileSource("invert_y_test.ps", kSimplePs, ShaderStage::Pixel, spirv_true);
    const CompileResult ps_false =
        compiler.CompileSource("invert_y_test.ps", kSimplePs, ShaderStage::Pixel, spirv_false);
    CHECK(ps_true.ok);
    CHECK(ps_false.ok);
    CHECK_STR(ps_true.shader.cache_key, ps_false.shader.cache_key);
    CHECK(ps_true.shader.bytecode == ps_false.shader.bytecode);

    // MSL with both flip_vert_y_msl=true and flip_vert_y_spirv=true must flip exactly once (no double negation).
    CompileOptions msl_opts;
    msl_opts.target = TargetFormat::MSL;
    msl_opts.enable_disk_cache = false;
    msl_opts.flip_vert_y_msl = true;
    msl_opts.flip_vert_y_spirv = true;
    const CompileResult msl_res = compiler.CompileSource("invert_y_test.vs", kSimpleVs, ShaderStage::Vertex, msl_opts);
    CHECK(msl_res.ok);
    const std::string msl_src(msl_res.shader.bytecode.begin(), msl_res.shader.bytecode.end());
    size_t flip_count = 0;
    size_t pos = 0;
    const std::string needle = "-(out.gl_Position.y)";
    while ((pos = msl_src.find(needle, pos)) != std::string::npos)
    {
        ++flip_count;
        pos += needle.size();
    }
    CHECK_EQ(flip_count, size_t{1});

    std::filesystem::remove_all(tmp_root, ec);
}
} // namespace

int main()
{
    test_variants_ltx_parsing();
    test_compile_spirv_and_dense_samplers();
    test_compile_msl_24_and_flip_vert_y();
    test_ubo_exceeds_32768_rejected();
    test_xsgc_disk_cache_hit_and_invalidation();
    test_glslang_lifetime_and_concurrency();
    test_default_extension_and_posix_variant_path();
    test_compile_spirv_invert_y_and_cache_invalidation();
    return xr_test::finish("shader_compiler_unit_test");
}
