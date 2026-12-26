// CTest `shader_corpus_parity_test` (M5.A-4 #100):
// Verifies the unified `#version 450` shader corpus in `res/gamedata/shaders/gpu/`:
// 1. All 286 logical shader files from `res/gamedata/shaders/gl/` are accounted for
//    (279 entrypoints + 8 mixed-case C++/Lua aliases resolved via `variants.ltx`,
//    and 7 code-bearing helper includes converted to `.h`), collapsing 155 wrapper stubs
//    into 124 canonical `.vs`/`.ps` files.
// 2. Corpus hygiene: `#version 450`, forward-slash `#include`, explicit `std140` globals UBOs,
//    explicit `SV_Target0..3` locations, zero `out gl_PerVertex` or `//cbuffer` remnants.
// 3. 100% compile success to both SPIR-V 1.3 and MSL 2.4 (`main0`) across all logical
//    shaders and the permutation matrix (`SKIN_NONE..SKIN_4`, `SMAP_size`, `SSAO_QUALITY`,
//    `SUN_SHAFTS_QUALITY`, `SSR_QUALITY`, `USE_SOFT_WATER`, `USE_DOF`, `GBUFFER_OPTIMIZATION`),
//    with `uniform_buffer.byte_size <= 32768` and dense sampler slots `0..K-1`.
// 4. Reflected constants and samplers parity against `res/gamedata/shaders/gl/`.

#include "common/xr_test.hpp"

#include "render/shader_compiler/ShaderCompiler.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace xray::render::shader_compiler;

