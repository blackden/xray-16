// CTest `shader_ab_oracle_test` (M5.A-7 #103):
// Isolated per-shader render bench exercising `xrRender_SDLGPU` across all 15 CoP R2/R3 shader
// families (`deffer_base`, `deffer_model`, `deffer_tree`, `deffer_detail`, `accum_sun`,
// `accum_omni`, `accum_spot`, `water`, `sky2`, `particle`, `combine_1`, `combine_2`, `bloom`,
// `ssao`, `ui/hud`) compiled from `res/gamedata/shaders/gpu/` through `SdlGpuCommandTape` and
// pixel-verified via `RenderBackendSdlGpu::ReadbackFrame` on headless Mesa Lavapipe / Metal.

#include "common/xr_test.hpp"

#include "render/backend_sdl_gpu/SdlGpuBackend.hpp"
#include "render/shader_compiler/ShaderCompiler.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace xray::render;
using namespace xray::render::shader_compiler;

namespace
{
namespace fs = std::filesystem;

void ensure_offscreen_video_hint()
{
#if !defined(XR_PLATFORM_APPLE)
    const char* display = std::getenv("DISPLAY");
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    const char* driver = std::getenv("SDL_VIDEODRIVER");
    if ((!display || !display[0]) && (!wayland || !wayland[0]) && (!driver || !driver[0]))
        setenv("SDL_VIDEODRIVER", "offscreen", 0);
#endif
}

fs::path locate_gpu_shader_root()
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
            const fs::path candidate = cur / "res" / "gamedata" / "shaders" / "gpu";
            if (fs::is_regular_file(candidate / "variants.ltx", ec))
                return candidate;
            cur = cur.parent_path();
        }
    }
    return {};
}

struct alignas(16) OracleVertex
{
    float color[4];    // location 0  (COLOR)
    float pos[4];      // location 3  (POSITION / POSITIONT)
    float tangent[4];  // location 4  (TANGENT)
    float normal[4];   // location 5  (NORMAL)
    float binormal[4]; // location 6  (BINORMAL)
    float fog[4];      // location 7  (FOG)
    float tc0[4];      // location 8  (TEXCOORD0)
    float tc1[4];      // location 9  (TEXCOORD1)
    float tc2[4];      // location 10 (TEXCOORD2)
    float tc3[4];      // location 11 (TEXCOORD3)
    float tc4[4];      // location 12 (TEXCOORD4)
    float tc5[4];      // location 13 (TEXCOORD5)
    float tc6[4];      // location 14 (TEXCOORD6)
    float tc7[4];      // location 15 (TEXCOORD7)
};
static_assert(sizeof(OracleVertex) == 224);

std::vector<SDL_GPUVertexAttribute> MakeOracleAttributes()
{
    return {
        SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0},
        SDL_GPUVertexAttribute{3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 16},
        SDL_GPUVertexAttribute{4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 32},
        SDL_GPUVertexAttribute{5, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 48},
        SDL_GPUVertexAttribute{6, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 64},
        SDL_GPUVertexAttribute{7, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 80},
        SDL_GPUVertexAttribute{8, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 96},
        SDL_GPUVertexAttribute{9, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 112},
        SDL_GPUVertexAttribute{10, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 128},
        SDL_GPUVertexAttribute{11, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 144},
        SDL_GPUVertexAttribute{12, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 160},
        SDL_GPUVertexAttribute{13, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 176},
        SDL_GPUVertexAttribute{14, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 192},
        SDL_GPUVertexAttribute{15, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 208},
    };
}

OracleVertex MakeVert(float x, float y, float z, float w, float u, float v)
{
    OracleVertex vert{};
    vert.color[0] = 1.0f;
    vert.color[1] = 1.0f;
    vert.color[2] = 1.0f;
    vert.color[3] = 1.0f;
    vert.pos[0] = x;
    vert.pos[1] = y;
    vert.pos[2] = z;
    vert.pos[3] = w;
    vert.tangent[0] = 1.0f;
    vert.normal[2] = 1.0f;
    vert.normal[3] = 1.0f;
    vert.binormal[1] = 1.0f;
    vert.fog[0] = 1.0f;
    for (float* tc : {vert.tc0, vert.tc1, vert.tc2, vert.tc3, vert.tc4, vert.tc5, vert.tc6, vert.tc7})
    {
        tc[0] = u;
        tc[1] = v;
    }
    return vert;
}

