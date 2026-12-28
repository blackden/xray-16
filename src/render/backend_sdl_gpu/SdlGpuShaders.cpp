#include "stdafx.h"
#pragma hdrstop

#include "r2.h"
#include "shared/ShaderResourceTraits.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <string>

namespace xray::render::RENDER_NAMESPACE
{
void CRender::addShaderOption(const char* name, const char* value)
{
    m_ShaderOptions += "#define ";
    m_ShaderOptions += name;
    m_ShaderOptions += " ";
    m_ShaderOptions += value;
    m_ShaderOptions += "\n";
}

namespace
{
void ParseDefineLines(const xr_string& raw, std::vector<shader_compiler::MacroDefine>& out)
{
    size_t pos = 0;
    while (pos < raw.size())
    {
        size_t eol = raw.find('\n', pos);
        if (eol == xr_string::npos)
            eol = raw.size();

        std::string_view line(raw.data() + pos, eol - pos);
        pos = eol + 1;

        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front())))
            line.remove_prefix(1);
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
            line.remove_suffix(1);

        if (line.rfind("#define", 0) != 0)
            continue;
        line.remove_prefix(7);
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front())))
            line.remove_prefix(1);
        if (line.empty())
            continue;

        size_t sp = 0;
        while (sp < line.size() && !std::isspace(static_cast<unsigned char>(line[sp])))
            ++sp;
        std::string macro(line.substr(0, sp));
        std::string val;
        if (sp < line.size())
        {
            std::string_view rest = line.substr(sp);
            while (!rest.empty() && std::isspace(static_cast<unsigned char>(rest.front())))
                rest.remove_prefix(1);
            val.assign(rest);
        }
        out.push_back(shader_compiler::MacroDefine{std::move(macro), std::move(val), false});
    }
}
} // namespace