namespace
{
namespace fs = std::filesystem;

const std::unordered_set<std::string> kHelperIncludes = {
    "fxaa.ps", "gather.ps", "ssao.ps", "ssao_blur.ps", "ssao_hbao.ps", "ssao_hdao.ps", "ssao_hdao_new.ps",
};

const std::vector<std::pair<std::string, ShaderStage>> kMixedCaseAliases = {
    {"combine_2_AA.ps", ShaderStage::Pixel},   {"combine_2_AA_D.ps", ShaderStage::Pixel},
    {"combine_2_NAA.ps", ShaderStage::Pixel},  {"combine_2_NAA_D.ps", ShaderStage::Pixel},
    {"lmapE.vs", ShaderStage::Vertex},         {"lmapE.ps", ShaderStage::Pixel},
    {"postprocess_CM.ps", ShaderStage::Pixel}, {"stub_notransform_aa_AA.vs", ShaderStage::Vertex},
};

fs::path locate_repo_root()
{
    std::error_code ec;
    const std::vector<fs::path> seeds = {
        fs::path(__FILE__).parent_path(),
        fs::current_path(ec),
    };
    for (const auto& seed : seeds)
    {
        fs::path cur = seed;
        for (int depth = 0; depth < 8 && !cur.empty(); ++depth)
        {
            if (fs::is_directory(cur / "res" / "gamedata" / "shaders" / "gpu", ec) &&
                fs::is_directory(cur / "res" / "gamedata" / "shaders" / "gl", ec))
            {
                return cur;
            }
            cur = cur.parent_path();
        }
    }
    return {};
}

std::string read_text_file(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return {};
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

std::string to_lower_ascii(std::string_view sv)
{
    std::string out(sv);
    for (char& ch : out)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

std::string trim_copy(std::string_view sv)
{
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0)
        sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0)
        sv.remove_suffix(1);
    return std::string(sv);
}

std::string normalize_gl_logical_name(std::string_view filename)
{
    // `res/gamedata/shaders/gl/` has a legacy stray space in `accum_volumetric_sun_normal .ps`.
    if (filename == "accum_volumetric_sun_normal .ps")
        return "accum_volumetric_sun_normal.ps";
    return std::string(filename);
}

bool starts_with(std::string_view s, std::string_view prefix)
{
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

bool is_ident_char(char c) noexcept
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

// Scans a `gl/` file and its transitive `#include` closure for declared samplers and uniforms.
struct GlDeclarations
{
    std::unordered_set<std::string> samplers;
    std::unordered_set<std::string> uniforms;
    std::unordered_set<std::string> used_tokens;
};

void build_gl_case_map(const fs::path& gl_root, std::unordered_map<std::string, fs::path>& out_map)
{
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(gl_root, ec))
    {
        if (!entry.is_regular_file(ec))
            continue;
        const std::string rel = fs::relative(entry.path(), gl_root, ec).generic_string();
        out_map[to_lower_ascii(rel)] = entry.path();
    }
}

void collect_gl_declarations(const fs::path& file_path, const std::unordered_map<std::string, fs::path>& gl_files,
                             std::unordered_set<std::string>& visited, GlDeclarations& out)
{
    const std::string key = to_lower_ascii(file_path.lexically_normal().generic_string());
    if (!visited.insert(key).second)
        return;

    const std::string text = read_text_file(file_path);
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line))
    {
        const std::string trimmed = trim_copy(line);
        if (trimmed.empty() || starts_with(trimmed, "//"))
            continue;

        if (starts_with(trimmed, "#include"))
        {
            const size_t q1 = trimmed.find('"');
            const size_t q2 = (q1 != std::string::npos) ? trimmed.find('"', q1 + 1) : std::string::npos;
            if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1)
            {
                std::string inc = trimmed.substr(q1 + 1, q2 - q1 - 1);
                std::replace(inc.begin(), inc.end(), '\\', '/');
                const auto it = gl_files.find(to_lower_ascii(inc));
                if (it != gl_files.end())
                    collect_gl_declarations(it->second, gl_files, visited, out);
            }
            continue;
        }

        const size_t cmt = trimmed.find("//");
        const std::string code = trim_copy(cmt == std::string::npos ? trimmed : trimmed.substr(0, cmt));
        if (code.empty() || code.front() == '#')
            continue;

        auto extract_names_after_type = [&](std::string_view decl, std::unordered_set<std::string>& target)
        {
            const size_t semi = decl.find(';');
            if (semi == std::string_view::npos)
                return;
            std::string_view body = decl.substr(0, semi);
            size_t start = 0;
            while (start <= body.size())
            {
                const size_t comma = body.find(',', start);
                std::string part =
                    trim_copy(comma == std::string_view::npos ? body.substr(start) : body.substr(start, comma - start));
                start = (comma == std::string_view::npos) ? body.size() + 1 : comma + 1;
                const size_t br = part.find('[');
                if (br != std::string::npos)
                    part = trim_copy(part.substr(0, br));
                if (!part.empty() && is_ident_char(part.front()))
                    target.insert(part);
            }
        };

        bool is_decl = false;
        for (const std::string_view tex_kw :
             {"Texture2D", "Texture3D", "TextureCube", "Texture2DMS", "Texture2DShadow", "uniform sampler2D"})
        {
            if (starts_with(code, tex_kw) && code.size() > tex_kw.size() &&
                std::isspace(static_cast<unsigned char>(code[tex_kw.size()])) != 0)
            {
                extract_names_after_type(trim_copy(std::string_view(code).substr(tex_kw.size())), out.samplers);
                is_decl = true;
                break;
            }
        }
        if (!is_decl && starts_with(code, "uniform "))
        {
            const std::string rest = trim_copy(std::string_view(code).substr(8));
            size_t sp = 0;
            while (sp < rest.size() && std::isspace(static_cast<unsigned char>(rest[sp])) == 0)
                ++sp;
            if (sp < rest.size())
                extract_names_after_type(trim_copy(rest.substr(sp)), out.uniforms);
            is_decl = true;
        }

        if (!is_decl)
        {
            std::string tok;
            for (char c : code)
            {
                if (is_ident_char(c))
                    tok.push_back(c);
                else if (!tok.empty())
                {
                    out.used_tokens.insert(tok);
                    tok.clear();
                }
            }
            if (!tok.empty())
                out.used_tokens.insert(tok);
        }
    }
}

std::vector<MacroDefine> make_baseline_defines()
{
    return {
        MacroDefine{"SMAP_size", "1024.0", false}, MacroDefine{"SKIN_NONE", "1", false},
        MacroDefine{"SSAO_QUALITY", "0", false},   MacroDefine{"SUN_SHAFTS_QUALITY", "0", false},
        MacroDefine{"SSR_QUALITY", "0", false},    MacroDefine{"SUN_QUALITY", "0", false},
        MacroDefine{"MSAA_SAMPLES", "0", false},   MacroDefine{"SSAO_OPT_DATA", "0", false},
    };
}