void WriteMat4Identity(std::vector<uint8_t>& buf, uint32_t offset)
{
    if (offset + 64 > buf.size())
        return;
    const float id[16] = {
        1.f, 0.f, 0.f, 0.f, //
        0.f, 1.f, 0.f, 0.f, //
        0.f, 0.f, 1.f, 0.f, //
        0.f, 0.f, 0.f, 1.f, //
    };
    std::memcpy(buf.data() + offset, id, sizeof(id));
}

void WriteMat4x3Identity(std::vector<uint8_t>& buf, uint32_t offset)
{
    if (offset + 64 > buf.size())
        return;
    // std140 mat4x3: 4 columns of vec3, each column padded to 16 bytes
    const float id[16] = {
        1.f, 0.f, 0.f, 0.f, //
        0.f, 1.f, 0.f, 0.f, //
        0.f, 0.f, 1.f, 0.f, //
        0.f, 0.f, 0.f, 0.f, //
    };
    std::memcpy(buf.data() + offset, id, sizeof(id));
}

void WriteVec4(std::vector<uint8_t>& buf, uint32_t offset, float x, float y, float z, float w)
{
    if (offset + 16 > buf.size())
        return;
    const float v[4] = {x, y, z, w};
    std::memcpy(buf.data() + offset, v, sizeof(v));
}

void PopulateReflectedUniforms(const ReflectedUniformBuffer& ubo, uint32_t width, uint32_t height,
                               std::vector<uint8_t>& out_bytes)
{
    out_bytes.assign(ubo.byte_size, 0);
    if (ubo.byte_size == 0)
        return;

    for (const auto& c : ubo.constants)
    {
        if (c.matrix_columns == 4 && c.matrix_rows == 4)
        {
            WriteMat4Identity(out_bytes, c.offset);
        }
        else if (c.matrix_columns == 4 && c.matrix_rows == 3)
        {
            WriteMat4x3Identity(out_bytes, c.offset);
        }
        else if (c.name == "screen_res" || c.name == "pos_decompression_params2")
        {
            WriteVec4(out_bytes, c.offset, float(width), float(height), 1.f / float(width), 1.f / float(height));
        }
        else if (c.name == "pos_decompression_params")
        {
            WriteVec4(out_bytes, c.offset, 1.f, 1.f, 0.f, 0.f);
        }
        else if (c.name == "L_ambient" || c.name == "L_hemi_color" || c.name == "L_sun_color" ||
                 c.name == "Ldynamic_color" || c.name == "env_color" || c.name == "c_brightness" ||
                 c.name == "MiddleGray" || c.name == "consts" || c.name == "L_material")
        {
            WriteVec4(out_bytes, c.offset, 0.8f, 0.8f, 0.8f, 1.0f);
        }
        else if (c.name == "color_grading")
        {
            WriteVec4(out_bytes, c.offset, 1.f, 1.f, 0.f, 0.f);
        }
        else if (c.name == "color_balance")
        {
            WriteVec4(out_bytes, c.offset, 1.f, 1.f, 1.f, 1.f);
        }
        else if (c.name == "L_sun_dir_w" || c.name == "Ldynamic_dir" || c.name == "eye_direction")
        {
            WriteVec4(out_bytes, c.offset, 0.f, 0.f, -1.f, 1.f);
        }
        else if (c.name == "Ldynamic_pos")
        {
            WriteVec4(out_bytes, c.offset, 0.f, 0.f, 1.f, 0.05f);
        }
        else if (c.name == "fog_params")
        {
            WriteVec4(out_bytes, c.offset, 1.f, 1000.f, 0.001f, 0.f);
        }
        else if (c.name == "fog_plane")
        {
            WriteVec4(out_bytes, c.offset, 0.f, 0.f, 0.f, 1.f);
        }
        else if (c.name == "array" && c.array_elements >= 4)
        {
            const uint32_t stride = c.array_stride ? c.array_stride : 16u;
            WriteVec4(out_bytes, c.offset + 0 * stride, 1.f, 0.f, 0.f, 0.f);
            WriteVec4(out_bytes, c.offset + 1 * stride, 0.f, 1.f, 0.f, 0.f);
            WriteVec4(out_bytes, c.offset + 2 * stride, 0.f, 0.f, 1.f, 0.f);
            WriteVec4(out_bytes, c.offset + 3 * stride, 1.f, 1.f, 1.f, 1.f);
        }
        else if (c.name == "c_sun" || c.name == "c_scale" || c.name == "c_bias")
        {
            WriteVec4(out_bytes, c.offset, 1.f, 1.f, 1.f, 1.f);
        }
    }
}