HRESULT CRender::shader_compile(pcstr name, IReader* /*fs*/, pcstr pFunctionName, pcstr pTarget, u32 /*Flags*/,
                                void*& result)
{
    if (!pTarget)
        return E_FAIL;

    shader_compiler::ShaderStage stage = shader_compiler::ShaderStage::Vertex;
    u32 dest_flag = 0;
    if (pTarget[0] == '.' ? pTarget[1] == 'v' : pTarget[0] == 'v')
    {
        stage = shader_compiler::ShaderStage::Vertex;
        dest_flag = RC_dest_vertex;
    }
    else if (pTarget[0] == '.' ? pTarget[1] == 'p' : pTarget[0] == 'p')
    {
        stage = shader_compiler::ShaderStage::Pixel;
        dest_flag = RC_dest_pixel;
    }
    else
    {
        Msg("! [sdl][gpu][shader]: unsupported stage target '%s' for '%s'", pTarget, name ? name : "<null>");
        return E_FAIL;
    }

    SDL_GPUDevice* dev = HW.GetGpuDevice();
    if (!dev)
    {
        Msg("! [sdl][gpu][shader]: device not initialized compiling '%s'", name ? name : "<null>");
        return E_FAIL;
    }

    shader_compiler::CompileOptions opts;
    opts.target = HW.CompilerTargetFormat();
    opts.global_defines.push_back(shader_compiler::MacroDefine{
        (stage == shader_compiler::ShaderStage::Vertex) ? "XRAY_STAGE_VS" : "XRAY_STAGE_PS", "1", false});
    opts.vfs_shader_root = "gpu";

    const auto add_def = [&](pcstr macro, pcstr value)
    { opts.global_defines.push_back(shader_compiler::MacroDefine{macro, value ? value : "", false}); };
    const auto add_if = [&](u32 cond, pcstr macro, pcstr value)
    {
        if (cond)
            add_def(macro, value);
    };

    string32 c_smapsize, c_gloss, c_water_reflection, c_sun_shafts, c_ssao, c_sun_quality, c_isample;
    xr_itoa(m_SMAPSize, c_smapsize, 10);
    add_def("SMAP_size", c_smapsize);

    add_if(o.fp16_filter, "FP16_FILTER", "1");
    add_if(o.fp16_blend, "FP16_BLEND", "1");
    add_if(o.HW_smap, "USE_HWSMAP", "1");
    add_if(o.HW_smap_PCF, "USE_HWSMAP_PCF", "1");
    add_if(o.HW_smap_FETCH4, "USE_FETCH4", "1");
    add_if(o.sjitter, "USE_SJITTER", "1");
    add_if(HW.Caps.raster_major >= 3, "USE_BRANCHING", "1");
    add_if(HW.Caps.geometry.bVTF, "USE_VTF", "1");
    add_if(o.Tshadows, "USE_TSHADOWS", "1");
    add_if(o.mblur, "USE_MBLUR", "1");
    add_if(o.sunfilter, "USE_SUNFILTER", "1");
    add_if(o.sunstatic, "USE_R2_STATIC_SUN", "1");

    xr_sprintf(c_gloss, "%f", o.forcegloss_v);
    add_if(o.forcegloss, "FORCE_GLOSS", c_gloss);
    add_if(o.forceskinw, "SKIN_COLOR", "1");
    add_if(o.ssao_blur_on, "USE_SSAO_BLUR", "1");

    if (o.ssao_hdao)
    {
        add_def("HDAO", "1");
    }
    else
    {
        add_if(o.ssao_hbao, "USE_HBAO", "1");
        add_if(o.hbao_vectorized, "VECTORIZED_CODE", "1");
    }

    if (o.ssao_opt_data)
        add_def("SSAO_OPT_DATA", o.ssao_half_data ? "2" : "1");

    add_if(m_skinning < 0, "SKIN_NONE", "1");
    add_if(0 == m_skinning, "SKIN_0", "1");
    add_if(1 == m_skinning, "SKIN_1", "1");
    add_if(2 == m_skinning, "SKIN_2", "1");
    add_if(3 == m_skinning, "SKIN_3", "1");
    add_if(4 == m_skinning, "SKIN_4", "1");

    const bool softWater = RImplementation.o.advancedpp && ps_r2_ls_flags.test(R2FLAG_SOFT_WATER);
    add_if(softWater, "USE_SOFT_WATER", "1");

    xr_sprintf(c_water_reflection, "%u", RImplementation.o.advancedpp ? ps_r_water_reflection : 0);
    add_def("SSR_QUALITY", c_water_reflection);
    if (RImplementation.o.advancedpp && ps_r_water_reflection)
    {
        add_if(ps_r2_ls_flags_ext.test(R3FLAGEXT_SSR_HALF_DEPTH), "SSR_HALF_DEPTH", "1");
        add_if(ps_r2_ls_flags_ext.test(R3FLAGEXT_SSR_JITTER), "SSR_JITTER", "1");
    }

    add_if(RImplementation.o.advancedpp && ps_r2_ls_flags.test(R2FLAG_SOFT_PARTICLES), "USE_SOFT_PARTICLES", "1");
    add_if(RImplementation.o.advancedpp && ps_r2_ls_flags.test(R2FLAG_DOF), "USE_DOF", "1");

    xr_sprintf(c_sun_shafts, "%u", RImplementation.o.advancedpp ? ps_r_sun_shafts : 0);
    add_def("SUN_SHAFTS_QUALITY", c_sun_shafts);
    xr_sprintf(c_ssao, "%u", RImplementation.o.advancedpp ? ps_r_ssao : 0);
    add_def("SSAO_QUALITY", c_ssao);
    xr_sprintf(c_sun_quality, "%u", RImplementation.o.advancedpp ? ps_r_sun_quality : 0);
    add_def("SUN_QUALITY", c_sun_quality);

    add_if(RImplementation.o.advancedpp && ps_r2_ls_flags.test(R2FLAG_STEEP_PARALLAX), "ALLOW_STEEPPARALLAX", "1");
    add_if(o.gbuffer_opt, "GBUFFER_OPTIMIZATION", "1");
    add_if(o.minmax_sm, "USE_MINMAX_SM", "1");

    if (o.msaa)
    {
        add_def("USE_MSAA", "1");
        static char samples[2];
        samples[0] = char(o.msaa_samples) + '0';
        samples[1] = 0;
        add_if(o.msaa_samples, "MSAA_SAMPLES", samples);
        xr_sprintf(c_isample, "uint(%d)", m_MSAASample);
        add_def("ISAMPLE", c_isample);
        add_if(o.msaa_opt, "MSAA_OPTIMIZATION", "1");
        if (o.msaa_alphatest == MSAA_ATEST_DX10_0_ATOC)
            add_def("MSAA_ALPHATEST_DX10_0_ATOC", "1");
        else if (o.msaa_alphatest == MSAA_ATEST_DX10_1_ATOC)
            add_def("MSAA_ALPHATEST_DX10_1_ATOC", "1");
        else if (o.msaa_alphatest == MSAA_ATEST_DX10_1_NATIVE)
            add_def("MSAA_ALPHATEST_DX10_1", "1");
    }

    if (!m_ShaderOptions.empty())
        ParseDefineLines(m_ShaderOptions, opts.global_defines);

    {
        std::vector<shader_compiler::MacroDefine> deduped;
        deduped.reserve(opts.global_defines.size());
        for (auto& def : opts.global_defines)
        {
            bool replaced = false;
            for (auto& existing : deduped)
            {
                if (existing.name == def.name)
                {
                    existing = def;
                    replaced = true;
                    break;
                }
            }
            if (!replaced)
                deduped.push_back(std::move(def));
        }
        opts.global_defines = std::move(deduped);
    }

    if (xr_FS && FS.path_exist("$app_data_root$"))
    {
        string_path cache_dir{};
        FS.update_path(cache_dir, "$app_data_root$", "shaders_cache" DELIMITER "sdl_gpu");
        std::string cache_str(cache_dir);
#if !defined(_WIN32)
        std::replace(cache_str.begin(), cache_str.end(), '\\', '/');
#endif
        opts.enable_disk_cache = true;
        opts.cache_dir = std::filesystem::path(cache_str);
    }

    if (xr_FS && FS.path_exist("$game_shaders$"))
    {
        opts.custom_resolver = [](std::string_view rel_path, std::string& out_text, std::string& out_resolved) -> bool
        {
            string_path rel_native{};
            const size_t copy_len = std::min(rel_path.size(), sizeof(rel_native) - 1);
            std::memcpy(rel_native, rel_path.data(), copy_len);
            rel_native[copy_len] = '\0';
            for (size_t i = 0; i < copy_len; ++i)
            {
                if (rel_native[i] == '/')
                    rel_native[i] = '\\';
            }

            string_path full{};
            strconcat(sizeof(full), full, RImplementation.getShaderPath(), rel_native);
            IReader* r = FS.r_open("$game_shaders$", full);
            if (!r)
                return false;

            out_text.assign(static_cast<const char*>(r->pointer()), r->length());
            out_resolved.assign(rel_path);
            FS.r_close(r);
            return true;
        };
    }

    const pcstr logical = (pFunctionName && pFunctionName[0]) ? pFunctionName : name;
    const auto& variants = HW.Variants();

    std::string canonical_file(logical ? logical : "");
    if (const auto resolved = variants.Resolve(logical ? logical : "", stage))
        canonical_file = resolved->canonical_file;
    else if (canonical_file.find('.') == std::string::npos)
        canonical_file.append((stage == shader_compiler::ShaderStage::Vertex) ? ".vs" : ".ps");

    const shader_compiler::CompileResult res =
        HW.Compiler().CompileFile(logical ? logical : "", stage, &variants, opts);

    if (!res.ok)
    {
        // M5.A non-negotiable invariant: never fall back to stub_default on missing or broken shaders.
        Msg("! [sdl][gpu][shader]: compile failed for '%s' (%s): %s", name ? name : "<null>", canonical_file.c_str(),
            res.error.c_str());
        return E_FAIL;
    }

    HW.RecordShaderTiming(res.shader.from_cache, res.cache_read_ns, res.compile_ns);

    const std::string debug_label = FormatShaderDebugLabel(logical ? logical : "", canonical_file);

    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props)
        SDL_SetStringProperty(props, SDL_PROP_GPU_SHADER_CREATE_NAME_STRING, debug_label.c_str());

    SDL_GPUShaderCreateInfo sci{};
    sci.code_size = res.shader.bytecode.size();
    sci.code = res.shader.bytecode.data();
    sci.entrypoint = res.shader.entry_point.c_str();
    sci.format = (res.shader.format == shader_compiler::TargetFormat::MSL) ? SDL_GPU_SHADERFORMAT_MSL
                                                                           : SDL_GPU_SHADERFORMAT_SPIRV;
    sci.stage =
        (stage == shader_compiler::ShaderStage::Vertex) ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
    sci.num_samplers = static_cast<Uint32>(res.shader.samplers.size());
    sci.num_uniform_buffers = res.shader.has_uniform_buffer ? 1u : 0u;
    sci.props = props;

    SDL_GPUShader* gpu_sh = SDL_CreateGPUShader(dev, &sci);
    if (props)
        SDL_DestroyProperties(props);

    if (!gpu_sh)
    {
        Msg("! [sdl][gpu][shader]: SDL_CreateGPUShader failed for '%s': %s", debug_label.c_str(), SDL_GetError());
        return E_FAIL;
    }

    auto meta = std::make_unique<SdlGpuCompiledStage>();
    meta->gpu_shader = gpu_sh;
    meta->metadata = res.shader;
    meta->logical_name = logical ? logical : "";
    meta->canonical_file = canonical_file;
    meta->debug_label = debug_label;

    const SdlGpuCompiledStage* meta_ptr = meta.get();
    HW.RegisterShaderMeta(gpu_sh, std::move(meta));

    if (stage == shader_compiler::ShaderStage::Vertex)
    {
        auto* vs = static_cast<SVS*>(result);
        vs->sh = gpu_sh;
        vs->constants.parse(const_cast<SdlGpuCompiledStage*>(meta_ptr), dest_flag);
    }
    else
    {
        auto* ps = static_cast<SPS*>(result);
        ps->sh = gpu_sh;
        ps->constants.parse(const_cast<SdlGpuCompiledStage*>(meta_ptr), dest_flag);
    }

    return S_OK;
}
} // namespace xray::render::RENDER_NAMESPACE