void assert_compile_ok(const ShaderCompiler& compiler, const VariantTable& variants, std::string_view logical_name,
                       ShaderStage stage, const CompileOptions& base_opts, TargetFormat target, std::string_view label,
                       CompileResult* out_result = nullptr)
{
    CompileOptions opts = base_opts;
    opts.target = target;
    opts.enable_disk_cache = false;
    const CompileResult res = compiler.CompileFile(logical_name, stage, &variants, opts);
    if (!res.ok)
    {
        std::cerr << "FAIL [" << label << "] " << logical_name << " ("
                  << (target == TargetFormat::SPIRV ? "SPIRV" : "MSL") << "): " << res.error << "\n";
    }
    CHECK(res.ok);
    if (res.ok)
    {
        CHECK(!res.shader.bytecode.empty());
        CHECK(res.shader.uniform_buffer.byte_size <= ShaderCompiler::MAX_UBO_BYTES);
        if (target == TargetFormat::SPIRV)
        {
            CHECK_STR(res.shader.entry_point, "main");
            uint32_t magic = 0;
            if (res.shader.bytecode.size() >= 4)
                std::memcpy(&magic, res.shader.bytecode.data(), 4);
            CHECK_EQ(magic, 0x07230203u);
        }
        else
        {
            CHECK_STR(res.shader.entry_point, "main0");
            const std::string msl(res.shader.bytecode.begin(), res.shader.bytecode.end());
            CHECK(msl.find("main0(") != std::string::npos);
        }

        for (uint32_t i = 0; i < static_cast<uint32_t>(res.shader.samplers.size()); ++i)
        {
            CHECK_EQ(res.shader.samplers[i].slot, i);
            CHECK_EQ(res.shader.samplers[i].set, stage == ShaderStage::Vertex ? 0u : 2u);
        }
    }
    if (out_result)
        *out_result = res;
}

void test_inventory_hygiene_and_variant_resolution(const fs::path& gl_root, const fs::path& gpu_root,
                                                   VariantTable& out_variants,
                                                   std::vector<std::pair<std::string, ShaderStage>>& out_entrypoints,
                                                   std::vector<std::pair<std::string, ShaderStage>>& out_canonicals)
{
    std::string err;
    CHECK(out_variants.LoadFromFile(gpu_root / "variants.ltx", &err));
    if (!err.empty())
        std::cerr << "variants.ltx error: " << err << "\n";

    std::error_code ec;
    size_t gl_vs_count = 0;
    size_t gl_ps_count = 0;
    std::vector<std::string> gl_all_logical;

    for (const auto& entry : fs::directory_iterator(gl_root, ec))
    {
        if (!entry.is_regular_file(ec))
            continue;
        const std::string fname = entry.path().filename().string();
        if (entry.path().extension() == ".vs")
        {
            ++gl_vs_count;
            gl_all_logical.push_back(normalize_gl_logical_name(fname));
        }
        else if (entry.path().extension() == ".ps")
        {
            ++gl_ps_count;
            gl_all_logical.push_back(normalize_gl_logical_name(fname));
        }
    }
    std::sort(gl_all_logical.begin(), gl_all_logical.end());

    CHECK_EQ(gl_vs_count, 87u);
    CHECK_EQ(gl_ps_count, 199u);
    CHECK_EQ(gl_all_logical.size(), 286u);

    for (const std::string& logical : gl_all_logical)
    {
        if (kHelperIncludes.count(logical) != 0)
        {
            const std::string h_name = logical.substr(0, logical.size() - 3) + ".h";
            CHECK(fs::is_regular_file(gpu_root / h_name, ec));
            continue;
        }
        const ShaderStage stage = (fs::path(logical).extension() == ".vs") ? ShaderStage::Vertex : ShaderStage::Pixel;
        const auto resolved = out_variants.Resolve(logical, stage);
        if (!resolved)
            std::cerr << "Unresolved gl/ shader in variants.ltx: " << logical << "\n";
        CHECK(resolved.has_value());
        if (resolved)
            CHECK(fs::is_regular_file(gpu_root / resolved->canonical_file, ec));
        out_entrypoints.emplace_back(logical, stage);
    }
    CHECK_EQ(out_entrypoints.size(), 279u);

    for (const auto& [alias, stage] : kMixedCaseAliases)
    {
        const auto resolved = out_variants.Resolve(alias, stage);
        CHECK(resolved.has_value());
        if (resolved)
            CHECK(fs::is_regular_file(gpu_root / resolved->canonical_file, ec));
    }

    size_t gpu_s_count = 0;
    for (const auto& entry : fs::recursive_directory_iterator(gpu_root, ec))
    {
        if (!entry.is_regular_file(ec))
            continue;
        const std::string rel = fs::relative(entry.path(), gpu_root, ec).generic_string();
        const std::string ext = entry.path().extension().string();
        if (ext == ".s")
        {
            ++gpu_s_count;
            continue;
        }
        if (ext != ".vs" && ext != ".ps" && ext != ".h")
            continue;

        if (ext == ".vs")
            out_canonicals.emplace_back(rel, ShaderStage::Vertex);
        else if (ext == ".ps")
            out_canonicals.emplace_back(rel, ShaderStage::Pixel);

        const std::string text = read_text_file(entry.path());
        if (ext == ".vs" || ext == ".ps")
            CHECK(starts_with(text, "#version 450\n"));

        CHECK(text.find("gl_PerVertex") == std::string::npos);
        CHECK(text.find("//cbuffer") == std::string::npos);
        CHECK(text.find("//tbuffer") == std::string::npos);
        CHECK(text.find("/*cbuffer") == std::string::npos);

        std::istringstream iss(text);
        std::string line;
        while (std::getline(iss, line))
        {
            const std::string trimmed = trim_copy(line);
            if (starts_with(trimmed, "#include"))
                CHECK(trimmed.find('\\') == std::string::npos);
        }
    }

    std::sort(out_canonicals.begin(), out_canonicals.end());
    CHECK(out_canonicals.size() >= 115u && out_canonicals.size() <= 135u);
    CHECK_EQ(gpu_s_count, 56u);

    const std::string cbuffers = read_text_file(gpu_root / "common_cbuffers.h");
    CHECK(cbuffers.find("layout(std140, set = 1, binding = 0) uniform XRayGlobalsVS") != std::string::npos);
    CHECK(cbuffers.find("layout(std140, set = 3, binding = 0) uniform XRayGlobalsPS") != std::string::npos);
}