struct ShaderFamilyCase
{
    const char* family;
    const char* vs_logical;
    const char* ps_logical;
    uint32_t color_targets;
    bool use_screen_coords;
    bool expect_non_sentinel_pixels;
    std::vector<MacroDefine> extra_defines;
};

struct TextureBundle
{
    SDL_GPUTexture* tex_2d{};
    SDL_GPUTexture* tex_cube{};
    SDL_GPUTexture* tex_3d{};
    SDL_GPUTexture* tex_depth{};
    SDL_GPUSampler* sampler{};

    void Destroy(SDL_GPUDevice* dev)
    {
        if (!dev)
            return;
        if (sampler)
            SDL_ReleaseGPUSampler(dev, sampler);
        if (tex_2d)
            SDL_ReleaseGPUTexture(dev, tex_2d);
        if (tex_cube)
            SDL_ReleaseGPUTexture(dev, tex_cube);
        if (tex_3d)
            SDL_ReleaseGPUTexture(dev, tex_3d);
        if (tex_depth)
            SDL_ReleaseGPUTexture(dev, tex_depth);
        sampler = nullptr;
        tex_2d = tex_cube = tex_3d = tex_depth = nullptr;
    }
};

TextureBundle CreateSyntheticTextures(SDL_GPUDevice* dev, SdlGpuCommandTape& tape, SDL_GPUTextureFormat ds_fmt)
{
    TextureBundle tb{};
    const uint32_t px[4] = {0xE0C0A0FFu, 0xE0C0A0FFu, 0xE0C0A0FFu, 0xE0C0A0FFu};

    {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = 2;
        ci.height = 2;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        tb.tex_2d = SDL_CreateGPUTexture(dev, &ci);
        if (tb.tex_2d)
            tape.QueueTextureUpload(tb.tex_2d, 2, 2, 1, 0, 0, px, sizeof(px));
    }

    {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_CUBE;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = 2;
        ci.height = 2;
        ci.layer_count_or_depth = 6;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        tb.tex_cube = SDL_CreateGPUTexture(dev, &ci);
        if (tb.tex_cube)
        {
            for (uint32_t face = 0; face < 6; ++face)
                tape.QueueTextureUpload(tb.tex_cube, 2, 2, 1, 0, face, px, sizeof(px));
        }
    }

    {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_3D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = 2;
        ci.height = 2;
        ci.layer_count_or_depth = 2;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        tb.tex_3d = SDL_CreateGPUTexture(dev, &ci);
        if (tb.tex_3d)
        {
            const uint32_t px3d[8] = {0xE0C0A0FFu, 0xE0C0A0FFu, 0xE0C0A0FFu, 0xE0C0A0FFu,
                                      0xE0C0A0FFu, 0xE0C0A0FFu, 0xE0C0A0FFu, 0xE0C0A0FFu};
            tape.QueueTextureUpload(tb.tex_3d, 2, 2, 2, 0, 0, px3d, sizeof(px3d));
        }
    }

    {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = ds_fmt;
        ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        if (SDL_GPUTextureSupportsFormat(dev, ds_fmt, SDL_GPU_TEXTURETYPE_2D,
                                         SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER))
        {
            ci.usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
        }
        ci.width = 1;
        ci.height = 1;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        tb.tex_depth = SDL_CreateGPUTexture(dev, &ci);
    }

    SDL_GPUSamplerCreateInfo sci{};
    sci.min_filter = SDL_GPU_FILTER_LINEAR;
    sci.mag_filter = SDL_GPU_FILTER_LINEAR;
    sci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    sci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    tb.sampler = SDL_CreateGPUSampler(dev, &sci);
    return tb;
}

SDL_GPUTexture* PickSyntheticTexture(const TextureBundle& tb, const ReflectedSampler& rs)
{
    if (rs.is_shadow_compare)
        return tb.tex_2d;
    switch (rs.texture_type)
    {
    case ReflectedTextureType::TextureCube:
        return tb.tex_cube ? tb.tex_cube : tb.tex_2d;
    case ReflectedTextureType::Texture3D:
        return tb.tex_3d ? tb.tex_3d : tb.tex_2d;
    default:
        return tb.tex_2d;
    }
}