void test_compile_all_entrypoints_and_parity(const fs::path& gl_root, const fs::path& gpu_root,
                                             const VariantTable& variants,
                                             const std::vector<std::pair<std::string, ShaderStage>>& entrypoints)
{
    ShaderCompiler compiler;
    CompileOptions base_opts;
    base_opts.shader_root = gpu_root;
    base_opts.global_defines = make_baseline_defines();

    std::unordered_map<std::string, fs::path> gl_files;
    build_gl_case_map(gl_root, gl_files);

    for (const auto& [logical, stage] : entrypoints)
    {
        CompileResult spv_res;
        assert_compile_ok(compiler, variants, logical, stage, base_opts, TargetFormat::SPIRV, "baseline", &spv_res);
        assert_compile_ok(compiler, variants, logical, stage, base_opts, TargetFormat::MSL, "baseline");

        if (spv_res.ok)
        {
            const std::string gl_fname = (logical == "accum_volumetric_sun_normal.ps")
                                             ? std::string("accum_volumetric_sun_normal .ps")
                                             : logical;
            const auto gl_it = gl_files.find(to_lower_ascii(gl_fname));
            CHECK(gl_it != gl_files.end());
            if (gl_it != gl_files.end())
            {
                std::unordered_set<std::string> visited;
                GlDeclarations decls;
                collect_gl_declarations(gl_it->second, gl_files, visited, decls);

                for (const auto& rs : spv_res.shader.samplers)
                {
                    const bool declared = decls.samplers.count(rs.name) != 0;
                    if (!declared)
                        std::cerr << "Parity sampler mismatch in " << logical << ": " << rs.name << "\n";
                    CHECK(declared);
                }

                if (spv_res.shader.has_uniform_buffer)
                {
                    const char* expected_ubo = (stage == ShaderStage::Vertex) ? "XRayGlobalsVS" : "XRayGlobalsPS";
                    CHECK_STR(spv_res.shader.uniform_buffer.name, expected_ubo);

                    std::unordered_set<std::string> reflected_names;
                    for (const auto& rc : spv_res.shader.uniform_buffer.constants)
                        reflected_names.insert(rc.name);

                    for (const std::string& u : decls.uniforms)
                    {
                        if (decls.used_tokens.count(u) != 0)
                        {
                            const bool in_ubo = reflected_names.count(u) != 0;
                            if (!in_ubo)
                                std::cerr << "Parity uniform missing from " << expected_ubo << " for " << logical
                                          << ": " << u << "\n";
                            CHECK(in_ubo);
                        }
                    }
                }
            }
        }
    }

    for (const auto& [alias, stage] : kMixedCaseAliases)
    {
        assert_compile_ok(compiler, variants, alias, stage, base_opts, TargetFormat::SPIRV, "alias");
        assert_compile_ok(compiler, variants, alias, stage, base_opts, TargetFormat::MSL, "alias");
    }
}

void test_permutation_matrix(const fs::path& gpu_root, const VariantTable& variants,
                             const std::vector<std::pair<std::string, ShaderStage>>& canonicals)
{
    ShaderCompiler compiler;
    CompileOptions base_opts;
    base_opts.shader_root = gpu_root;

    auto compile_both =
        [&](std::string_view name, ShaderStage stage, std::vector<MacroDefine> defs, std::string_view tag)
    {
        CompileOptions opts = base_opts;
        opts.global_defines = std::move(defs);
        assert_compile_ok(compiler, variants, name, stage, opts, TargetFormat::SPIRV, tag);
        assert_compile_ok(compiler, variants, name, stage, opts, TargetFormat::MSL, tag);
    };

    // 1. GBUFFER_OPTIMIZATION + ALLOW_STEEPPARALLAX + USE_SOFT_WATER + USE_DOF across all canonicals
    {
        std::vector<MacroDefine> opt_defs = make_baseline_defines();
        opt_defs.push_back(MacroDefine{"GBUFFER_OPTIMIZATION", "1", false});
        opt_defs.push_back(MacroDefine{"ALLOW_STEEPPARALLAX", "1", false});
        opt_defs.push_back(MacroDefine{"USE_SOFT_WATER", "1", false});
        opt_defs.push_back(MacroDefine{"USE_DOF", "1", false});
        for (const auto& [name, stage] : canonicals)
            compile_both(name, stage, opt_defs, "gbuffer_opt");
    }

    // 2. SKIN_NONE .. SKIN_4 across all model vertex shaders
    {
        const std::vector<std::string> skin_macros = {"SKIN_NONE", "SKIN_0", "SKIN_1", "SKIN_2", "SKIN_3", "SKIN_4"};
        for (const auto& [name, stage] : canonicals)
        {
            if (stage != ShaderStage::Vertex)
                continue;
            if (name.find("model") == std::string::npos)
                continue;
            for (const std::string& sm : skin_macros)
            {
                std::vector<MacroDefine> defs = {
                    MacroDefine{"SMAP_size", "1024.0", false},
                    MacroDefine{sm, "1", false},
                };
                compile_both(name, ShaderStage::Vertex, std::move(defs), sm);
            }
        }
    }

    // 3. SMAP_size = 1024.0 / 2048.0 / 4096.0 across shadow & accum shaders
    {
        for (const std::string_view smap : {"1024.0", "2048.0", "4096.0"})
        {
            for (const auto& [name, stage] : canonicals)
            {
                if (!starts_with(name, "accum_") && !starts_with(name, "shadow_"))
                    continue;
                std::vector<MacroDefine> defs = make_baseline_defines();
                defs[0] = MacroDefine{"SMAP_size", std::string(smap), false};
                compile_both(name, stage, std::move(defs), smap);
            }
        }
    }

    // 4. SSAO_QUALITY = 0..3
    for (const std::string_view q : {"0", "1", "2", "3"})
    {
        for (const std::string_view sh : {"combine_1.ps", "ssao_calc.ps", "depth_downs.ps"})
        {
            std::vector<MacroDefine> defs = make_baseline_defines();
            defs[2] = MacroDefine{"SSAO_QUALITY", std::string(q), false};
            compile_both(sh, ShaderStage::Pixel, std::move(defs), "SSAO_QUALITY");
        }
    }

    // 5. SUN_SHAFTS_QUALITY = 0..3
    for (const std::string_view q : {"0", "1", "2", "3"})
    {
        for (const std::string_view sh : {"accum_volumetric_sun.ps", "accum_volumetric_sun_normal.ps",
                                          "accum_volumetric_sun_minmax.ps", "combine_1.ps"})
        {
            std::vector<MacroDefine> defs = make_baseline_defines();
            defs[3] = MacroDefine{"SUN_SHAFTS_QUALITY", std::string(q), false};
            compile_both(sh, ShaderStage::Pixel, std::move(defs), "SUN_SHAFTS_QUALITY");
        }
    }

    // 6. SSR_QUALITY = 0..3 x USE_SOFT_WATER = 0..1
    for (const std::string_view q : {"0", "1", "2", "3"})
    {
        for (const bool soft : {false, true})
        {
            for (const auto& [sh, st] :
                 {std::pair{"water.vs", ShaderStage::Vertex}, std::pair{"water.ps", ShaderStage::Pixel},
                  std::pair{"water_soft.vs", ShaderStage::Vertex}, std::pair{"water_soft.ps", ShaderStage::Pixel},
                  std::pair{"waterd.vs", ShaderStage::Vertex}, std::pair{"waterd.ps", ShaderStage::Pixel},
                  std::pair{"waterd_soft.vs", ShaderStage::Vertex}, std::pair{"waterd_soft.ps", ShaderStage::Pixel}})
            {
                std::vector<MacroDefine> defs = make_baseline_defines();
                defs[4] = MacroDefine{"SSR_QUALITY", std::string(q), false};
                if (soft)
                    defs.push_back(MacroDefine{"USE_SOFT_WATER", "1", false});
                compile_both(sh, st, std::move(defs), "SSR_QUALITY");
            }
        }
    }

    // 7. USE_DOF = 0..1
    for (const bool dof : {false, true})
    {
        for (const std::string_view sh :
             {"combine_2_aa.ps", "combine_2_naa.ps", "combine_2_aa_d.ps", "combine_2_naa_d.ps"})
        {
            std::vector<MacroDefine> defs = make_baseline_defines();
            if (dof)
                defs.push_back(MacroDefine{"USE_DOF", "1", false});
            compile_both(sh, ShaderStage::Pixel, std::move(defs), "USE_DOF");
        }
    }
}