void test_vulkan_vertex_y_inversion_parity(RenderBackendSdlGpu* backend)
{
    constexpr uint32_t kRtW = 64;
    constexpr uint32_t kRtH = 64;

    RenderTextureDesc rt_desc{};
    rt_desc.width = kRtW;
    rt_desc.height = kRtH;
    rt_desc.format = RenderFormat::RGBA8;
    const RenderHandle rt_h = backend->CreateRenderTarget(rt_desc);
    CHECK(rt_h != INVALID_RENDER_HANDLE);
    SDL_GPUTexture* rt_tex = backend->GetGPUTexture(rt_h);
    CHECK(rt_tex != nullptr);

    struct SimpleVert
    {
        float pos[3];
    };
    // Top-half quad in GL/DX clip space (y in [0.0, 1.0]).
    // With Y-inversion active (SPIR-V setInvertY / MSL flip_vert_y) + SDL_FLIP_VERTICAL blit on present,
    // offscreen RT uses GL bottom-up layout so clip +Y renders into the bottom half (rows [kRtH/2, kRtH)).
    const std::array<SimpleVert, 6> top_half_quad = {{
        {{-1.0f, 0.0f, 0.5f}},
        {{1.0f, 0.0f, 0.5f}},
        {{1.0f, 1.0f, 0.5f}},
        {{-1.0f, 0.0f, 0.5f}},
        {{1.0f, 1.0f, 0.5f}},
        {{-1.0f, 1.0f, 0.5f}},
    }};
    const RenderHandle vb_h =
        backend->CreateBuffer(RenderBufferKind::Vertex, sizeof(top_half_quad), top_half_quad.data());
    SDL_GPUBuffer* vb = backend->GetGPUBuffer(vb_h);
    CHECK(vb != nullptr);

    static constexpr const char* kVsSrc = R"(#version 450
layout(location = 0) in vec3 a_pos;
void main()
{
    gl_Position = vec4(a_pos.xy, 0.5, 1.0);
}
)";
    static constexpr const char* kPsSrc = R"(#version 450