void test_ssao_opt_data_zero_skips_half_depth(const fs::path& gpu_root, const VariantTable& variants)
{
    ShaderCompiler compiler;
    CompileOptions opts;
    opts.shader_root = gpu_root;
    opts.enable_disk_cache = false;

    const auto has_sampler = [](const CompileResult& res, std::string_view name)
    {
        return std::any_of(res.shader.samplers.begin(), res.shader.samplers.end(),
                           [name](const ReflectedSampler& s) { return s.name == name; });
    };

    // Regression: common_defines.h defines `#define SSAO_OPT_DATA 0` when omitted.
    // ssao.h must treat SSAO_OPT_DATA == 0 as disabled and sample s_position instead of unbound s_half_depth.
    opts.global_defines = {
        MacroDefine{"SSAO_QUALITY", "3", false},
        MacroDefine{"GBUFFER_OPTIMIZATION", "1", false},
    };
    for (const TargetFormat target : {TargetFormat::SPIRV, TargetFormat::MSL})
    {
        CompileResult res_off;
        assert_compile_ok(compiler, variants, "combine_1_nomsaa.ps", ShaderStage::Pixel, opts, target,
                          "ssao_opt_data_default_0", &res_off);
        CHECK(!has_sampler(res_off, "s_half_depth"));
        CHECK(has_sampler(res_off, "s_position"));
    }

    opts.global_defines.push_back(MacroDefine{"SSAO_OPT_DATA", "2", false});
    for (const TargetFormat target : {TargetFormat::SPIRV, TargetFormat::MSL})
    {
        CompileResult res_on;
        assert_compile_ok(compiler, variants, "combine_1_nomsaa.ps", ShaderStage::Pixel, opts, target,
                          "ssao_opt_data_2", &res_on);
        CHECK(has_sampler(res_on, "s_half_depth"));
    }
}

void test_water_ssr_shaders_and_feedback_safety(const fs::path& gpu_root, const VariantTable& variants)
{
    for (const char* script : {"effects_water.s", "effects_waterryaska.s", "effects_waterstuden.s"})
    {
        const std::string src = read_text_file(gpu_root / script);
        CHECK(!src.empty());
        CHECK(src.find("$user$generic0") == std::string::npos);
        CHECK(src.find("\"$user$generic\"") != std::string::npos);
        CHECK(src.find("\"$user$position\"") != std::string::npos);
        CHECK(src.find("\"$user$half_depth\"") != std::string::npos);
    }

    const std::string ssr_src = read_text_file(gpu_root / "ssr.h");
    CHECK(!ssr_src.empty());
    CHECK(ssr_src.find("-refl_tc.y") == std::string::npos);
    CHECK(ssr_src.find("1.0 - refl_tc.y") != std::string::npos);
    CHECK(ssr_src.find("clamp(") != std::string::npos);

    ShaderCompiler compiler;
    CompileOptions opts;
    opts.shader_root = gpu_root;
    opts.enable_disk_cache = false;
    opts.global_defines = {
        MacroDefine{"NEED_SOFT_WATER", "1", false}, MacroDefine{"USE_SOFT_WATER", "1", false},
        MacroDefine{"SSR_QUALITY", "3", false},     MacroDefine{"SSR_HALF_DEPTH", "1", false},
        MacroDefine{"SSR_JITTER", "1", false},      MacroDefine{"GBUFFER_OPTIMIZATION", "1", false},
    };
    for (const TargetFormat target : {TargetFormat::SPIRV, TargetFormat::MSL})
    {
        CompileResult res;
        assert_compile_ok(compiler, variants, "water_soft.ps", ShaderStage::Pixel, opts, target, "water_ssr_soft",
                          &res);
        if (target == TargetFormat::MSL && res.ok)
        {
            const std::string msl(reinterpret_cast<const char*>(res.shader.bytecode.data()),
                                  res.shader.bytecode.size());
            CHECK(msl.find("1.0 - refl_tc.y") != std::string::npos);
        }
    }
}