layout(location = 0) out vec4 SV_Target0;
void main()
{
    SV_Target0 = vec4(1.0, 0.0, 0.0, 1.0);
}
)";

    ShaderCompiler compiler;
    const TargetFormat target_fmt = backend->GetHW().CompilerTargetFormat();

    auto render_and_check = [&](bool enable_flip, bool expect_bottom_half)
    {
        CompileOptions vs_opts;
        vs_opts.target = target_fmt;
        vs_opts.enable_disk_cache = false;
        vs_opts.flip_vert_y_spirv = enable_flip;
        vs_opts.flip_vert_y_msl = enable_flip;

        CompileOptions ps_opts;
        ps_opts.target = target_fmt;
        ps_opts.enable_disk_cache = false;

        const CompileResult vs_res = compiler.CompileSource("y_parity_test.vs", kVsSrc, ShaderStage::Vertex, vs_opts);
        const CompileResult ps_res = compiler.CompileSource("y_parity_test.ps", kPsSrc, ShaderStage::Pixel, ps_opts);
        CHECK(vs_res.ok);
        CHECK(ps_res.ok);
        if (!vs_res.ok || !ps_res.ok)
            return;

        SDL_GPUDevice* dev = backend->GetDevice();
        const SDL_GPUShaderFormat gpu_fmt =
            (target_fmt == TargetFormat::MSL) ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV;

        SDL_GPUShaderCreateInfo vs_ci{};
        vs_ci.code = vs_res.shader.bytecode.data();
        vs_ci.code_size = vs_res.shader.bytecode.size();
        vs_ci.entrypoint = vs_res.shader.entry_point.c_str();
        vs_ci.format = gpu_fmt;
        vs_ci.stage = SDL_GPU_SHADERSTAGE_VERTEX;
        SDL_GPUShader* gpu_vs = SDL_CreateGPUShader(dev, &vs_ci);
        CHECK(gpu_vs != nullptr);

        SDL_GPUShaderCreateInfo ps_ci{};
        ps_ci.code = ps_res.shader.bytecode.data();
        ps_ci.code_size = ps_res.shader.bytecode.size();
        ps_ci.entrypoint = ps_res.shader.entry_point.c_str();
        ps_ci.format = gpu_fmt;
        ps_ci.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
        SDL_GPUShader* gpu_ps = SDL_CreateGPUShader(dev, &ps_ci);
        CHECK(gpu_ps != nullptr);

        if (gpu_vs && gpu_ps)
        {
            auto vs_stage = std::make_unique<SdlGpuCompiledStage>();
            vs_stage->gpu_shader = gpu_vs;
            vs_stage->metadata = vs_res.shader;
            auto ps_stage = std::make_unique<SdlGpuCompiledStage>();
            ps_stage->gpu_shader = gpu_ps;
            ps_stage->metadata = ps_res.shader;

            SdlGpuPsoDesc pso_desc{};
            pso_desc.vertex_shader = vs_stage.get();
            pso_desc.fragment_shader = ps_stage.get();
            pso_desc.vertex_buffers.push_back(
                SDL_GPUVertexBufferDescription{0, sizeof(SimpleVert), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
            pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0});
            pso_desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            pso_desc.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            pso_desc.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            pso_desc.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
            pso_desc.rasterizer_state.enable_depth_clip = true;
            pso_desc.multisample_state = MakeDefaultMultisampleState();
            pso_desc.depth_stencil_state = MakeDefaultDepthStencilState(false, false);
            pso_desc.color_targets.push_back(MakeDefaultColorTargetDesc(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));
            pso_desc.has_depth_stencil_target = false;
            pso_desc.debug_label = enable_flip ? "y_parity_flip_on" : "y_parity_flip_off";

            std::string pso_err;
            SDL_GPUGraphicsPipeline* pso = backend->PsoCache().GetOrCreate(pso_desc, &pso_err);
            CHECK(pso != nullptr);
            if (pso)
            {
                SdlGpuCommandTape& tape = backend->CommandTape();
                tape.BeginFrame();
                tape.RecordClearRT(rt_tex, SDL_FColor{0.f, 0.f, 0.f, 0.f});

                SdlGpuPassTargetKey targets{};
                targets.color[0] = rt_tex;

                SdlGpuDrawRecord draw{};
                draw.pipeline = pso;
                draw.viewport = SDL_GPUViewport{0.f, 0.f, float(kRtW), float(kRtH), 0.f, 1.f};
                draw.vb = vb;
                draw.indexed = false;
                draw.vertex_count = 6;
                draw.first_vertex = 0;

                tape.RecordDraw(targets, draw, nullptr, 0, false, nullptr, 0, false, nullptr, 0, nullptr, 0);
                CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));

                std::vector<uint8_t> rgba;
                CHECK(backend->ReadbackFrame(rt_h, kRtW, kRtH, rgba));
                CHECK_EQ(rgba.size(), size_t(kRtW) * kRtH * 4u);

                const size_t top_px = (size_t(kRtH / 4) * kRtW + (kRtW / 2)) * 4u;
                const size_t bot_px = (size_t(3 * kRtH / 4) * kRtW + (kRtW / 2)) * 4u;
                const auto is_red = [&](size_t idx)
                {
                    return rgba[idx + 0] >= 250u && rgba[idx + 1] == 0u && rgba[idx + 2] == 0u && rgba[idx + 3] >= 250u;
                };
                const auto is_zero = [&](size_t idx)
                { return rgba[idx + 0] == 0u && rgba[idx + 1] == 0u && rgba[idx + 2] == 0u && rgba[idx + 3] == 0u; };

                if (expect_bottom_half)
                {
                    CHECK(is_zero(top_px));
                    CHECK(is_red(bot_px));
                }
                else
                {
                    CHECK(is_red(top_px));
                    CHECK(is_zero(bot_px));
                }
            }
            backend->PsoCache().InvalidateShaderStage(vs_stage.get());
            backend->PsoCache().InvalidateShaderStage(ps_stage.get());
        }
        if (gpu_vs)
            SDL_ReleaseGPUShader(dev, gpu_vs);
        if (gpu_ps)
            SDL_ReleaseGPUShader(dev, gpu_ps);
    };

    render_and_check(true, true);
    render_and_check(false, false);

    backend->DestroyBuffer(vb_h);
    backend->DestroyRenderTarget(rt_h);
}
} // namespace