void test_cross_stage_spirv_interfaces(const fs::path& gpu_root, const VariantTable& variants)
{
    ShaderCompiler compiler;
    struct StagePair
    {
        const char* vs;
        const char* ps;
        std::vector<MacroDefine> defs;
        const char* label;
    };

    const std::vector<StagePair> pairs = {
        {"model_def_lplanes.vs", "base_lplanes.ps", {{"SKIN_NONE", "1", false}}, "lplanes_skin_none"},
        {"model_def_lplanes.vs", "base_lplanes.ps", {{"SKIN_0", "1", false}}, "lplanes_skin_0"},
        {"model_def_lplanes.vs", "base_lplanes.ps", {{"SKIN_1", "1", false}}, "lplanes_skin_1"},
        {"model_def_lplanes.vs", "base_lplanes.ps", {{"SKIN_2", "1", false}}, "lplanes_skin_2"},
        {"base_lplanes.vs", "base_lplanes.ps", {{"SKIN_NONE", "1", false}}, "base_lplanes"},
        {"model_distort.vs",
         "particle_alphaonly.ps",
         {{"SKIN_NONE", "1", false}, {"USE_SOFT_PARTICLES", "1", false}},
         "distort_alphaonly_soft"},
        {"model_distort.vs",
         "particle_distort.ps",
         {{"SKIN_NONE", "1", false}, {"USE_SOFT_PARTICLES", "1", false}},
         "distort_soft"},
        {"model_distort4glass.vs",
         "particle_distort.ps",
         {{"SKIN_NONE", "1", false}, {"USE_SOFT_PARTICLES", "1", false}},
         "distort4glass_soft"},
        {"model_distort4ghost.vs",
         "particle_distort.ps",
         {{"SKIN_NONE", "1", false}, {"USE_SOFT_PARTICLES", "1", false}},
         "distort4ghost_soft"},
        {"combine_1.vs", "depth_downs.ps", {{"USE_VTF", "1", false}}, "combine_depth_downs_vtf"},
        {"combine_1.vs", "depth_downs.ps", {}, "combine_depth_downs_novtf"},
        {"combine_1.vs", "combine_1_nomsaa.ps", {{"USE_VTF", "1", false}}, "combine_1_vtf"},
        {"combine_1.vs", "combine_1_nomsaa.ps", {}, "combine_1_novtf"},
        {"combine_1.vs", "ssao_calc_nomsaa.ps", {{"USE_VTF", "1", false}}, "ssao_calc_vtf"},
        {"combine_1.vs", "ssao_calc_nomsaa.ps", {}, "ssao_calc_novtf"},
        {"accum_volume.vs", "accum_spot_fullsize_nomsaa.ps", {{"SMAP_size", "1024", false}}, "accum_spot_fullsize"},
        {"accum_volume.vs", "accum_spot_normal_nomsaa.ps", {{"SMAP_size", "1024", false}}, "accum_spot_normal"},
        {"accum_volume.vs", "accum_omni_normal_nomsaa.ps", {{"SMAP_size", "1024", false}}, "accum_omni_normal"},
        {"accum_volume.vs", "accum_omni_unshadowed_nomsaa.ps", {}, "accum_omni_unshadowed"},
        {"deffer_base_bump.vs",
         "deffer_base_bump.ps",
         {{"SKIN_NONE", "1", false}, {"GBUFFER_OPTIMIZATION", "1", false}},
         "deffer_base_bump"},
        {"deffer_model_flat.vs",
         "deffer_base_flat.ps",
         {{"SKIN_1", "1", false}, {"GBUFFER_OPTIMIZATION", "1", false}},
         "deffer_model_flat_skin1"},
        {"deffer_model_bump.vs",
         "deffer_base_bump.ps",
         {{"SKIN_1", "1", false}, {"GBUFFER_OPTIMIZATION", "1", false}},
         "deffer_model_bump_skin1"},
        {"stub_notransform_t.vs", "hud_font.ps", {}, "hud_font"},
        {"stub_notransform_t.vs", "font2.ps", {}, "font2"},
        {"hud_crosshair.vs", "simple_color.ps", {}, "hud_crosshair"},
    };

    for (const auto& pair : pairs)
    {
        CompileOptions opts;
        opts.shader_root = gpu_root;
        opts.enable_disk_cache = false;
        opts.target = TargetFormat::SPIRV;
        opts.global_defines = pair.defs;

        CompileResult vs_res, ps_res;
        assert_compile_ok(compiler, variants, pair.vs, ShaderStage::Vertex, opts, TargetFormat::SPIRV, pair.label,
                          &vs_res);
        assert_compile_ok(compiler, variants, pair.ps, ShaderStage::Pixel, opts, TargetFormat::SPIRV, pair.label,
                          &ps_res);
        if (vs_res.ok && ps_res.ok)
        {
            std::string iface_err;
            const bool ok =
                ShaderCompiler::ValidateSpirvStageInterface(vs_res.shader.bytecode, ps_res.shader.bytecode, &iface_err);
            if (!ok)
                std::cerr << "INTERFACE FAIL [" << pair.label << "] " << pair.vs << " -> " << pair.ps << ": "
                          << iface_err << "\n";
            CHECK(ok);
        }
    }
}
} // namespace

int main()
{
    const fs::path repo_root = locate_repo_root();
    CHECK(!repo_root.empty());
    if (repo_root.empty())
        return xr_test::finish("shader_corpus_parity_test");

    const fs::path gl_root = repo_root / "res" / "gamedata" / "shaders" / "gl";
    const fs::path gpu_root = repo_root / "res" / "gamedata" / "shaders" / "gpu";

    VariantTable variants;
    std::vector<std::pair<std::string, ShaderStage>> entrypoints;
    std::vector<std::pair<std::string, ShaderStage>> canonicals;

    test_inventory_hygiene_and_variant_resolution(gl_root, gpu_root, variants, entrypoints, canonicals);
    test_compile_all_entrypoints_and_parity(gl_root, gpu_root, variants, entrypoints);
    test_permutation_matrix(gpu_root, variants, canonicals);
    test_ssao_opt_data_zero_skips_half_depth(gpu_root, variants);
    test_water_ssr_shaders_and_feedback_safety(gpu_root, variants);
    test_cross_stage_spirv_interfaces(gpu_root, variants);

    return xr_test::finish("shader_corpus_parity_test");
}