int main()
{
    ensure_offscreen_video_hint();

    const fs::path gpu_root = locate_gpu_shader_root();
    CHECK(!gpu_root.empty());
    if (gpu_root.empty())
        return xr_test::finish("shader_ab_oracle_test");

    VariantTable variants;
    std::string vt_err;
    CHECK(variants.LoadFromFile(gpu_root / "variants.ltx", &vt_err));
    if (!vt_err.empty())
        std::cerr << "VariantTable error: " << vt_err << "\n";

    auto backend_up = CreateSdlGpuRenderBackend();
    auto* backend = dynamic_cast<RenderBackendSdlGpu*>(backend_up.get());
    CHECK(backend != nullptr);
    if (!backend)
        return xr_test::finish("shader_ab_oracle_test");

    constexpr uint32_t kWidth = 64;
    constexpr uint32_t kHeight = 64;

    RenderInitDesc init_desc{};
    init_desc.native_window = nullptr;
    init_desc.width = kWidth;
    init_desc.height = kHeight;
    if (!backend->Create(init_desc))
    {
        std::cerr << "SDL_GPU Create failed (Lavapipe/Metal unavailable): " << SDL_GetError() << "\n";
        CHECK(false);
        return xr_test::finish("shader_ab_oracle_test");
    }

    CHECK(!backend->ShaderCache().IsFallbackAllowed());

    CompileOptions base_opts;
    base_opts.shader_root = gpu_root;
    base_opts.enable_disk_cache = false;
    base_opts.global_defines = {
        {"SMAP_size", "1024", false}, {"USE_HWSMAP", "1", false},    {"SUN_SHAFTS_QUALITY", "0", false},
        {"SUN_QUALITY", "1", false},  {"SSAO_QUALITY", "1", false},  {"SSR_QUALITY", "0", false},
        {"SKIN_NONE", "1", false},    {"USE_BRANCHING", "1", false},
    };
    backend->ShaderCache().SetVariantTable(&variants);
    backend->ShaderCache().SetBaseCompileOptions(base_opts);

    // Create 3 color RTs + 1 depth RT for the 15-family render bench
    RenderTextureDesc rt_desc{};
    rt_desc.width = kWidth;
    rt_desc.height = kHeight;
    rt_desc.format = RenderFormat::RGBA8;
    const std::array<RenderHandle, 3> rt_handles = {
        backend->CreateRenderTarget(rt_desc),
        backend->CreateRenderTarget(rt_desc),
        backend->CreateRenderTarget(rt_desc),
    };
    for (RenderHandle h : rt_handles)
        CHECK(h != INVALID_RENDER_HANDLE);

    RenderTextureDesc ds_desc{};
    ds_desc.width = kWidth;
    ds_desc.height = kHeight;
    ds_desc.format = RenderFormat::Depth24Stencil8;
    const RenderHandle ds_handle = backend->CreateRenderTarget(ds_desc);
    CHECK(ds_handle != INVALID_RENDER_HANDLE);

    SDL_GPUTextureFormat ds_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTexture* ds_tex = backend->GetGPUTexture(ds_handle, &ds_fmt);
    CHECK(ds_tex != nullptr);

    std::array<SDL_GPUTexture*, 3> rt_tex{};
    for (size_t i = 0; i < 3; ++i)
        rt_tex[i] = backend->GetGPUTexture(rt_handles[i]);

    // Upload NDC & screen-space fullscreen triangles
    const std::array<OracleVertex, 3> ndc_tri = {
        MakeVert(-1.f, -1.f, 0.5f, 1.f, 0.5f, 0.5f),
        MakeVert(3.f, -1.f, 0.5f, 1.f, 0.5f, 0.5f),
        MakeVert(-1.f, 3.f, 0.5f, 1.f, 0.5f, 0.5f),
    };
    const std::array<OracleVertex, 3> screen_tri = {
        MakeVert(0.f, 0.f, 0.5f, 1.f, 0.5f, 0.5f),
        MakeVert(float(kWidth) * 2.f, 0.f, 0.5f, 1.f, 0.5f, 0.5f),
        MakeVert(0.f, float(kHeight) * 2.f, 0.5f, 1.f, 0.5f, 0.5f),
    };

    const RenderHandle ndc_vb_h = backend->CreateBuffer(RenderBufferKind::Vertex, sizeof(ndc_tri), ndc_tri.data());
    const RenderHandle screen_vb_h =
        backend->CreateBuffer(RenderBufferKind::Vertex, sizeof(screen_tri), screen_tri.data());
    SDL_GPUBuffer* ndc_vb = backend->GetGPUBuffer(ndc_vb_h);
    SDL_GPUBuffer* screen_vb = backend->GetGPUBuffer(screen_vb_h);
    CHECK(ndc_vb != nullptr);
    CHECK(screen_vb != nullptr);

    TextureBundle tex_bundle = CreateSyntheticTextures(backend->GetDevice(), backend->CommandTape(), ds_fmt);
    CHECK(tex_bundle.tex_2d != nullptr);
    CHECK(tex_bundle.sampler != nullptr);

    const std::vector<ShaderFamilyCase> cases = {
        {"deffer_base", "deffer_base_flat", "deffer_base_flat", 3, false, true, {}},
        {"deffer_model", "deffer_model_flat", "deffer_base_flat", 3, false, true, {}},
        {"deffer_tree", "deffer_tree_flat", "deffer_base_flat", 3, false, true, {}},
        {"deffer_detail", "deffer_detail_s_flat", "deffer_base_flat", 3, false, true, {}},
        {"accum_sun", "accum_sun", "accum_sun_far", 1, false, false, {}},
        {"accum_omni", "accum_volume", "accum_omni_unshadowed", 1, false, false, {}},
        {"accum_spot", "accum_volume", "accum_spot_normal", 1, false, false, {}},
        {"water", "water", "water", 1, false, true, {}},
        {"sky2", "sky2", "sky2", 2, false, true, {}},
        {"particle", "particle", "particle", 1, false, true, {}},
        {"combine_1", "combine_1", "combine_1", 2, false, true, {{"SSAO_QUALITY", "0", false}}},
        {"combine_2", "stub_notransform_aa_AA", "combine_2_naa", 1, true, true, {}},
        {"bloom", "stub_notransform_build", "bloom_build", 1, true, true, {}},
        {"ssao", "combine_1", "ssao_calc", 1, false, true, {}},
        {"ui/hud", "stub_notransform_t", "hud_font", 1, true, true, {}},
    };

    const std::vector<SDL_GPUVertexAttribute> oracle_attrs = MakeOracleAttributes();
    uint32_t tested_families = 0;

    for (const auto& tc : cases)
    {
        CompileOptions case_opts = base_opts;
        for (const auto& def : tc.extra_defines)
        {
            bool replaced = false;
            for (auto& existing : case_opts.global_defines)
            {
                if (existing.name == def.name)
                {
                    existing = def;
                    replaced = true;
                    break;
                }
            }
            if (!replaced)
                case_opts.global_defines.push_back(def);
        }

        std::string err;
        const SdlGpuCompiledStage* vs =
            backend->ShaderCache().GetOrCompileFile(tc.vs_logical, ShaderStage::Vertex, &case_opts, &err);
        CHECK(vs != nullptr);
        if (!vs)
        {
            std::cerr << "[" << tc.family << "] VS '" << tc.vs_logical << "' compile failed: " << err << "\n";
            continue;
        }

        const SdlGpuCompiledStage* ps =
            backend->ShaderCache().GetOrCompileFile(tc.ps_logical, ShaderStage::Pixel, &case_opts, &err);
        CHECK(ps != nullptr);
        if (!ps)
        {
            std::cerr << "[" << tc.family << "] PS '" << tc.ps_logical << "' compile failed: " << err << "\n";
            continue;
        }

        SdlGpuPsoDesc pso_desc{};
        pso_desc.vertex_shader = vs;
        pso_desc.fragment_shader = ps;
        pso_desc.vertex_buffers.push_back(
            SDL_GPUVertexBufferDescription{0, sizeof(OracleVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
        pso_desc.vertex_attributes = oracle_attrs;
        pso_desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pso_desc.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pso_desc.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pso_desc.rasterizer_state.front_face = SDL_GPU_FRONTFACE_CLOCKWISE;
        pso_desc.rasterizer_state.enable_depth_clip = true;
        pso_desc.multisample_state = MakeDefaultMultisampleState();
        pso_desc.depth_stencil_state = MakeDefaultDepthStencilState(false, false);
        for (uint32_t i = 0; i < tc.color_targets; ++i)
            pso_desc.color_targets.push_back(MakeDefaultColorTargetDesc(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));
        pso_desc.has_depth_stencil_target = true;
        pso_desc.depth_stencil_format = ds_fmt;
        pso_desc.debug_label =
            FormatPsoDebugLabel(vs->logical_name, ps->logical_name, vs->canonical_file, ps->canonical_file);

        std::string pso_err;
        SDL_GPUGraphicsPipeline* pso = backend->PsoCache().GetOrCreate(pso_desc, &pso_err);
        CHECK(pso != nullptr);
        if (!pso)
        {
            std::cerr << "[" << tc.family << "] PSO creation failed (" << pso_desc.debug_label << "): " << pso_err
                      << "\n";
            continue;
        }

        std::vector<uint8_t> vs_ubo;
        std::vector<uint8_t> ps_ubo;
        PopulateReflectedUniforms(vs->metadata.uniform_buffer, kWidth, kHeight, vs_ubo);
        PopulateReflectedUniforms(ps->metadata.uniform_buffer, kWidth, kHeight, ps_ubo);

        std::vector<SDL_GPUTextureSamplerBinding> vs_samplers(vs->metadata.samplers.size());
        for (const auto& rs : vs->metadata.samplers)
            vs_samplers[rs.slot] =
                SDL_GPUTextureSamplerBinding{PickSyntheticTexture(tex_bundle, rs), tex_bundle.sampler};

        std::vector<SDL_GPUTextureSamplerBinding> ps_samplers(ps->metadata.samplers.size());
        for (const auto& rs : ps->metadata.samplers)
            ps_samplers[rs.slot] =
                SDL_GPUTextureSamplerBinding{PickSyntheticTexture(tex_bundle, rs), tex_bundle.sampler};

        SdlGpuCommandTape& tape = backend->CommandTape();
        tape.BeginFrame();

        // Distinct sentinel clear color so we prove the shader draw overwrote the RT.
        const SDL_FColor sentinel{0.f, 0.f, 0.f, 0.f};
        for (uint32_t i = 0; i < tc.color_targets; ++i)
            tape.RecordClearRT(rt_tex[i], sentinel);
        tape.RecordClearZB(ds_tex, 1.0f, true, 0);

        SdlGpuPassTargetKey targets{};
        for (uint32_t i = 0; i < tc.color_targets; ++i)
            targets.color[i] = rt_tex[i];
        targets.depth = ds_tex;

        SdlGpuDrawRecord draw{};
        draw.pipeline = pso;
        draw.viewport = SDL_GPUViewport{0.f, 0.f, float(kWidth), float(kHeight), 0.f, 1.f};
        draw.vb = tc.use_screen_coords ? screen_vb : ndc_vb;
        draw.indexed = false;
        draw.vertex_count = 3;
        draw.first_vertex = 0;

        tape.RecordDraw(targets, draw, vs_ubo.data(), static_cast<uint32_t>(vs_ubo.size()), true, ps_ubo.data(),
                        static_cast<uint32_t>(ps_ubo.size()), true, vs_samplers.data(),
                        static_cast<uint32_t>(vs_samplers.size()), ps_samplers.data(),
                        static_cast<uint32_t>(ps_samplers.size()));

        CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));

        std::vector<uint8_t> rgba;
        CHECK(backend->ReadbackFrame(rt_handles[0], kWidth, kHeight, rgba));
        CHECK_EQ(rgba.size(), size_t(kWidth) * kHeight * 4u);

        if (tc.expect_non_sentinel_pixels && rgba.size() >= 4)
        {
            const uint32_t center_idx = ((kHeight / 2) * kWidth + (kWidth / 2)) * 4u;
            const uint32_t sum = uint32_t(rgba[center_idx + 0]) + uint32_t(rgba[center_idx + 1]) +
                                 uint32_t(rgba[center_idx + 2]) + uint32_t(rgba[center_idx + 3]);
            CHECK(sum > 0u);
            if (sum == 0u)
                std::cerr << "[" << tc.family << "] center pixel remained sentinel zero!\n";
        }

        ++tested_families;
    }

    CHECK_EQ(tested_families, static_cast<uint32_t>(cases.size()));

    test_vulkan_vertex_y_inversion_parity(backend);

    tex_bundle.Destroy(backend->GetDevice());
    backend->DestroyBuffer(ndc_vb_h);
    backend->DestroyBuffer(screen_vb_h);
    backend->DestroyRenderTarget(ds_handle);
    for (RenderHandle h : rt_handles)
        backend->DestroyRenderTarget(h);
    backend->Destroy();
    return xr_test::finish("shader_ab_oracle_test");
}
