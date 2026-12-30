// CTest `sdl_gpu_offscreen_test` (M5.A-6 #102):
// Verifies `xrRender_SDLGPU` on headless Mesa Lavapipe / Metal:
// - `SdlGpuHW` offscreen `SDL_VIDEODRIVER=offscreen` + `SDL_CreateGPUDevice` without a window,
//   cleanly tearing down SDL_INIT_VIDEO only when it initialized it;
// - `SetPrimaryAttributes` never setting `SDL_WINDOW_OPENGL`;
// - `ResolveDepthStencilFormatWithProbe` `D24S8 -> D32_FLOAT_S8_UINT -> D16_UNORM` fallback policy;
// - `SdlGpuShaderCache` `m_shader_fallback_allowed == false` (zero `stub_default` fallback);
// - `#version 450` VS + PS compiled via `xrShaderCompiler`, `std140` `XRayGlobalsVS`/`PS` UBOs,
//   2x2 RGBA8 texture, offscreen color + depth-stencil RTs, depth-tested textured draw,
//   PSO debug label `"<vs>+<ps>[<canonical>]"`, and exact pixel verification via `ReadbackFrame`.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "core/log.h"
#include "core/Animation/Bone.hpp"
#include "cdb/ISpatial.h"
#include "Include/xrRender/IRender.h"
#include "render/RenderBackendSdlGpu.hpp"
#include "render/backend_sdl_gpu/SdlGpuBackend.hpp"
#include "render/shader_compiler/ShaderCompiler.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace xray::render;
using namespace xray::render::shader_compiler;

namespace
{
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

struct MockProbeFlags
{
    bool d24_s8{};
    bool d32f_s8{};
};

bool mock_depth_probe(SDL_GPUTextureFormat fmt, void* ud)
{
    const auto* flags = static_cast<const MockProbeFlags*>(ud);
    if (fmt == SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT)
        return flags->d24_s8;
    if (fmt == SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT)
        return flags->d32f_s8;
    return false;
}

void test_depth_stencil_fallback_and_window_flags()
{
    MockProbeFlags both{true, true};
    CHECK_EQ(ResolveDepthStencilFormatWithProbe(RenderFormat::Depth24Stencil8, &mock_depth_probe, &both),
             SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT);

    MockProbeFlags metal_like{false, true};
    CHECK_EQ(ResolveDepthStencilFormatWithProbe(RenderFormat::Depth24Stencil8, &mock_depth_probe, &metal_like),
             SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT);

    MockProbeFlags minimal{false, false};
    CHECK_EQ(ResolveDepthStencilFormatWithProbe(RenderFormat::Depth24Stencil8, &mock_depth_probe, &minimal),
             SDL_GPU_TEXTUREFORMAT_D16_UNORM);

    CHECK_EQ(ResolveDepthStencilFormatWithProbe(RenderFormat::RGBA8, &mock_depth_probe, &minimal),
             SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    CHECK_EQ(ResolveDepthStencilFormatWithProbe(RenderFormat::RGBA16F, &mock_depth_probe, &minimal),
             SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
    CHECK_EQ(ResolveDepthStencilFormatWithProbe(RenderFormat::R32F, &mock_depth_probe, &minimal),
             SDL_GPU_TEXTUREFORMAT_R32_FLOAT);

    SdlGpuHW hw;
    uint32_t flags = static_cast<uint32_t>(SDL_WINDOW_OPENGL);
    hw.SetPrimaryAttributes(flags);
    CHECK_EQ(flags & static_cast<uint32_t>(SDL_WINDOW_OPENGL), 0u);
#if defined(XR_PLATFORM_APPLE)
    CHECK((flags & static_cast<uint32_t>(SDL_WINDOW_METAL)) != 0u);
    CHECK_EQ(flags & static_cast<uint32_t>(SDL_WINDOW_VULKAN), 0u);
#else
    CHECK((flags & static_cast<uint32_t>(SDL_WINDOW_VULKAN)) != 0u);
    CHECK_EQ(flags & static_cast<uint32_t>(SDL_WINDOW_METAL), 0u);
#endif
}

void test_module_and_video_ownership()
{
    RendererModule* mod = GetSdlGpuRendererModule();
    CHECK(mod != nullptr);
    CHECK(mod == render_sdlgpu::GetRendererModule());
    if (!mod)
        return;

    const auto& modes = mod->ObtainSupportedModes();
    CHECK_EQ(modes.size(), 1u);
    if (!modes.empty())
        CHECK_STR(modes[0].first, "renderer_sdl_gpu");
    CHECK(mod->CheckGameRequirements());
    mod->SetupEnv(RENDERER_SDL_GPU_MODE);

    const RendererModuleServices services = mod->GetServices();
    CHECK(services.render != nullptr);
    if (services.render)
    {
        CHECK_STR(services.render->getShaderPath(), "gpu\\");
        u32 flags = static_cast<u32>(SDL_WINDOW_OPENGL);
        services.render->ObtainRequiredWindowFlags(flags);
        CHECK_EQ(flags & static_cast<u32>(SDL_WINDOW_OPENGL), 0u);
    }

    IRenderBackend* mod_backend = mod->GetRenderBackend();
    CHECK(mod_backend != nullptr);
    if (mod_backend)
    {
        CHECK(mod_backend->GetKind() == RenderBackendKind::SdlGpu);
        CHECK_STR(mod_backend->GetName(), "renderer_sdl_gpu");
    }
    mod->ClearEnv();

    // Offscreen ownership: when SDL_INIT_VIDEO wasn't active, Create() initializes it and Destroy() shuts it down.
    const bool video_was_init = (SDL_WasInit(SDL_INIT_VIDEO) != 0);
    auto backend = CreateSdlGpuRenderBackend();
    auto* sdl_gpu = dynamic_cast<RenderBackendSdlGpu*>(backend.get());
    CHECK(sdl_gpu != nullptr);
    if (!sdl_gpu)
        return;

    RenderInitDesc desc{};
    desc.native_window = nullptr;
    desc.width = 32;
    desc.height = 32;
    if (!sdl_gpu->Create(desc))
    {
        std::cerr << "SDL_GPU Create failed (no Vulkan/Lavapipe ICD?): " << SDL_GetError() << "\n";
        CHECK(false);
        return;
    }

    CHECK(sdl_gpu->IsCreated());
    CHECK(sdl_gpu->GetDevice() != nullptr);
#if defined(XR_PLATFORM_APPLE)
    CHECK(sdl_gpu->GetHW().PreferredShaderFormat() == SDL_GPU_SHADERFORMAT_MSL);
    CHECK(sdl_gpu->GetHW().CompilerTargetFormat() == TargetFormat::MSL);
    CHECK_STR(sdl_gpu->GetHW().DriverName(), "metal");
#else
    CHECK(sdl_gpu->GetHW().PreferredShaderFormat() == SDL_GPU_SHADERFORMAT_SPIRV);
    CHECK(sdl_gpu->GetHW().CompilerTargetFormat() == TargetFormat::SPIRV);
#endif
    CHECK(!sdl_gpu->GetHW().HasClaimedWindow());
    CHECK_EQ(sdl_gpu->GetHW().OwnsVideoSubsystem(), !video_was_init);
    CHECK(SDL_WasInit(SDL_INIT_VIDEO) != 0);
    CHECK(sdl_gpu->GetDeviceState() == DeviceState::Normal);
    CHECK(sdl_gpu->ValidateContextAfterWake());
    CHECK(sdl_gpu->SupportsShaderHotReload());
    CHECK(sdl_gpu->CreateImGuiRender() == nullptr);

    const SDL_GPUTextureFormat live_ds = ResolveDepthStencilFormat(sdl_gpu->GetDevice(), RenderFormat::Depth24Stencil8);
    CHECK(live_ds == SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT || live_ds == SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT ||
          live_ds == SDL_GPU_TEXTUREFORMAT_D16_UNORM);

    sdl_gpu->Destroy();
    CHECK(!sdl_gpu->IsCreated());
    CHECK(sdl_gpu->GetDeviceState() == DeviceState::Lost);
    CHECK(!sdl_gpu->ValidateContextAfterWake());
    if (!video_was_init)
        CHECK_EQ(SDL_WasInit(SDL_INIT_VIDEO), 0u);
}

void test_shader_fallback_disallowed_and_textured_draw()
{
    auto backend = CreateSdlGpuRenderBackend();
    auto* sdl_gpu = dynamic_cast<RenderBackendSdlGpu*>(backend.get());
    CHECK(sdl_gpu != nullptr);
    if (!sdl_gpu)
        return;

    constexpr uint32_t kWidth = 64;
    constexpr uint32_t kHeight = 64;

    RenderInitDesc desc{};
    desc.native_window = nullptr;
    desc.width = kWidth;
    desc.height = kHeight;
    if (!sdl_gpu->Create(desc))
    {
        CHECK(false);
        return;
    }

    // 1. Verify m_shader_fallback_allowed == false: even if stub_default.ps exists, missing shaders fail.
    CHECK(!sdl_gpu->ShaderCache().IsFallbackAllowed());
    {
        xr_test::TempDir tmp("sdl_gpu_no_fallback");
        CHECK(tmp.ok());
        xr_test::WriteFile(tmp.path() / "stub_default.ps", R"(#version 450
layout(location = 0) out vec4 SV_Target0;
void main() { SV_Target0 = vec4(1.0, 0.0, 1.0, 1.0); }
)");
        VariantTable vt;
        std::string vt_err;
        CHECK(vt.LoadFromMemory("[variants]\nstub_default.ps = stub_default.ps\n", &vt_err));

        CompileOptions opts;
        opts.shader_root = tmp.path();
        opts.enable_disk_cache = false;
        sdl_gpu->ShaderCache().SetVariantTable(&vt);
        sdl_gpu->ShaderCache().SetBaseCompileOptions(opts);

        std::string err;
        const SdlGpuCompiledStage* missing =
            sdl_gpu->ShaderCache().GetOrCompileFile("missing_shader_xyz", ShaderStage::Pixel, nullptr, &err);
        CHECK(missing == nullptr);
        CHECK(!err.empty());

        const SdlGpuCompiledStage* present =
            sdl_gpu->ShaderCache().GetOrCompileFile("stub_default", ShaderStage::Pixel, nullptr, &err);
        CHECK(present != nullptr);

        sdl_gpu->ShaderCache().SetVariantTable(nullptr);
        sdl_gpu->ShaderCache().SetBaseCompileOptions(CompileOptions{});
    }

    // 2. Compile #version 450 VS + PS using std140 XRayGlobalsVS/PS UBOs + sampler2D
    const char* vs_src = R"(#version 450
layout(std140, set = 1, binding = 0) uniform XRayGlobalsVS
{
    vec4 pos_scale;
};
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 0) out vec2 v_uv;

void main()
{
    gl_Position = vec4(a_pos.xy * pos_scale.xy + pos_scale.zw, a_pos.z, 1.0);
    v_uv = a_uv;
}
)";

    const char* ps_src = R"(#version 450
layout(std140, set = 3, binding = 0) uniform XRayGlobalsPS
{
    vec4 color_tint;
};
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 SV_Target0;
layout(set = 2, binding = 0) uniform sampler2D s_tex;

void main()
{
    SV_Target0 = texture(s_tex, v_uv) * color_tint;
}
)";

    std::string shader_err;
    const SdlGpuCompiledStage* vs = sdl_gpu->ShaderCache().GetOrCompileSource(
        "offscreen_test.vs", vs_src, ShaderStage::Vertex, nullptr, &shader_err);
    CHECK(vs != nullptr);
    if (!vs)
        std::cerr << "VS compile error: " << shader_err << "\n";

    const SdlGpuCompiledStage* ps = sdl_gpu->ShaderCache().GetOrCompileSource("offscreen_test.ps", ps_src,
                                                                              ShaderStage::Pixel, nullptr, &shader_err);
    CHECK(ps != nullptr);
    if (!ps)
        std::cerr << "PS compile error: " << shader_err << "\n";

    if (!vs || !ps)
    {
        sdl_gpu->Destroy();
        return;
    }

    CHECK(vs->metadata.has_uniform_buffer);
    CHECK(ps->metadata.has_uniform_buffer);
    CHECK_EQ(ps->metadata.samplers.size(), size_t{1});

    // 3. Create 2x2 RGBA8 texture, offscreen color RT, depth-stencil RT, sampler, VB, and std140 UBOs
    RenderTextureDesc tex_desc{};
    tex_desc.width = 2;
    tex_desc.height = 2;
    tex_desc.format = RenderFormat::RGBA8;
    const RenderHandle tex_handle = sdl_gpu->CreateTexture(tex_desc);
    CHECK(tex_handle != INVALID_RENDER_HANDLE);

    // Texels (row-major, top-left origin):
    // (0,0) = Red, (1,0) = Green, (0,1) = Blue, (1,1) = White
    const std::array<uint8_t, 16> tex_pixels = {
        255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255,
    };
    CHECK(sdl_gpu->UploadTexture2D(tex_handle, 2, 2, tex_pixels.data(), static_cast<uint32_t>(tex_pixels.size())));

    RenderTextureDesc rt_color_desc{};
    rt_color_desc.width = kWidth;
    rt_color_desc.height = kHeight;
    rt_color_desc.format = RenderFormat::RGBA8;
    const RenderHandle color_rt = sdl_gpu->CreateRenderTarget(rt_color_desc);
    CHECK(color_rt != INVALID_RENDER_HANDLE);

    RenderTextureDesc rt_depth_desc{};
    rt_depth_desc.width = kWidth;
    rt_depth_desc.height = kHeight;
    rt_depth_desc.format = RenderFormat::Depth24Stencil8;
    const RenderHandle depth_rt = sdl_gpu->CreateRenderTarget(rt_depth_desc);
    CHECK(depth_rt != INVALID_RENDER_HANDLE);

    SDL_GPUSamplerCreateInfo smp_info{};
    smp_info.min_filter = SDL_GPU_FILTER_NEAREST;
    smp_info.mag_filter = SDL_GPU_FILTER_NEAREST;
    smp_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    smp_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    SDL_GPUSampler* sampler = sdl_gpu->CreateSampler(smp_info, "offscreen_nearest");
    CHECK(sampler != nullptr);

    struct Vertex
    {
        float x, y, z;
        float u, v;
    };
    const std::array<Vertex, 9> vertices = {{
        // Tri 0: fullscreen background at z = 0.5 -> samples (0,0) Red
        {-1.0f, -1.0f, 0.5f, 0.25f, 0.25f},
        {3.0f, -1.0f, 0.5f, 0.25f, 0.25f},
        {-1.0f, 3.0f, 0.5f, 0.25f, 0.25f},
        // Tri 1: center triangle at z = 0.8 (behind Tri 0 -> depth test must reject!) -> Green
        {-0.8f, -0.8f, 0.8f, 0.75f, 0.25f},
        {0.8f, -0.8f, 0.8f, 0.75f, 0.25f},
        {0.0f, 0.8f, 0.8f, 0.75f, 0.25f},
        // Tri 2: center triangle at z = 0.2 (in front of Tri 0 -> depth test passes!), scaled 0.5 -> White * tint
        {-1.0f, -1.0f, 0.2f, 0.75f, 0.75f},
        {1.0f, -1.0f, 0.2f, 0.75f, 0.75f},
        {0.0f, 1.0f, 0.2f, 0.75f, 0.75f},
    }};
    const RenderHandle vb = sdl_gpu->CreateBuffer(
        RenderBufferKind::Vertex, static_cast<uint32_t>(sizeof(Vertex) * vertices.size()), vertices.data());
    CHECK(vb != INVALID_RENDER_HANDLE);

    const std::array<float, 4> init_scale = {1.0f, 1.0f, 0.0f, 0.0f};
    const std::array<float, 4> init_tint = {1.0f, 1.0f, 1.0f, 1.0f};
    const RenderHandle vs_ubo = sdl_gpu->CreateBuffer(RenderBufferKind::Constant, 16, init_scale.data());
    const RenderHandle ps_ubo = sdl_gpu->CreateBuffer(RenderBufferKind::Constant, 16, init_tint.data());
    CHECK(vs_ubo != INVALID_RENDER_HANDLE);
    CHECK(ps_ubo != INVALID_RENDER_HANDLE);

    SDL_GPUTextureFormat color_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTextureFormat depth_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTexture* gpu_tex = sdl_gpu->GetGPUTexture(tex_handle);
    SDL_GPUTexture* gpu_color = sdl_gpu->GetGPUTexture(color_rt, &color_fmt);
    SDL_GPUTexture* gpu_depth = sdl_gpu->GetGPUTexture(depth_rt, &depth_fmt);
    SDL_GPUBuffer* gpu_vb = sdl_gpu->GetGPUBuffer(vb);
    CHECK(gpu_tex != nullptr && gpu_color != nullptr && gpu_depth != nullptr && gpu_vb != nullptr);

    SdlGpuPsoDesc pso_desc{};
    pso_desc.vertex_shader = vs;
    pso_desc.fragment_shader = ps;
    pso_desc.vertex_buffers.push_back(
        SDL_GPUVertexBufferDescription{0, static_cast<Uint32>(sizeof(Vertex)), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
    pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0});
    pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 12});
    pso_desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pso_desc.rasterizer_state = MakeDefaultRasterizerState();
    pso_desc.multisample_state = MakeDefaultMultisampleState();
    pso_desc.depth_stencil_state = MakeDefaultDepthStencilState(true, true);
    pso_desc.color_targets.push_back(MakeDefaultColorTargetDesc(color_fmt));
    pso_desc.depth_stencil_format = depth_fmt;
    pso_desc.has_depth_stencil_target = true;

    std::string pso_err;
    SDL_GPUGraphicsPipeline* pipeline = sdl_gpu->PsoCache().GetOrCreate(pso_desc, &pso_err);
    CHECK(pipeline != nullptr);
    if (!pipeline)
    {
        std::cerr << "PSO create error: " << pso_err << "\n";
        sdl_gpu->Destroy();
        return;
    }
    CHECK_STR(sdl_gpu->PsoCache().GetDebugLabel(pipeline),
              "offscreen_test.vs+offscreen_test.ps[offscreen_test.vs|offscreen_test.ps]");
    // Verify PSO cache hit on identical descriptor
    CHECK(sdl_gpu->PsoCache().GetOrCreate(pso_desc, &pso_err) == pipeline);
    CHECK_EQ(sdl_gpu->PsoCache().CachedPipelineCount(), size_t{1});

    // 4. Execute depth-tested textured draw pass
    CHECK(sdl_gpu->BeginFrame());
    SDL_GPUCommandBuffer* cmd = sdl_gpu->CurrentCommandBuffer();
    CHECK(cmd != nullptr);

    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = gpu_color;
    color_target.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
    color_target.load_op = SDL_GPU_LOADOP_CLEAR;
    color_target.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depth_target{};
    depth_target.texture = gpu_depth;
    depth_target.clear_depth = 1.0f;
    depth_target.clear_stencil = 0;
    depth_target.load_op = SDL_GPU_LOADOP_CLEAR;
    depth_target.store_op = SDL_GPU_STOREOP_STORE;
    depth_target.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
    depth_target.stencil_store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1, &depth_target);
    CHECK(pass != nullptr);
    if (pass)
    {
        const SDL_GPUViewport viewport{0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight), 0.0f, 1.0f};
        const SDL_Rect scissor{0, 0, static_cast<int>(kWidth), static_cast<int>(kHeight)};
        SDL_SetGPUViewport(pass, &viewport);
        SDL_SetGPUScissor(pass, &scissor);
        SDL_BindGPUGraphicsPipeline(pass, pipeline);

        const SDL_GPUBufferBinding vb_bind{gpu_vb, 0};
        SDL_BindGPUVertexBuffers(pass, 0, &vb_bind, 1);

        const SDL_GPUTextureSamplerBinding smp_bind{gpu_tex, sampler};
        SDL_BindGPUFragmentSamplers(pass, 0, &smp_bind, 1);

        // Draw 0: full-RT Red at z=0.5
        SDL_PushGPUVertexUniformData(cmd, 0, sdl_gpu->GetConstantBufferData(vs_ubo), 16);
        SDL_PushGPUFragmentUniformData(cmd, 0, sdl_gpu->GetConstantBufferData(ps_ubo), 16);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);

        // Draw 1: Green at z=0.8 (must be rejected by LESS depth test)
        SDL_DrawGPUPrimitives(pass, 3, 1, 3, 0);

        // Draw 2: White * (1.0, 0.5, 1.0, 1.0) scaled to [-0.5, 0.5] at z=0.2 (must overwrite center!)
        const std::array<float, 4> half_scale = {0.5f, 0.5f, 0.0f, 0.0f};
        const std::array<float, 4> half_green_tint = {1.0f, 0.5f, 1.0f, 1.0f};
        CHECK(sdl_gpu->UpdateBuffer(vs_ubo, 0, 16, half_scale.data()));
        CHECK(sdl_gpu->UpdateBuffer(ps_ubo, 0, 16, half_green_tint.data()));
        SDL_PushGPUVertexUniformData(cmd, 0, sdl_gpu->GetConstantBufferData(vs_ubo), 16);
        SDL_PushGPUFragmentUniformData(cmd, 0, sdl_gpu->GetConstantBufferData(ps_ubo), 16);
        SDL_DrawGPUPrimitives(pass, 3, 1, 6, 0);

        SDL_EndGPURenderPass(pass);
    }
    sdl_gpu->EndFrame();

    // 5. ReadbackFrame and verify exact pixel colors
    std::vector<uint8_t> rgba;
    CHECK(sdl_gpu->ReadbackFrame(color_rt, kWidth, kHeight, rgba));
    CHECK_EQ(rgba.size(), static_cast<size_t>(kWidth) * kHeight * 4u);
    if (rgba.size() == static_cast<size_t>(kWidth) * kHeight * 4u)
    {
        const auto pixel_at = [&](uint32_t x, uint32_t y) -> std::array<uint8_t, 4>
        {
            const size_t idx = (static_cast<size_t>(y) * kWidth + x) * 4u;
            return {rgba[idx + 0], rgba[idx + 1], rgba[idx + 2], rgba[idx + 3]};
        };

        // Corner (2, 2): outside scaled [-0.5, 0.5] Tri 2, covered by Tri 0 -> Red (255, 0, 0, 255)
        const auto corner = pixel_at(2, 2);
        CHECK_EQ(corner[0], uint8_t{255});
        CHECK_EQ(corner[1], uint8_t{0});
        CHECK_EQ(corner[2], uint8_t{0});
        CHECK_EQ(corner[3], uint8_t{255});

        // Center (32, 32): Tri 1 (Green at z=0.8) rejected, Tri 2 (White * tint at z=0.2) accepted -> (255, 128+-1,
        // 255, 255)
        const auto center = pixel_at(kWidth / 2, kHeight / 2);
        CHECK_EQ(center[0], uint8_t{255});
        CHECK(std::abs(static_cast<int>(center[1]) - 128) <= 1);
        CHECK_EQ(center[2], uint8_t{255});
        CHECK_EQ(center[3], uint8_t{255});
    }

    // 6. Verify Clear() + backbuffer ReadbackFrame + Reset() + RequestShaderReload()
    CHECK(sdl_gpu->BeginFrame());
    RenderClearDesc clear_desc{};
    clear_desc.color = Fcolor{0.0f, 0.0f, 1.0f, 1.0f};
    sdl_gpu->Clear(clear_desc);
    sdl_gpu->EndFrame();

    uint32_t rb_w = 0;
    uint32_t rb_h = 0;
    std::vector<uint8_t> bb_rgba;
    CHECK(sdl_gpu->ReadbackFrame(rb_w, rb_h, bb_rgba));
    CHECK_EQ(rb_w, kWidth);
    CHECK_EQ(rb_h, kHeight);
    if (bb_rgba.size() >= 4u)
    {
        CHECK_EQ(bb_rgba[0], uint8_t{0});
        CHECK_EQ(bb_rgba[1], uint8_t{0});
        CHECK_EQ(bb_rgba[2], uint8_t{255});
        CHECK_EQ(bb_rgba[3], uint8_t{255});
    }

    CHECK(sdl_gpu->Reset(32, 32));
    CHECK(sdl_gpu->RequestShaderReload());
    CHECK_EQ(sdl_gpu->ShaderCache().CachedShaderCount(), size_t{0});
    CHECK_EQ(sdl_gpu->PsoCache().CachedPipelineCount(), size_t{0});

    sdl_gpu->DestroySampler(sampler);
    sdl_gpu->DestroyBuffer(ps_ubo);
    sdl_gpu->DestroyBuffer(vs_ubo);
    sdl_gpu->DestroyBuffer(vb);
    sdl_gpu->DestroyRenderTarget(depth_rt);
    sdl_gpu->DestroyRenderTarget(color_rt);
    sdl_gpu->DestroyTexture(tex_handle);
    sdl_gpu->Destroy();
}

void test_small_and_bcn_mip_texture_uploads()
{
    auto backend = CreateSdlGpuRenderBackend();
    auto* sdl_gpu = dynamic_cast<RenderBackendSdlGpu*>(backend.get());
    CHECK(sdl_gpu != nullptr);
    if (!sdl_gpu)
        return;

    RenderInitDesc desc{};
    desc.native_window = nullptr;
    desc.width = 16;
    desc.height = 16;
    if (!sdl_gpu->Create(desc))
    {
        CHECK(false);
        return;
    }

    SDL_GPUDevice* dev = sdl_gpu->GetDevice();
    auto& tape = sdl_gpu->CommandTape();

    auto make_1x1_tex = [&](SDL_GPUTextureFormat fmt) -> SDL_GPUTexture*
    {
        if (!SDL_GPUTextureSupportsFormat(dev, fmt, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER))
            return nullptr;
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = fmt;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = 1;
        ci.height = 1;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        return SDL_CreateGPUTexture(dev, &ci);
    };

    // 1x1 R8 (1 byte) and 1x1 R8G8 (2 bytes): must pad transfer buffer >= 4 bytes.
    SDL_GPUTexture* tex_r8 = make_1x1_tex(SDL_GPU_TEXTUREFORMAT_R8_UNORM);
    SDL_GPUTexture* tex_r8g8 = make_1x1_tex(SDL_GPU_TEXTUREFORMAT_R8G8_UNORM);
    const uint8_t px1 = 0xAAu;
    const std::array<uint8_t, 2> px2 = {0x55u, 0xCCu};
    if (tex_r8)
        tape.QueueTextureUpload(tex_r8, 1, 1, 1, 0, 0, &px1, 1, false);
    if (tex_r8g8)
        tape.QueueTextureUpload(tex_r8g8, 1, 1, 1, 0, 0, px2.data(), 2, false);

    // 4x4 mipmapped BC1 texture down to 1x1 mip (8 bytes per mip block) via immediate + frame flush.
    SDL_GPUTexture* tex_bc1 = nullptr;
    if (SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM, SDL_GPU_TEXTURETYPE_2D,
                                     SDL_GPU_TEXTUREUSAGE_SAMPLER))
    {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = 4;
        ci.height = 4;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 3; // 4x4, 2x2, 1x1
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        tex_bc1 = SDL_CreateGPUTexture(dev, &ci);
        CHECK(tex_bc1 != nullptr);
        if (tex_bc1)
        {
            const std::array<uint8_t, 8> bc1_block{0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
            tape.QueueTextureUpload(tex_bc1, 4, 4, 1, 0, 0, bc1_block.data(), 8, false);
            tape.QueueTextureUpload(tex_bc1, 2, 2, 1, 1, 0, bc1_block.data(), 8, false);
            tape.QueueTextureUpload(tex_bc1, 1, 1, 1, 2, 0, bc1_block.data(), 8, false);
        }
    }

    CHECK(sdl_gpu->BeginFrame());
    if (tex_r8)
        tape.QueueTextureUpload(tex_r8, 1, 1, 1, 0, 0, &px1, 1, false);
    if (tex_r8g8)
        tape.QueueTextureUpload(tex_r8g8, 1, 1, 1, 0, 0, px2.data(), 2, false);
    if (tex_bc1)
    {
        const std::array<uint8_t, 8> bc1_block{0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        tape.QueueTextureUpload(tex_bc1, 4, 4, 1, 0, 0, bc1_block.data(), 8, false);
        tape.QueueTextureUpload(tex_bc1, 2, 2, 1, 1, 0, bc1_block.data(), 8, false);
        tape.QueueTextureUpload(tex_bc1, 1, 1, 1, 2, 0, bc1_block.data(), 8, false);
    }
    sdl_gpu->EndFrame();

    SDL_WaitForGPUIdle(dev);
    if (tex_bc1)
        SDL_ReleaseGPUTexture(dev, tex_bc1);
    if (tex_r8g8)
        SDL_ReleaseGPUTexture(dev, tex_r8g8);
    if (tex_r8)
        SDL_ReleaseGPUTexture(dev, tex_r8);

    sdl_gpu->Destroy();
}

void test_resource_member_alignment()
{
    CHECK(xray::render::render_sdlgpu::VerifyResourceMemberAlignment());

    // Regression: vertBoned3W packs P at +2 mod 4 (offset 6 after u16 m[3]); copy via memcpy
    // from unaligned packed buffers before forming Fvector references (FSkinned.cpp UBSan).
    static_assert((offsetof(vertBoned3W, P) % alignof(Fvector)) == 2);
    alignas(4) std::array<uint8_t, sizeof(vertBoned3W) + 2> raw{};
    const auto write_field = [&](size_t off, const auto& val) { std::memcpy(raw.data() + 2 + off, &val, sizeof(val)); };
    const Fvector expected_p{1.25f, -2.5f, 3.75f};
    const float expected_w0 = 0.625f;
    write_field(offsetof(vertBoned3W, P), expected_p);
    write_field(offsetof(vertBoned3W, w), expected_w0);

    Fvector read_p{};
    float read_w0 = 0.0f;
    std::memcpy(&read_p, raw.data() + 2 + offsetof(vertBoned3W, P), sizeof(read_p));
    std::memcpy(&read_w0, raw.data() + 2 + offsetof(vertBoned3W, w), sizeof(read_w0));
    CHECK_NEAR(read_p.x, expected_p.x, 1e-6f);
    CHECK_NEAR(read_p.y, expected_p.y, 1e-6f);
    CHECK_NEAR(read_p.z, expected_p.z, 1e-6f);
    CHECK_NEAR(read_w0, expected_w0, 1e-6f);

    // Regression: .ogf chunks can start at odd byte offsets (+1 mod 2); copy vertBoned1W via
    // memcpy into an aligned local before reading fields (SkeletonX::_Load UBSan).
    alignas(4) std::array<uint8_t, sizeof(vertBoned1W) + 1> raw1w{};
    alignas(4) vertBoned1W src1w{};
    src1w.P = Fvector{0.5f, 1.5f, -2.25f};
    src1w.u = 0.25f;
    src1w.v = 0.75f;
    src1w.matrix = 7u;
    std::memcpy(raw1w.data() + 1, &src1w, sizeof(src1w));

    alignas(4) vertBoned1W dst1w{};
    std::memcpy(&dst1w, raw1w.data() + 1, sizeof(dst1w));
    CHECK_NEAR(dst1w.P.x, 0.5f, 1e-6f);
    CHECK_NEAR(dst1w.P.y, 1.5f, 1e-6f);
    CHECK_NEAR(dst1w.P.z, -2.25f, 1e-6f);
    CHECK_NEAR(dst1w.u, 0.25f, 1e-6f);
    CHECK_NEAR(dst1w.v, 0.75f, 1e-6f);
    CHECK_EQ(dst1w.matrix, 7u);

    // Regression (r__dsgraph_build.cpp:846): SpatialData is #pragma pack(push, 4), placing
    // sector_id at a 4-byte-aligned offset; copying fields by value avoids UBSan misaligned ref binding.
    static_assert(alignof(SpatialData) == 4u);
    if constexpr (sizeof(IRender_Sector::sector_id_t) == 8u)
        static_assert((offsetof(SpatialData, sector_id) % 8u) == 4u);

    alignas(8) SpatialData sd{};
    sd.type = STYPE_RENDERABLE;
    sd.sector_id = 42u;
    const SpatialData& data = sd;
    const u32 type = data.type;
    const IRender_Sector::sector_id_t sector_id = data.sector_id;
    CHECK_EQ(type, static_cast<u32>(STYPE_RENDERABLE));
    CHECK_EQ(sector_id, IRender_Sector::sector_id_t{42u});
}

void test_viewport_and_scissor_clamping_debug_device()
{
    // 1. Unit checks for ClampDrawRectsToTarget on oversized / shifted / out-of-bounds viewports & scissors.
    {
        SdlGpuDrawRecord dc{};
        dc.viewport = SDL_GPUViewport{0.0f, 0.0f, 1280.0f, 720.0f, 0.0f, 1.0f};
        dc.has_scissor = true;
        dc.scissor = SDL_Rect{0, 0, 1280, 720};
        CHECK(ClampDrawRectsToTarget(dc, 64u, 64u));
        CHECK_NEAR(dc.viewport.x, 0.0f, 1e-6f);
        CHECK_NEAR(dc.viewport.y, 0.0f, 1e-6f);
        CHECK_NEAR(dc.viewport.w, 64.0f, 1e-6f);
        CHECK_NEAR(dc.viewport.h, 64.0f, 1e-6f);
        CHECK_EQ(dc.scissor.x, 0);
        CHECK_EQ(dc.scissor.y, 0);
        CHECK_EQ(dc.scissor.w, 64);
        CHECK_EQ(dc.scissor.h, 64);

        dc.viewport = SDL_GPUViewport{0.0f, 0.0f, 1280.0f, 720.0f, 0.0f, 1.0f};
        dc.scissor = SDL_Rect{-8, -8, 500, 500};
        CHECK(ClampDrawRectsToTarget(dc, 1u, 1u));
        CHECK_NEAR(dc.viewport.w, 1.0f, 1e-6f);
        CHECK_NEAR(dc.viewport.h, 1.0f, 1e-6f);
        CHECK_EQ(dc.scissor.x, 0);
        CHECK_EQ(dc.scissor.y, 0);
        CHECK_EQ(dc.scissor.w, 1);
        CHECK_EQ(dc.scissor.h, 1);

        dc.viewport = SDL_GPUViewport{-10.0f, -20.0f, 40.0f, 50.0f, 0.0f, 1.0f};
        dc.has_scissor = false;
        CHECK(ClampDrawRectsToTarget(dc, 64u, 64u));
        CHECK_NEAR(dc.viewport.x, 0.0f, 1e-6f);
        CHECK_NEAR(dc.viewport.y, 0.0f, 1e-6f);
        CHECK_NEAR(dc.viewport.w, 30.0f, 1e-6f);
        CHECK_NEAR(dc.viewport.h, 30.0f, 1e-6f);

        dc.viewport = SDL_GPUViewport{100.0f, 0.0f, 50.0f, 50.0f, 0.0f, 1.0f};
        CHECK(!ClampDrawRectsToTarget(dc, 64u, 64u));

        dc.viewport = SDL_GPUViewport{0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 1.0f};
        dc.has_scissor = true;
        dc.scissor = SDL_Rect{64, 0, 10, 10};
        CHECK(!ClampDrawRectsToTarget(dc, 64u, 64u));
    }

    // 2. Live SDL_GPUDevice with debug_mode = true (matches hal qa SDL_SetGPUViewport_REAL validation):
    //    record oversized 1280x720 viewports/scissors onto 64x64 and 1x1 targets via SdlGpuCommandTape.
    SdlGpuHW hw;
    if (!hw.CreateDevice(nullptr, true))
    {
        CHECK(false);
        return;
    }
    SDL_GPUDevice* dev = hw.GpuDevice();
    CHECK(dev != nullptr);
    if (!dev)
        return;

    SdlGpuCommandTape tape;
    tape.Initialize(dev);

    SdlGpuShaderCache shader_cache;
    shader_cache.Initialize(dev, hw.CompilerTargetFormat());

    SdlGpuPsoCache pso_cache;
    pso_cache.Initialize(dev);

    const char* vs_src = R"(#version 450
layout(location = 0) in vec2 a_pos;
void main()
{
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)";
    const char* ps_src = R"(#version 450
layout(location = 0) out vec4 SV_Target0;
void main()
{
    SV_Target0 = vec4(0.0, 1.0, 0.0, 1.0);
}
)";
    std::string err;
    const SdlGpuCompiledStage* vs = nullptr;
    const SdlGpuCompiledStage* ps = nullptr;
#if !defined(_WIN32)
    xr::test::TempDir vk_capture_dir("vk_val_cap");
    const std::filesystem::path vk_cap_path = vk_capture_dir.path() / "vk_validation.log";
    const int saved_stdout = ::dup(STDOUT_FILENO);
    const int saved_stderr = ::dup(STDERR_FILENO);
    const int cap_fd = ::open(vk_cap_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (saved_stdout >= 0 && saved_stderr >= 0 && cap_fd >= 0)
    {
        std::fflush(stdout);
        std::fflush(stderr);
        ::dup2(cap_fd, STDOUT_FILENO);
        ::dup2(cap_fd, STDERR_FILENO);
    }
    vs = shader_cache.GetOrCompileSource("vp_clamp_test.vs", vs_src, ShaderStage::Vertex, nullptr, &err);
    ps = shader_cache.GetOrCompileSource("vp_clamp_test.ps", ps_src, ShaderStage::Pixel, nullptr, &err);
    std::fflush(stdout);
    std::fflush(stderr);
    if (saved_stdout >= 0)
    {
        ::dup2(saved_stdout, STDOUT_FILENO);
        ::close(saved_stdout);
    }
    if (saved_stderr >= 0)
    {
        ::dup2(saved_stderr, STDERR_FILENO);
        ::close(saved_stderr);
    }
    if (cap_fd >= 0)
        ::close(cap_fd);
    std::string vk_val_out;
    {
        std::ifstream ifs(vk_cap_path);
        vk_val_out.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
    }
    if (!vk_val_out.empty())
        std::fwrite(vk_val_out.data(), 1, vk_val_out.size(), stderr);
    CHECK(vk_val_out.find("VUID-") == std::string::npos);
    CHECK(vk_val_out.find("Validation Error:") == std::string::npos);
#else
    vs = shader_cache.GetOrCompileSource("vp_clamp_test.vs", vs_src, ShaderStage::Vertex, nullptr, &err);
    ps = shader_cache.GetOrCompileSource("vp_clamp_test.ps", ps_src, ShaderStage::Pixel, nullptr, &err);
#endif
    CHECK(vs != nullptr && ps != nullptr);

    auto make_rt = [&](uint32_t w, uint32_t h) -> SDL_GPUTexture*
    {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = w;
        ci.height = h;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        return SDL_CreateGPUTexture(dev, &ci);
    };

    SDL_GPUTexture* rt64 = make_rt(64, 64);
    SDL_GPUTexture* rt1 = make_rt(1, 1);
    CHECK(rt64 != nullptr && rt1 != nullptr);

    struct Pos2
    {
        float x, y;
    };
    const std::array<Pos2, 3> tri = {{{-1.0f, -1.0f}, {3.0f, -1.0f}, {-1.0f, 3.0f}}};
    SDL_GPUBufferCreateInfo vb_ci{};
    vb_ci.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vb_ci.size = static_cast<uint32_t>(sizeof(tri));
    SDL_GPUBuffer* vb = SDL_CreateGPUBuffer(dev, &vb_ci);
    CHECK(vb != nullptr);

    SDL_GPUGraphicsPipeline* pso = nullptr;
    if (vs && ps)
    {
        SdlGpuPsoDesc pso_desc{};
        pso_desc.vertex_shader = vs;
        pso_desc.fragment_shader = ps;
        pso_desc.vertex_buffers.push_back(
            SDL_GPUVertexBufferDescription{0, static_cast<Uint32>(sizeof(Pos2)), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
        pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0});
        pso_desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pso_desc.rasterizer_state = MakeDefaultRasterizerState();
        pso_desc.multisample_state = MakeDefaultMultisampleState();
        pso_desc.depth_stencil_state = MakeDefaultDepthStencilState(false, false);
        pso_desc.color_targets.push_back(MakeDefaultColorTargetDesc(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));
        pso = pso_cache.GetOrCreate(pso_desc, &err);
        CHECK(pso != nullptr);
    }

    if (rt64 && rt1 && vb && pso)
    {
        tape.BeginFrame();
        tape.QueueBufferUpload(vb, 0, tri.data(), static_cast<uint32_t>(sizeof(tri)), false);

        SdlGpuPassTargetKey key64{};
        key64.color[0] = rt64;
        key64.target_w = 64;
        key64.target_h = 64;
        tape.RecordClearRT(rt64, SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f});

        SdlGpuDrawRecord dc64{};
        dc64.pipeline = pso;
        dc64.viewport = SDL_GPUViewport{0.0f, 0.0f, 1280.0f, 720.0f, 0.0f, 1.0f};
        dc64.vb = vb;
        dc64.vertex_count = 3;
        tape.RecordDraw(key64, dc64, nullptr, 0, false, nullptr, 0, false, nullptr, 0, nullptr, 0);

        SdlGpuPassTargetKey key1{};
        key1.color[0] = rt1;
        key1.target_w = 1;
        key1.target_h = 1;
        tape.RecordClearRT(rt1, SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f});

        SdlGpuDrawRecord dc1{};
        dc1.pipeline = pso;
        dc1.viewport = SDL_GPUViewport{0.0f, 0.0f, 1280.0f, 720.0f, 0.0f, 1.0f};
        dc1.has_scissor = true;
        dc1.scissor = SDL_Rect{0, 0, 1280, 720};
        dc1.vb = vb;
        dc1.vertex_count = 3;
        tape.RecordDraw(key1, dc1, nullptr, 0, false, nullptr, 0, false, nullptr, 0, nullptr, 0);

        CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));

        // Read back the 1x1 RT to verify the clamped draw rendered green (0, 255, 0, 255).
        SDL_GPUTransferBufferCreateInfo tb_ci{};
        tb_ci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        tb_ci.size = 4;
        SDL_GPUTransferBuffer* dl_tb = SDL_CreateGPUTransferBuffer(dev, &tb_ci);
        CHECK(dl_tb != nullptr);
        if (dl_tb)
        {
            SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
            CHECK(cmd != nullptr);
            if (cmd)
            {
                SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
                if (cp)
                {
                    SDL_GPUTextureRegion src{};
                    src.texture = rt1;
                    src.w = 1;
                    src.h = 1;
                    src.d = 1;
                    SDL_GPUTextureTransferInfo dst{};
                    dst.transfer_buffer = dl_tb;
                    SDL_DownloadFromGPUTexture(cp, &src, &dst);
                    SDL_EndGPUCopyPass(cp);
                }
                SDL_SubmitGPUCommandBuffer(cmd);
            }
            SDL_WaitForGPUIdle(dev);
            const auto* px = static_cast<const uint8_t*>(SDL_MapGPUTransferBuffer(dev, dl_tb, false));
            CHECK(px != nullptr);
            if (px)
            {
                CHECK_EQ(px[0], uint8_t{0});
                CHECK_EQ(px[1], uint8_t{255});
                CHECK_EQ(px[2], uint8_t{0});
                CHECK_EQ(px[3], uint8_t{255});
                SDL_UnmapGPUTransferBuffer(dev, dl_tb);
            }
            SDL_ReleaseGPUTransferBuffer(dev, dl_tb);
        }
    }

    SDL_WaitForGPUIdle(dev);
    if (vb)
        SDL_ReleaseGPUBuffer(dev, vb);
    if (rt1)
        SDL_ReleaseGPUTexture(dev, rt1);
    if (rt64)
        SDL_ReleaseGPUTexture(dev, rt64);

    pso_cache.Shutdown();
    shader_cache.Shutdown();
    tape.Shutdown();
    hw.DestroyDevice();
}
std::filesystem::path locate_gpu_shader_root()
{
    std::error_code ec;
    const std::vector<std::filesystem::path> seeds = {
        std::filesystem::path(__FILE__).parent_path(),
        std::filesystem::current_path(ec),
    };
    for (const auto& seed : seeds)
    {
        std::filesystem::path cur = seed;
        for (int depth = 0; depth < 8 && !cur.empty(); ++depth)
        {
            const std::filesystem::path candidate = cur / "res" / "gamedata" / "shaders" / "gpu";
            if (std::filesystem::is_regular_file(candidate / "variants.ltx", ec))
                return candidate;
            cur = cur.parent_path();
        }
    }
    return {};
}

void test_screen_res_refresh_and_luminance_8x8_fill()
{
    CHECK(xray::render::render_sdlgpu::VerifyScreenResRefreshOnRtSwitch());

    const std::filesystem::path shader_root = locate_gpu_shader_root();
    CHECK(!shader_root.empty());
    if (shader_root.empty())
        return;

    auto backend = CreateSdlGpuRenderBackend();
    auto* sdl_gpu = dynamic_cast<RenderBackendSdlGpu*>(backend.get());
    CHECK(sdl_gpu != nullptr);
    if (!sdl_gpu)
        return;

    RenderInitDesc desc{};
    desc.native_window = nullptr;
    desc.width = 8;
    desc.height = 8;
    if (!sdl_gpu->Create(desc))
    {
        CHECK(false);
        return;
    }

    VariantTable vt;
    std::string vt_err;
    CHECK(vt.LoadFromFile(shader_root / "variants.ltx", &vt_err));

    CompileOptions copts;
    copts.shader_root = shader_root;
    copts.enable_disk_cache = false;
    copts.global_defines = {
        MacroDefine{"SMAP_size", "1024.0", false},     MacroDefine{"SSAO_QUALITY", "0", false},
        MacroDefine{"SUN_SHAFTS_QUALITY", "0", false}, MacroDefine{"SSR_QUALITY", "0", false},
        MacroDefine{"SUN_QUALITY", "0", false},        MacroDefine{"MSAA_SAMPLES", "0", false},
        MacroDefine{"SSAO_OPT_DATA", "0", false},
    };
    sdl_gpu->ShaderCache().SetVariantTable(&vt);
    sdl_gpu->ShaderCache().SetBaseCompileOptions(copts);

    std::string err;
    const SdlGpuCompiledStage* vs =
        sdl_gpu->ShaderCache().GetOrCompileFile("stub_notransform_filter", ShaderStage::Vertex, nullptr, &err);
    const SdlGpuCompiledStage* ps =
        sdl_gpu->ShaderCache().GetOrCompileFile("bloom_luminance_2", ShaderStage::Pixel, nullptr, &err);
    CHECK(vs != nullptr && ps != nullptr);
    if (!vs || !ps)
    {
        sdl_gpu->ShaderCache().SetVariantTable(nullptr);
        sdl_gpu->Destroy();
        return;
    }

    RenderTextureDesc tex_desc{};
    tex_desc.width = 1;
    tex_desc.height = 1;
    tex_desc.format = RenderFormat::RGBA8;
    const RenderHandle src_tex = sdl_gpu->CreateTexture(tex_desc);
    const std::array<uint8_t, 4> white = {255, 255, 255, 255};
    CHECK(src_tex != INVALID_RENDER_HANDLE);
    CHECK(sdl_gpu->UploadTexture2D(src_tex, 1, 1, white.data(), 4));

    RenderTextureDesc rt_desc{};
    rt_desc.width = 8;
    rt_desc.height = 8;
    rt_desc.format = RenderFormat::RGBA8;
    const RenderHandle rt8 = sdl_gpu->CreateRenderTarget(rt_desc);
    CHECK(rt8 != INVALID_RENDER_HANDLE);

    SDL_GPUSamplerCreateInfo smp_ci{};
    smp_ci.min_filter = SDL_GPU_FILTER_LINEAR;
    smp_ci.mag_filter = SDL_GPU_FILTER_LINEAR;
    smp_ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    smp_ci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_ci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    SDL_GPUSampler* smp = sdl_gpu->CreateSampler(smp_ci, "lum_8x8_smp");
    CHECK(smp != nullptr);

    struct FilterVert
    {
        float p[4];
        float uv[8][4];
    };
    auto make_fv = [](float x, float y) -> FilterVert
    {
        FilterVert v{};
        v.p[0] = x;
        v.p[1] = y;
        v.p[2] = 0.0f;
        v.p[3] = 1.0f;
        for (int i = 0; i < 8; ++i)
        {
            v.uv[i][0] = 0.5f;
            v.uv[i][1] = 0.5f;
            v.uv[i][2] = 0.5f;
            v.uv[i][3] = 0.5f;
        }
        return v;
    };
    // stub_notransform_filter.vs adds +0.5 before scaling by screen_res.zw * 2.0 - 1.0.
    // Using [-0.5, 7.5] maps vertices to exact [-1, +1] NDC so llvmpipe does not drop row 0 on y = 0.5 boundary.
    const std::array<FilterVert, 4> quad = {{
        make_fv(-0.5f, -0.5f),
        make_fv(-0.5f, 7.5f),
        make_fv(7.5f, -0.5f),
        make_fv(7.5f, 7.5f),
    }};
    const std::array<uint16_t, 6> idx = {{0, 1, 2, 2, 1, 3}};

    const RenderHandle vb =
        sdl_gpu->CreateBuffer(RenderBufferKind::Vertex, static_cast<uint32_t>(sizeof(quad)), quad.data());
    const RenderHandle ib =
        sdl_gpu->CreateBuffer(RenderBufferKind::Index, static_cast<uint32_t>(sizeof(idx)), idx.data());
    CHECK(vb != INVALID_RENDER_HANDLE && ib != INVALID_RENDER_HANDLE);

    std::vector<uint8_t> vs_ubo(vs->metadata.uniform_buffer.byte_size, 0);
    bool wrote_screen_res = false;
    for (const auto& c : vs->metadata.uniform_buffer.constants)
    {
        if (c.name == "screen_res" && c.offset + 16 <= vs_ubo.size())
        {
            const float sr[4] = {8.0f, 8.0f, 0.125f, 0.125f};
            std::memcpy(vs_ubo.data() + c.offset, sr, sizeof(sr));
            wrote_screen_res = true;
        }
    }
    CHECK(wrote_screen_res);

    SDL_GPUTextureFormat rt_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTexture* gpu_rt8 = sdl_gpu->GetGPUTexture(rt8, &rt_fmt);
    SDL_GPUTexture* gpu_src = sdl_gpu->GetGPUTexture(src_tex);
    SDL_GPUBuffer* gpu_vb = sdl_gpu->GetGPUBuffer(vb);
    SDL_GPUBuffer* gpu_ib = sdl_gpu->GetGPUBuffer(ib);

    SdlGpuPsoDesc pso_desc{};
    pso_desc.vertex_shader = vs;
    pso_desc.fragment_shader = ps;
    pso_desc.vertex_buffers.push_back(
        SDL_GPUVertexBufferDescription{0, static_cast<Uint32>(sizeof(FilterVert)), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
    pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0});
    for (uint32_t i = 0; i < 8; ++i)
    {
        pso_desc.vertex_attributes.push_back(
            SDL_GPUVertexAttribute{8u + i, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 16u + i * 16u});
    }
    pso_desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pso_desc.rasterizer_state = MakeDefaultRasterizerState();
    pso_desc.multisample_state = MakeDefaultMultisampleState();
    pso_desc.depth_stencil_state = MakeDefaultDepthStencilState(false, false);
    pso_desc.color_targets.push_back(MakeDefaultColorTargetDesc(rt_fmt));
    SDL_GPUGraphicsPipeline* pso = sdl_gpu->PsoCache().GetOrCreate(pso_desc, &err);
    CHECK(pso != nullptr);

    if (gpu_rt8 && gpu_src && gpu_vb && gpu_ib && smp && pso)
    {
        auto& tape = sdl_gpu->CommandTape();
        tape.BeginFrame();

        SdlGpuPassTargetKey key{};
        key.color[0] = gpu_rt8;
        key.target_w = 8;
        key.target_h = 8;
        tape.RecordClearRT(gpu_rt8, SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f});

        SdlGpuDrawRecord dc{};
        dc.pipeline = pso;
        dc.viewport = SDL_GPUViewport{0.0f, 0.0f, 8.0f, 8.0f, 0.0f, 1.0f};
        dc.vb = gpu_vb;
        dc.ib = gpu_ib;
        dc.indexed = true;
        dc.index_count = 6;

        std::vector<SDL_GPUTextureSamplerBinding> ps_samplers(ps->metadata.samplers.size());
        for (const auto& sdesc : ps->metadata.samplers)
            ps_samplers[sdesc.slot] = SDL_GPUTextureSamplerBinding{gpu_src, smp};

        tape.RecordDraw(key, dc, vs_ubo.data(), static_cast<uint32_t>(vs_ubo.size()), true, nullptr, 0, false, nullptr,
                        0, ps_samplers.data(), static_cast<uint32_t>(ps_samplers.size()));
        CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));

        std::vector<uint8_t> rgba;
        CHECK(sdl_gpu->ReadbackFrame(rt8, 8, 8, rgba));
        CHECK_EQ(rgba.size(), size_t{8 * 8 * 4});
        uint32_t non_zero_pixels = 0;
        for (size_t i = 0; i + 3 < rgba.size(); i += 4)
        {
            if (rgba[i] >= 250 && rgba[i + 1] >= 250 && rgba[i + 2] >= 250 && rgba[i + 3] >= 250)
                ++non_zero_pixels;
        }
        CHECK_EQ(non_zero_pixels, uint32_t{64});
    }

    sdl_gpu->DestroySampler(smp);
    sdl_gpu->DestroyBuffer(ib);
    sdl_gpu->DestroyBuffer(vb);
    sdl_gpu->DestroyRenderTarget(rt8);
    sdl_gpu->DestroyTexture(src_tex);
    sdl_gpu->ShaderCache().SetVariantTable(nullptr);
    sdl_gpu->Destroy();
}

void test_pos_decompress_and_texgen_parity()
{
    CHECK(xray::render::render_sdlgpu::VerifyPosDecompressParamsAndTexgenParity());
}

void test_reset_ctable_and_multicontext_state()
{
    CHECK(xray::render::render_sdlgpu::VerifyResetCtableInvalidationAndMultiContextState());
}

void test_depth_occlusion_ubo_src_and_negative_pso_cache()
{
    auto backend = CreateSdlGpuRenderBackend();
    auto* sdl_gpu = dynamic_cast<RenderBackendSdlGpu*>(backend.get());
    CHECK(sdl_gpu != nullptr);
    if (!sdl_gpu)
        return;

    constexpr uint32_t kW = 32;
    constexpr uint32_t kH = 32;
    RenderInitDesc desc{};
    desc.native_window = nullptr;
    desc.width = kW;
    desc.height = kH;
    if (!sdl_gpu->Create(desc))
    {
        CHECK(false);
        return;
    }

    const char* vs_src = R"(#version 450
layout(location = 0) in vec4 a_pos;
layout(std140, set = 1, binding = 0) uniform XRayGlobalsVS {
    vec4 u_color;
    vec4 u_offset_z;
};
layout(location = 0) out vec4 v_color;
void main() {
    gl_Position = vec4(a_pos.xy + u_offset_z.xy, u_offset_z.z, 1.0);
    v_color = u_color;
}
)";
    const char* ps_src = R"(#version 450
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 SV_Target0;
void main() { SV_Target0 = v_color; }
)";

    CompileOptions opts;
    opts.enable_disk_cache = false;
    sdl_gpu->ShaderCache().SetBaseCompileOptions(opts);
    std::string err;
    const SdlGpuCompiledStage* vs =
        sdl_gpu->ShaderCache().GetOrCompileSource("hotfix_test_vs", vs_src, ShaderStage::Vertex, nullptr, &err);
    const SdlGpuCompiledStage* ps =
        sdl_gpu->ShaderCache().GetOrCompileSource("hotfix_test_ps", ps_src, ShaderStage::Pixel, nullptr, &err);
    CHECK(vs != nullptr);
    CHECK(ps != nullptr);
    if (!vs || !ps)
    {
        sdl_gpu->Destroy();
        return;
    }

    const RenderHandle color_rt = sdl_gpu->CreateRenderTarget(RenderTextureDesc{kW, kH, RenderFormat::RGBA8, 1});
    const RenderHandle depth_rt =
        sdl_gpu->CreateRenderTarget(RenderTextureDesc{kW, kH, RenderFormat::Depth24Stencil8, 1});
    SDL_GPUTextureFormat color_fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUTextureFormat depth_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTexture* gpu_color = sdl_gpu->GetGPUTexture(color_rt, &color_fmt);
    SDL_GPUTexture* gpu_depth = sdl_gpu->GetGPUTexture(depth_rt, &depth_fmt);
    CHECK(gpu_color != nullptr);
    CHECK(gpu_depth != nullptr);

    struct Vert
    {
        float pos[4];
    };
    const Vert quad[4] = {{{-0.5f, -0.5f, 0.0f, 1.0f}},
                          {{0.5f, -0.5f, 0.0f, 1.0f}},
                          {{0.5f, 0.5f, 0.0f, 1.0f}},
                          {{-0.5f, 0.5f, 0.0f, 1.0f}}};
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    const RenderHandle vb = sdl_gpu->CreateBuffer(RenderBufferKind::Vertex, sizeof(quad), quad);
    const RenderHandle ib = sdl_gpu->CreateBuffer(RenderBufferKind::Index, sizeof(indices), indices);

    SdlGpuPsoDesc pso_desc{};
    pso_desc.vertex_shader = vs;
    pso_desc.fragment_shader = ps;
    pso_desc.vertex_buffers.push_back(
        SDL_GPUVertexBufferDescription{0, sizeof(Vert), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
    pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0});
    pso_desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pso_desc.rasterizer_state = MakeDefaultRasterizerState();
    pso_desc.multisample_state = MakeDefaultMultisampleState();
    pso_desc.depth_stencil_state = MakeDefaultDepthStencilState(true, true);
    pso_desc.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pso_desc.color_targets.push_back(MakeDefaultColorTargetDesc(color_fmt));
    pso_desc.depth_stencil_format = depth_fmt;
    pso_desc.has_depth_stencil_target = true;
    SDL_GPUGraphicsPipeline* pso = sdl_gpu->PsoCache().GetOrCreate(pso_desc, &err);
    CHECK(pso != nullptr);
    const size_t valid_count_before_bad = sdl_gpu->PsoCache().CachedPipelineCount();

    // Negative PSO caching (cross-platform deterministic hook check).
    {
        struct FailHookState
        {
            int calls{};
        } hook_state;
        auto fail_hook = [](SDL_GPUDevice*, const SDL_GPUGraphicsPipelineCreateInfo*,
                            void* userdata) -> SDL_GPUGraphicsPipeline*
        {
            static_cast<FailHookState*>(userdata)->calls++;
            SDL_SetError("simulated PSO link failure");
            return nullptr;
        };

        SdlGpuPsoDesc bad = pso_desc;
        bad.primitive_type = SDL_GPU_PRIMITIVETYPE_LINELIST;
        std::string err1, err2;
        sdl_gpu->PsoCache().SetPipelineCreateHookForTesting(fail_hook, &hook_state);
        CHECK(sdl_gpu->PsoCache().GetOrCreate(bad, &err1) == nullptr);
        CHECK(sdl_gpu->PsoCache().GetOrCreate(bad, &err2) == nullptr);
        sdl_gpu->PsoCache().SetPipelineCreateHookForTesting(nullptr, nullptr);
        CHECK_EQ(hook_state.calls, 1);
        CHECK_EQ(sdl_gpu->PsoCache().CachedPipelineCount(), valid_count_before_bad);
        CHECK(!err1.empty());
        CHECK_STR(err1, err2);
    }

#if defined(XR_PLATFORM_APPLE)
    // Real Apple Metal AGXMetal13_3 Code=3 regression: VS vec3 vs PS vec4 at location 0 (lplanes bug class).
    {
        const char* mismatch_vs_src = R"(#version 450
layout(location = 0) in vec4 a_pos;
layout(location = 0) out vec3 v_color;
void main() {
    gl_Position = a_pos;
    v_color = vec3(1.0, 0.0, 1.0);
}
)";
        std::string vs_err;
        const SdlGpuCompiledStage* mismatch_vs = sdl_gpu->ShaderCache().GetOrCompileSource(
            "hotfix_mismatch_vs", mismatch_vs_src, ShaderStage::Vertex, nullptr, &vs_err);
        CHECK(mismatch_vs != nullptr);
        if (mismatch_vs)
        {
            SdlGpuPsoDesc metal_mismatch = pso_desc;
            metal_mismatch.vertex_shader = mismatch_vs;
            std::string m_err1, m_err2;
            CHECK(sdl_gpu->PsoCache().GetOrCreate(metal_mismatch, &m_err1) == nullptr);
            CHECK(sdl_gpu->PsoCache().GetOrCreate(metal_mismatch, &m_err2) == nullptr);
            CHECK_EQ(sdl_gpu->PsoCache().CachedPipelineCount(), valid_count_before_bad);
            CHECK(!m_err1.empty());
            CHECK_STR(m_err1, m_err2);
        }
    }
#endif

    if (pso && gpu_color && gpu_depth)
    {
        struct Ubo
        {
            float color[4];
            float offset_z[4];
        };
        const Ubo near_red{{1.0f, 0.0f, 0.0f, 1.0f}, {-0.45f, 0.0f, 0.25f, 0.0f}};
        const Ubo far_blue{{0.0f, 0.0f, 1.0f, 1.0f}, {-0.45f, 0.0f, 0.75f, 0.0f}};
        // Distinct pointer with vs_ubo_dirty = false MUST still upload right-side green (not reuse left UBO).
        const Ubo right_green{{0.0f, 1.0f, 0.0f, 1.0f}, {0.45f, 0.0f, 0.50f, 0.0f}};

        auto& tape = sdl_gpu->CommandTape();
        tape.BeginFrame();

        SdlGpuPassTargetKey key{};
        key.color[0] = gpu_color;
        key.depth = gpu_depth;
        key.target_w = kW;
        key.target_h = kH;
        tape.RecordClearRT(gpu_color, SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f});
        tape.RecordClearZB(gpu_depth, 1.0f, true, 0);

        SdlGpuDrawRecord dc{};
        dc.pipeline = pso;
        dc.viewport = SDL_GPUViewport{0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH), 0.0f, 1.0f};
        dc.vb = sdl_gpu->GetGPUBuffer(vb);
        dc.ib = sdl_gpu->GetGPUBuffer(ib);
        dc.indexed = true;
        dc.index_count = 6;

        tape.RecordDraw(key, dc, &near_red, sizeof(near_red), true, nullptr, 0, false, nullptr, 0, nullptr, 0);
        tape.RecordDraw(key, dc, &far_blue, sizeof(far_blue), true, nullptr, 0, false, nullptr, 0, nullptr, 0);
        tape.RecordDraw(key, dc, &right_green, sizeof(right_green), false, nullptr, 0, false, nullptr, 0, nullptr, 0);
        CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));

        std::vector<uint8_t> rgba;
        CHECK(sdl_gpu->ReadbackFrame(color_rt, kW, kH, rgba));
        CHECK_EQ(rgba.size(), size_t{kW * kH * 4});
        const size_t left_idx = (size_t{kH / 2} * kW + size_t{kW / 4}) * 4;
        const size_t right_idx = (size_t{kH / 2} * kW + size_t{(kW * 3) / 4}) * 4;
        // Left pixel: near red occluder must defeat far blue drawn afterwards.
        CHECK(rgba[left_idx + 0] >= 250 && rgba[left_idx + 1] <= 5 && rgba[left_idx + 2] <= 5);
        // Right pixel: distinct UBO pointer with dirty=false must still render green.
        CHECK(rgba[right_idx + 0] <= 5 && rgba[right_idx + 1] >= 250 && rgba[right_idx + 2] <= 5);
    }

    sdl_gpu->DestroyBuffer(ib);
    sdl_gpu->DestroyBuffer(vb);
    sdl_gpu->DestroyRenderTarget(depth_rt);
    sdl_gpu->DestroyRenderTarget(color_rt);
    sdl_gpu->Destroy();
}

void test_vsync_present_mode_resolution()
{
    // VSync ON always selects SDL_GPU_PRESENTMODE_VSYNC regardless of driver capabilities.
    CHECK_EQ(ResolveDesiredPresentMode(true, false, false), SDL_GPU_PRESENTMODE_VSYNC);
    CHECK_EQ(ResolveDesiredPresentMode(true, true, false), SDL_GPU_PRESENTMODE_VSYNC);
    CHECK_EQ(ResolveDesiredPresentMode(true, false, true), SDL_GPU_PRESENTMODE_VSYNC);
    CHECK_EQ(ResolveDesiredPresentMode(true, true, true), SDL_GPU_PRESENTMODE_VSYNC);

    // VSync OFF prefers IMMEDIATE, falls back to MAILBOX, then VSYNC.
    CHECK_EQ(ResolveDesiredPresentMode(false, true, true), SDL_GPU_PRESENTMODE_IMMEDIATE);
    CHECK_EQ(ResolveDesiredPresentMode(false, true, false), SDL_GPU_PRESENTMODE_IMMEDIATE);
    CHECK_EQ(ResolveDesiredPresentMode(false, false, true), SDL_GPU_PRESENTMODE_MAILBOX);
    CHECK_EQ(ResolveDesiredPresentMode(false, false, false), SDL_GPU_PRESENTMODE_VSYNC);

    // Calling UpdateSwapchainPresentMode() in headless mode (!HasClaimedWindow()) must be a safe no-op.
    auto backend = CreateSdlGpuRenderBackend();
    auto* sdl_gpu = dynamic_cast<RenderBackendSdlGpu*>(backend.get());
    CHECK(sdl_gpu != nullptr);
    if (!sdl_gpu)
        return;

    RenderInitDesc desc{};
    desc.native_window = nullptr;
    desc.width = 16;
    desc.height = 16;
    desc.vsync = false;
    if (!sdl_gpu->Create(desc))
    {
        CHECK(false);
        return;
    }

    CHECK(!sdl_gpu->GetHW().HasClaimedWindow());
    CHECK_EQ(sdl_gpu->GetHW().PresentMode(), SDL_GPU_PRESENTMODE_VSYNC);
    sdl_gpu->UpdateSwapchainPresentMode();
    sdl_gpu->GetHW().UpdateSwapchainPresentMode(false);
    sdl_gpu->GetHW().UpdateSwapchainPresentMode(true);
    CHECK_EQ(sdl_gpu->GetHW().PresentMode(), SDL_GPU_PRESENTMODE_VSYNC);
    sdl_gpu->Destroy();
}

void test_rain_and_sun_ortho_zero_to_one_z()
{
    using xray::render::render_sdlgpu::ComputeOrthoOffCenterLHForTest;
    Fmatrix proj{};
    // Skadovsk r3_R_rain bounds: [bb.vMin.z - 1000, bb.vMin.z + 2000]
    constexpr float kZn = -800.0f;
    constexpr float kZf = 2200.0f;
    ComputeOrthoOffCenterLHForTest(proj, -40.0f, 40.0f, -40.0f, 40.0f, kZn, kZf);

    auto transform_z = [&](float z) -> float
    {
        Fvector in{0.0f, 0.0f, z};
        Fvector out{};
        proj.transform_tiny(out, in);
        return out.z;
    };

    const float z_near = transform_z(kZn);
    const float z_roof = transform_z(200.0f); // 1/3 depth: GL [-1, 1] gave -0.3333 < 0 (Metal near-clip!)
    const float z_far = transform_z(kZf);

    CHECK(std::fabs(z_near - 0.0f) < 1e-5f);
    CHECK(z_roof > 0.0f);
    CHECK(std::fabs(z_roof - (1.0f / 3.0f)) < 1e-5f);
    CHECK(std::fabs(z_far - 1.0f) < 1e-5f);
}

void test_rain_wrap_indoor_cover_and_roof_overshoot()
{
    using xray::render::RainState;
    using xray::render::render_sdlgpu::StepRainDropForTest;

    struct MockRainState final : public RainState
    {
        float roof_y{10.0f};
        u32 born_count{};
        u32 hit_count{};
        Fvector last_hit{};

        bool Born(Item& dest, float /*radius*/) override
        {
            ++born_count;
            dest.dwTime_Life = 5000;
            dest.dwTime_Hit = 6000;
            return true;
        }
        void Hit(Fvector& pos) override
        {
            ++hit_count;
            last_hit = pos;
        }
        bool RayPick(const Fvector& s, const Fvector& d, float& range, collide::rq_target /*tgt*/) override
        {
            if (d.y < -1e-4f && s.y >= roof_y)
            {
                const float dist = (s.y - roof_y) / (-d.y);
                if (dist >= 0.0f && dist <= range)
                {
                    range = dist;
                    return true;
                }
            }
            return false;
        }
        void RenewItem(Item& dest, float height, bool bHit) override
        {
            dest.dwTime_Life = 2000;
            dest.dwTime_Hit = bHit ? 2000 : 3000;
            dest.Phit.mad(dest.P, dest.D, height);
        }
        void p_free(Particle* /*P*/) override {}
    };

    constexpr float kSourceRadius = 12.5f;
    constexpr float kSourceOffset = 40.0f;
    constexpr float kMaxDistance = kSourceOffset * 1.25f;
    const Fvector vEye{0.0f, 7.0f, 0.0f};
    Fplane src_plane{};
    src_plane.build(Fvector{vEye.x, vEye.y + kSourceOffset, vEye.z}, Fvector{0.0f, -1.0f, 0.0f});

    // Subtest A: 2nd-floor backward walk wraps outdoor drop (y=2.5) horizontally under y=10.0 roof.
    {
        MockRainState rain;
        RainState::Item one{};
        one.P.set(-13.2f, 2.5f, 0.0f);
        one.D.set(0.0f, -1.0f, 0.0f);
        one.fSpeed = 50.0f;
        one.dwTime_Life = 2000;
        one.dwTime_Hit = 3000;

        CHECK(
            !StepRainDropForTest(rain, one, vEye, src_plane, 1000, 0.016f, kSourceRadius, kSourceOffset, kMaxDistance));
        CHECK(one.invalidated());
        CHECK_EQ(rain.hit_count, 0u);

        // Next tick: respawned cleanly without firing a stale splash.
        (void)StepRainDropForTest(rain, one, vEye, src_plane, 1016, 0.016f, kSourceRadius, kSourceOffset, kMaxDistance);
        CHECK_EQ(rain.born_count, 1u);
        CHECK_EQ(rain.hit_count, 0u);
    }

    // Subtest B: Final-frame roof overshoot clamping (dt would push P.y from 10.5 -> 7.86 below roof).
    {
        MockRainState rain;
        RainState::Item one{};
        one.P.set(0.0f, 10.5f, 0.0f);
        one.Phit.set(0.0f, 10.0f, 0.0f);
        one.D.set(0.0f, -1.0f, 0.0f);
        one.fSpeed = 80.0f;
        one.dwTime_Life = 1000;
        one.dwTime_Hit = 1000;

        CHECK(
            !StepRainDropForTest(rain, one, vEye, src_plane, 990, 0.033f, kSourceRadius, kSourceOffset, kMaxDistance));
        CHECK_EQ(rain.hit_count, 1u);
        CHECK(std::fabs(rain.last_hit.y - 10.0f) < 1e-4f);
        CHECK(one.invalidated());
    }

    // Subtest C: Valid outdoor drop above roof keeps falling normally.
    {
        MockRainState rain;
        RainState::Item one{};
        one.P.set(2.0f, 15.0f, 0.0f);
        one.Phit.set(2.0f, 10.0f, 0.0f);
        one.D.set(0.0f, -1.0f, 0.0f);
        one.fSpeed = 40.0f;
        one.dwTime_Life = 2000;
        one.dwTime_Hit = 2000;

        CHECK(
            StepRainDropForTest(rain, one, vEye, src_plane, 1000, 0.016f, kSourceRadius, kSourceOffset, kMaxDistance));
        CHECK(one.P.y > 10.0f);
        CHECK_EQ(rain.hit_count, 0u);
    }

    // Subtest D: Multi-drop batch covering parked, wrap-under-roof, overshoot-splash, open-air,
    // and expired-hit-then-parked drops in deterministic index order.
    {
        struct BatchRainState final : public RainState
        {
            float roof_y{10.0f};
            bool park_on_born{};
            u32 born_count{};
            std::vector<Fvector> hits;

            bool Born(Item& dest, float /*radius*/) override
            {
                ++born_count;
                if (park_on_born)
                {
                    dest.Phit.set(999.0f, 999.0f, 999.0f);
                    dest.park(5000);
                    return false;
                }
                dest.dwTime_Life = 5000;
                dest.dwTime_Hit = 6000;
                return true;
            }
            void Hit(Fvector& pos) override { hits.push_back(pos); }
            bool RayPick(const Fvector& s, const Fvector& d, float& range, collide::rq_target /*tgt*/) override
            {
                if (d.y < -1e-4f && s.y >= roof_y)
                {
                    const float dist = (s.y - roof_y) / (-d.y);
                    if (dist >= 0.0f && dist <= range)
                    {
                        range = dist;
                        return true;
                    }
                }
                return false;
            }
            void RenewItem(Item& dest, float height, bool bHit) override
            {
                dest.dwTime_Life = 2000;
                dest.dwTime_Hit = bHit ? 2000 : 3000;
                dest.Phit.mad(dest.P, dest.D, height);
            }
            void p_free(Particle* /*P*/) override {}
        };

        BatchRainState rain;
        rain.park_on_born = true;

        std::array<RainState::Item, 5> batch{};
        // [0] Parked: never drawn, never splashed, never respawned.
        batch[0].P.set(0.0f, 15.0f, 0.0f);
        batch[0].D.set(0.0f, -1.0f, 0.0f);
        batch[0].fSpeed = 40.0f;
        batch[0].park(5000);

        // [1] Wrap-under-roof: invalidated without splash.
        batch[1].P.set(-13.2f, 2.5f, 0.0f);
        batch[1].D.set(0.0f, -1.0f, 0.0f);
        batch[1].fSpeed = 50.0f;
        batch[1].dwTime_Life = 2000;
        batch[1].dwTime_Hit = 3000;

        // [2] Overshoot-splash: clamped to roof Phit (y=10.0) and invalidated.
        batch[2].P.set(1.0f, 10.5f, 0.0f);
        batch[2].Phit.set(1.0f, 10.0f, 0.0f);
        batch[2].D.set(0.0f, -1.0f, 0.0f);
        batch[2].fSpeed = 80.0f;
        batch[2].dwTime_Life = 1000;
        batch[2].dwTime_Hit = 1000;

        // [3] Open-air fall: visible and moves downward by fSpeed * dt.
        batch[3].P.set(2.0f, 15.0f, 0.0f);
        batch[3].Phit.set(2.0f, 10.0f, 0.0f);
        batch[3].D.set(0.0f, -1.0f, 0.0f);
        batch[3].fSpeed = 40.0f;
        batch[3].dwTime_Life = 2000;
        batch[3].dwTime_Hit = 2000;

        // [4] Expired hit then Born() parks it: splash MUST preserve original Phit (3, 8, 0),
        //     not the overwritten (999, 999, 999) written by Born().
        batch[4].P.set(3.0f, 8.2f, 0.0f);
        batch[4].Phit.set(3.0f, 8.0f, 0.0f);
        batch[4].D.set(0.0f, -1.0f, 0.0f);
        batch[4].fSpeed = 40.0f;
        batch[4].dwTime_Life = 900;
        batch[4].dwTime_Hit = 900;

        std::array<bool, 5> visible{};
        for (size_t i = 0; i < batch.size(); ++i)
        {
            visible[i] = StepRainDropForTest(rain, batch[i], vEye, src_plane, 1000, 0.033f, kSourceRadius,
                                             kSourceOffset, kMaxDistance);
        }

        CHECK(!visible[0] && batch[0].parked());
        CHECK(!visible[1] && batch[1].invalidated());
        CHECK(!visible[2] && batch[2].invalidated());
        CHECK(visible[3] && std::fabs(batch[3].P.y - (15.0f - 40.0f * 0.033f)) < 1e-4f);
        CHECK(!visible[4] && batch[4].parked());
        CHECK_EQ(rain.born_count, 1u);
        CHECK_EQ(rain.hits.size(), size_t{2});
        if (rain.hits.size() == 2)
        {
            CHECK_NEAR(rain.hits[0].x, 1.0f, 1e-4f);
            CHECK_NEAR(rain.hits[0].y, 10.0f, 1e-4f);
            CHECK_NEAR(rain.hits[1].x, 3.0f, 1e-4f);
            CHECK_NEAR(rain.hits[1].y, 8.0f, 1e-4f);
        }
    }

    // Subtest E: Multi-thread parallel stepping regression (Issue #142):
    // bind raw `.data()` pointer from a main-thread `thread_local` vector before launching workers
    // so worker threads never resolve `[&]` to their own empty `thread_local` instance.
    {
        struct ParallelMockRainState final : public RainState
        {
            float roof_y{10.0f};
            bool Born(Item& dest, float /*radius*/) override
            {
                dest.dwTime_Life = 5000;
                dest.dwTime_Hit = 6000;
                return true;
            }
            void Hit(Fvector& /*pos*/) override {}
            bool RayPick(const Fvector& s, const Fvector& d, float& range, collide::rq_target /*tgt*/) override
            {
                if (d.y < -1e-4f && s.y >= roof_y)
                {
                    const float dist = (s.y - roof_y) / (-d.y);
                    if (dist >= 0.0f && dist <= range)
                    {
                        range = dist;
                        return true;
                    }
                }
                return false;
            }
            void RenewItem(Item& dest, float height, bool bHit) override
            {
                dest.dwTime_Life = 2000;
                dest.dwTime_Hit = bHit ? 2000 : 3000;
                dest.Phit.mad(dest.P, dest.D, height);
            }
            void p_free(Particle* /*P*/) override {}
        };

        constexpr u32 kCount = 2500;
        constexpr u32 kWorkers = 4;
        ParallelMockRainState rain;
        rain.items.resize(kCount);
        for (u32 i = 0; i < kCount; ++i)
        {
            RainState::Item& item = rain.items[i];
            item.D.set(0.0f, -1.0f, 0.0f);
            item.fSpeed = 40.0f;
            if ((i % 4u) == 0u)
            {
                item.P.set(0.0f, 15.0f, 0.0f);
                item.park(5000);
            }
            else if ((i % 4u) == 1u)
            {
                item.P.set(-13.2f, 2.5f, 0.0f);
                item.dwTime_Life = 2000;
                item.dwTime_Hit = 3000;
            }
            else if ((i % 4u) == 2u)
            {
                item.P.set(1.0f, 10.5f, 0.0f);
                item.Phit.set(1.0f, 10.0f, 0.0f);
                item.dwTime_Life = 1000;
                item.dwTime_Hit = 1000;
            }
            else
            {
                item.P.set(2.0f, 15.0f, 0.0f);
                item.Phit.set(2.0f, 10.0f, 0.0f);
                item.dwTime_Life = 2000;
                item.dwTime_Hit = 2000;
            }
        }

        thread_local std::vector<uint8_t> worker_visible;
        worker_visible.assign(kCount, uint8_t{0});
        uint8_t* const visible_ptr = worker_visible.data();
        RainState::Item* const items_ptr = rain.items.data();

        std::array<std::thread, kWorkers> threads;
        const u32 chunk = (kCount + kWorkers - 1u) / kWorkers;
        for (u32 t = 0; t < kWorkers; ++t)
        {
            const u32 begin = t * chunk;
            const u32 end = (begin + chunk < kCount) ? (begin + chunk) : kCount;
            threads[t] = std::thread(
                [&, visible_ptr, items_ptr, begin, end]()
                {
                    for (u32 i = begin; i < end; ++i)
                    {
                        visible_ptr[i] = StepRainDropForTest(rain, items_ptr[i], vEye, src_plane, 1000, 0.033f,
                                                             kSourceRadius, kSourceOffset, kMaxDistance)
                                             ? uint8_t{1}
                                             : uint8_t{0};
                    }
                });
        }
        for (auto& th : threads)
            th.join();

        u32 visible_count = 0;
        for (u32 i = 0; i < kCount; ++i)
        {
            const bool expect_visible = ((i % 4u) == 3u);
            CHECK_EQ(visible_ptr[i] != 0, expect_visible);
            if (expect_visible)
            {
                ++visible_count;
                CHECK(std::fabs(items_ptr[i].P.y - (15.0f - 40.0f * 0.033f)) < 1e-4f);
            }
            else if ((i % 4u) == 0u)
            {
                CHECK(items_ptr[i].parked());
            }
            else
            {
                CHECK(items_ptr[i].invalidated());
            }
        }
        CHECK_EQ(visible_count, kCount / 4u);
    }
}

void test_command_tape_pending_clear_coalescing_and_ordering()
{
    auto backend = CreateSdlGpuRenderBackend();
    auto* sdl_gpu = dynamic_cast<RenderBackendSdlGpu*>(backend.get());
    CHECK(sdl_gpu != nullptr);
    if (!sdl_gpu)
        return;

    constexpr uint32_t kW = 16;
    constexpr uint32_t kH = 16;
    RenderInitDesc desc{};
    desc.native_window = nullptr;
    desc.width = kW;
    desc.height = kH;
    if (!sdl_gpu->Create(desc))
    {
        CHECK(false);
        return;
    }

    const char* vs_src = R"(#version 450
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
layout(std140, set = 1, binding = 0) uniform XRayGlobalsVS {
    vec4 u_color;
    vec4 u_scale_z;
};
layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv;
void main() {
    gl_Position = vec4(a_pos * u_scale_z.xy, u_scale_z.z, 1.0);
    v_color = u_color;
    v_uv = a_uv;
}
)";
    const char* solid_ps_src = R"(#version 450
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 SV_Target0;
void main() { SV_Target0 = v_color; }
)";
    const char* tex_ps_src = R"(#version 450
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 SV_Target0;
layout(set = 2, binding = 0) uniform sampler2D s_tex;
void main() { SV_Target0 = texture(s_tex, v_uv); }
)";

    CompileOptions opts;
    opts.enable_disk_cache = false;
    sdl_gpu->ShaderCache().SetBaseCompileOptions(opts);
    std::string err;
    const SdlGpuCompiledStage* vs =
        sdl_gpu->ShaderCache().GetOrCompileSource("tape_clear_vs", vs_src, ShaderStage::Vertex, nullptr, &err);
    const SdlGpuCompiledStage* solid_ps = sdl_gpu->ShaderCache().GetOrCompileSource("tape_clear_solid_ps", solid_ps_src,
                                                                                    ShaderStage::Pixel, nullptr, &err);
    const SdlGpuCompiledStage* tex_ps =
        sdl_gpu->ShaderCache().GetOrCompileSource("tape_clear_tex_ps", tex_ps_src, ShaderStage::Pixel, nullptr, &err);
    CHECK(vs != nullptr && solid_ps != nullptr && tex_ps != nullptr);
    if (!vs || !solid_ps || !tex_ps)
    {
        sdl_gpu->Destroy();
        return;
    }

    const RenderHandle rt_a = sdl_gpu->CreateRenderTarget(RenderTextureDesc{kW, kH, RenderFormat::RGBA8, 1});
    const RenderHandle rt_b = sdl_gpu->CreateRenderTarget(RenderTextureDesc{kW, kH, RenderFormat::RGBA8, 1});
    const RenderHandle depth_rt =
        sdl_gpu->CreateRenderTarget(RenderTextureDesc{kW, kH, RenderFormat::Depth24Stencil8, 1});
    SDL_GPUTextureFormat color_fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUTextureFormat depth_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTexture* gpu_a = sdl_gpu->GetGPUTexture(rt_a, &color_fmt);
    SDL_GPUTexture* gpu_b = sdl_gpu->GetGPUTexture(rt_b);
    SDL_GPUTexture* gpu_depth = sdl_gpu->GetGPUTexture(depth_rt, &depth_fmt);
    CHECK(gpu_a != nullptr && gpu_b != nullptr && gpu_depth != nullptr);

    SDL_GPUSamplerCreateInfo smp_ci{};
    smp_ci.min_filter = SDL_GPU_FILTER_NEAREST;
    smp_ci.mag_filter = SDL_GPU_FILTER_NEAREST;
    smp_ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    smp_ci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_ci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    SDL_GPUSampler* smp = sdl_gpu->CreateSampler(smp_ci, "tape_clear_nearest");
    CHECK(smp != nullptr);

    struct Vert
    {
        float x, y, u, v;
    };
    const std::array<Vert, 3> tri = {
        {{-1.0f, -1.0f, 0.25f, 0.25f}, {3.0f, -1.0f, 0.25f, 0.25f}, {-1.0f, 3.0f, 0.25f, 0.25f}}};
    const std::array<Vert, 6> center_quad = {{
        {-0.5f, -0.5f, 0.5f, 0.5f},
        {0.5f, -0.5f, 0.5f, 0.5f},
        {0.5f, 0.5f, 0.5f, 0.5f},
        {-0.5f, -0.5f, 0.5f, 0.5f},
        {0.5f, 0.5f, 0.5f, 0.5f},
        {-0.5f, 0.5f, 0.5f, 0.5f},
    }};
    const RenderHandle vb_full =
        sdl_gpu->CreateBuffer(RenderBufferKind::Vertex, static_cast<uint32_t>(sizeof(tri)), tri.data());
    const RenderHandle vb_center =
        sdl_gpu->CreateBuffer(RenderBufferKind::Vertex, static_cast<uint32_t>(sizeof(center_quad)), center_quad.data());
    CHECK(vb_full != INVALID_RENDER_HANDLE && vb_center != INVALID_RENDER_HANDLE);

    auto make_pso = [&](const SdlGpuCompiledStage* ps, bool use_depth) -> SDL_GPUGraphicsPipeline*
    {
        SdlGpuPsoDesc pd{};
        pd.vertex_shader = vs;
        pd.fragment_shader = ps;
        pd.vertex_buffers.push_back(
            SDL_GPUVertexBufferDescription{0, static_cast<Uint32>(sizeof(Vert)), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
        pd.vertex_attributes.push_back(SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0});
        pd.vertex_attributes.push_back(SDL_GPUVertexAttribute{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 8});
        pd.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pd.rasterizer_state = MakeDefaultRasterizerState();
        pd.multisample_state = MakeDefaultMultisampleState();
        pd.depth_stencil_state = MakeDefaultDepthStencilState(use_depth, use_depth);
        pd.color_targets.push_back(MakeDefaultColorTargetDesc(color_fmt));
        pd.has_depth_stencil_target = use_depth;
        pd.depth_stencil_format = use_depth ? depth_fmt : SDL_GPU_TEXTUREFORMAT_INVALID;
        return sdl_gpu->PsoCache().GetOrCreate(pd, &err);
    };

    SDL_GPUGraphicsPipeline* pso_solid = make_pso(solid_ps, false);
    SDL_GPUGraphicsPipeline* pso_solid_depth = make_pso(solid_ps, true);
    SDL_GPUGraphicsPipeline* pso_tex = make_pso(tex_ps, false);
    CHECK(pso_solid != nullptr && pso_solid_depth != nullptr && pso_tex != nullptr);

    struct Ubo
    {
        float color[4];
        float scale_z[4];
    };

    auto check_pixel = [&](RenderHandle rt, uint32_t x, uint32_t y, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
    {
        std::vector<uint8_t> rgba;
        CHECK(sdl_gpu->ReadbackFrame(rt, kW, kH, rgba));
        CHECK_EQ(rgba.size(), size_t{kW * kH * 4});
        if (rgba.size() == size_t{kW * kH * 4})
        {
            const size_t idx = (size_t{y} * kW + x) * 4u;
            CHECK_EQ(rgba[idx + 0], r);
            CHECK_EQ(rgba[idx + 1], g);
            CHECK_EQ(rgba[idx + 2], b);
            CHECK_EQ(rgba[idx + 3], a);
        }
    };

    if (pso_solid && pso_solid_depth && pso_tex && gpu_a && gpu_b && gpu_depth && smp)
    {
        auto& tape = sdl_gpu->CommandTape();
        const SDL_GPUViewport vp{0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH), 0.0f, 1.0f};
        SdlGpuPassTargetKey key_a{};
        key_a.color[0] = gpu_a;
        key_a.target_w = kW;
        key_a.target_h = kH;
        SdlGpuPassTargetKey key_ad = key_a;
        key_ad.depth = gpu_depth;
        SdlGpuPassTargetKey key_b{};
        key_b.color[0] = gpu_b;
        key_b.target_w = kW;
        key_b.target_h = kH;

        // 1. Separate RecordClearRT + RecordClearZB coalescing before color+depth draw:
        //    depth cleared to 0.25 must reject green draw at z=0.5 (stays red).
        {
            const Ubo green_z05{{0.0f, 1.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 0.5f, 0.0f}};
            SdlGpuDrawRecord dc{};
            dc.pipeline = pso_solid_depth;
            dc.viewport = vp;
            dc.vb = sdl_gpu->GetGPUBuffer(vb_full);
            dc.vertex_count = 3;

            tape.BeginFrame();
            tape.RecordClearRT(gpu_a, SDL_FColor{1.0f, 0.0f, 0.0f, 1.0f});
            tape.RecordClearZB(gpu_depth, 0.25f, true, 0);
            tape.RecordDraw(key_ad, dc, &green_z05, sizeof(green_z05), true, nullptr, 0, false, nullptr, 0, nullptr, 0);
            CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));
            check_pixel(rt_a, kW / 2, kH / 2, 255, 0, 0, 255);

            // Second frame: depth cleared to 0.75 must accept green draw at z=0.5 (becomes green).
            tape.BeginFrame();
            tape.RecordClearRT(gpu_a, SDL_FColor{0.0f, 0.0f, 1.0f, 1.0f});
            tape.RecordClearZB(gpu_depth, 0.75f, true, 0);
            tape.RecordDraw(key_ad, dc, &green_z05, sizeof(green_z05), true, nullptr, 0, false, nullptr, 0, nullptr, 0);
            CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));
            check_pixel(rt_a, kW / 2, kH / 2, 0, 255, 0, 255);
        }

        // 2. Chronological draw -> clear -> draw in a single frame:
        //    corner must be Blue (mid-frame clear wiped Red), center must be Green (post-clear draw).
        {
            const Ubo red{{1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 0.0f, 0.0f}};
            const Ubo green{{0.0f, 1.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 0.0f, 0.0f}};
            SdlGpuDrawRecord dc_full{};
            dc_full.pipeline = pso_solid;
            dc_full.viewport = vp;
            dc_full.vb = sdl_gpu->GetGPUBuffer(vb_full);
            dc_full.vertex_count = 3;
            SdlGpuDrawRecord dc_center = dc_full;
            dc_center.vb = sdl_gpu->GetGPUBuffer(vb_center);
            dc_center.vertex_count = 6;

            tape.BeginFrame();
            tape.RecordClearRT(gpu_a, SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f});
            tape.RecordDraw(key_a, dc_full, &red, sizeof(red), true, nullptr, 0, false, nullptr, 0, nullptr, 0);
            tape.RecordClearRT(gpu_a, SDL_FColor{0.0f, 0.0f, 1.0f, 1.0f});
            tape.RecordDraw(key_a, dc_center, &green, sizeof(green), true, nullptr, 0, false, nullptr, 0, nullptr, 0);
            CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));
            check_pixel(rt_a, 1, 1, 0, 0, 255, 255);
            check_pixel(rt_a, kW / 2, kH / 2, 0, 255, 0, 255);
        }

        // 3. Blit-after-clear: seed rt_a Red, then clear rt_a Yellow and blit directly to rt_b.
        {
            tape.BeginFrame();
            tape.RecordClearRT(gpu_a, SDL_FColor{1.0f, 0.0f, 0.0f, 1.0f});
            CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));

            tape.BeginFrame();
            tape.RecordClearRT(gpu_a, SDL_FColor{1.0f, 1.0f, 0.0f, 1.0f});
            tape.RecordBlit(gpu_a, kW, kH, gpu_b, kW, kH);
            CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));
            check_pixel(rt_b, kW / 2, kH / 2, 255, 255, 0, 255);
        }

        // 4. Sample-after-clear: seed rt_a Red, then clear rt_a Cyan and sample it into rt_b.
        {
            tape.BeginFrame();
            tape.RecordClearRT(gpu_a, SDL_FColor{1.0f, 0.0f, 0.0f, 1.0f});
            CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));

            const Ubo unit{{1.0f, 1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 0.0f, 0.0f}};
            SdlGpuDrawRecord dc_sample{};
            dc_sample.pipeline = pso_tex;
            dc_sample.viewport = vp;
            dc_sample.vb = sdl_gpu->GetGPUBuffer(vb_full);
            dc_sample.vertex_count = 3;
            const SDL_GPUTextureSamplerBinding ps_smp{gpu_a, smp};

            tape.BeginFrame();
            tape.RecordClearRT(gpu_a, SDL_FColor{0.0f, 1.0f, 1.0f, 1.0f});
            tape.RecordDraw(key_b, dc_sample, &unit, sizeof(unit), true, nullptr, 0, false, nullptr, 0, &ps_smp, 1);
            CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));
            check_pixel(rt_b, kW / 2, kH / 2, 0, 255, 255, 255);
        }

        // 5. Double clear overwrite and trailing standalone clear flush.
        {
            tape.BeginFrame();
            tape.RecordClearRT(gpu_b, SDL_FColor{1.0f, 0.0f, 0.0f, 1.0f});
            tape.RecordClearRT(gpu_b, SDL_FColor{1.0f, 0.0f, 1.0f, 1.0f});
            CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));
            check_pixel(rt_b, kW / 2, kH / 2, 255, 0, 255, 255);

            tape.BeginFrame();
            tape.RecordClearRT(gpu_b, SDL_FColor{0.0f, 1.0f, 0.0f, 1.0f});
            CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));
            check_pixel(rt_b, kW / 2, kH / 2, 0, 255, 0, 255);
        }
    }

    sdl_gpu->DestroySampler(smp);
    sdl_gpu->DestroyBuffer(vb_center);
    sdl_gpu->DestroyBuffer(vb_full);
    sdl_gpu->DestroyRenderTarget(depth_rt);
    sdl_gpu->DestroyRenderTarget(rt_b);
    sdl_gpu->DestroyRenderTarget(rt_a);
    sdl_gpu->Destroy();
}

void test_shader_cache_schema_version_bumped()
{
    static_assert(ShaderCompiler::CACHE_SCHEMA_VERSION >= 2u, "M3: CACHE_SCHEMA_VERSION must be bumped >= 2");
    CHECK(ShaderCompiler::CACHE_SCHEMA_VERSION >= 2u);

    xr_test::TempDir tmp("xsgc_schema_v2");
    CHECK(tmp.ok());
    const std::filesystem::path shader_dir = tmp.path() / "shaders";
    const std::filesystem::path cache_dir = tmp.path() / "cache";
    std::error_code ec;
    CHECK(std::filesystem::create_directories(shader_dir, ec));
    CHECK(std::filesystem::create_directories(cache_dir, ec));
    xr_test::WriteFile(shader_dir / "rain_probe.ps", R"(#version 450
layout(location = 0) out vec4 SV_Target0;
void main() { SV_Target0 = vec4(0.25, 0.5, 0.75, 1.0); }
)");

    ShaderCompiler compiler;
    CompileOptions opts;
    opts.target = TargetFormat::SPIRV;
    opts.shader_root = shader_dir;
    opts.cache_dir = cache_dir;
    opts.enable_disk_cache = true;

    const VariantTable empty_vt;
    const CompileResult cold = compiler.CompileFile("rain_probe", ShaderStage::Pixel, &empty_vt, opts);
    CHECK(cold.ok);
    CHECK(!cold.shader.from_cache);
    const std::filesystem::path xsgc_path = cache_dir / (cold.shader.cache_key + ".xsgc");
    CHECK(std::filesystem::is_regular_file(xsgc_path, ec));

    // Warm compile hits schema v2 cache.
    const CompileResult warm = compiler.CompileFile("rain_probe", ShaderStage::Pixel, &empty_vt, opts);
    CHECK(warm.ok);
    CHECK(warm.shader.from_cache);

    // Simulate a legacy v1 .xsgc file by patching the 4-byte schema header field (offset 4..7) to 1.
    {
        std::vector<uint8_t> bytes;
        {
            std::ifstream in(xsgc_path, std::ios::binary);
            CHECK(in.good());
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        CHECK(bytes.size() >= 8u);
        if (bytes.size() >= 8u)
        {
            const uint32_t v1 = 1u;
            std::memcpy(bytes.data() + 4, &v1, sizeof(v1));
            std::ofstream out(xsgc_path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
    }

    CompiledShader stale_out;
    std::string cache_err;
    CHECK(!ShaderCompiler::ReadCacheFile(xsgc_path, stale_out, &cache_err));

    // Recompile must reject the stale v1 .xsgc on disk and recompile from source.
    const CompileResult rebuilt = compiler.CompileFile("rain_probe", ShaderStage::Pixel, &empty_vt, opts);
    CHECK(rebuilt.ok);
    CHECK(!rebuilt.shader.from_cache);
    CHECK(ShaderCompiler::ReadCacheFile(xsgc_path, stale_out, &cache_err));
}

void test_rain_bounding_sphere_covers_wide_aspect_frustum()
{
    using xray::render::render_sdlgpu::ComputeRainBoundingSphereRadius;

    // OpenXRay stores fASPECT as height / width (4:3 = 0.75, 16:10 = 0.625, 16:9 = 0.5625, 21:9 = 9/21).
    constexpr float kFovDeg = 67.5f;
    constexpr float kAspects[] = {0.75f, 0.625f, 0.5625f, 9.0f / 21.0f};
    constexpr float kFarDistances[] = {20.0f, 50.0f};

    for (const float rain_far : kFarDistances)
    {
        float prev_radius = 0.0f;
        for (const float aspect : kAspects)
        {
            const float radius = ComputeRainBoundingSphereRadius(kFovDeg, aspect, rain_far);
            CHECK(radius > prev_radius);
            prev_radius = radius;

            Fmatrix proj{};
            proj.build_projection(deg2rad(kFovDeg), aspect, 0.2f, rain_far);
            Fmatrix inv_proj{};
            inv_proj.invert(proj);

            const float sx[4] = {-1.0f, +1.0f, +1.0f, -1.0f};
            const float sy[4] = {-1.0f, -1.0f, +1.0f, +1.0f};
            for (int i = 0; i < 4; ++i)
            {
                Fvector ndc{sx[i], sy[i], 1.0f};
                Fvector corner{};
                inv_proj.transform(corner, ndc);

                // Sphere centered at (0, 0, radius) in camera space must enclose every far-plane corner.
                const float dx = corner.x;
                const float dy = corner.y;
                const float dz = corner.z - radius;
                const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                CHECK(dist <= radius + 1e-3f);

                // Rain ortho box [-radius, +radius] x [0, 2*radius] in XZ must also enclose all 4 corners.
                CHECK(std::fabs(corner.x) <= radius + 1e-3f);
                CHECK(corner.z >= -1e-3f && corner.z <= 2.0f * radius + 1e-3f);
            }
        }
    }
}

uint16_t float_to_f16(float value) noexcept
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t sign = (bits >> 16) & 0x8000u;
    const int32_t exp = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = bits & 0x7FFFFFu;
    if (exp <= 0)
        return static_cast<uint16_t>(sign);
    if (exp >= 31)
        return static_cast<uint16_t>(sign | 0x7C00u);
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | (mant >> 13));
}

void write_std140_mat4(std::vector<uint8_t>& ubo, const ReflectedConstant& c, const Fmatrix& m)
{
    if (c.offset + 64u > ubo.size())
        return;
    const float cols[4][4] = {
        {m._11, m._12, m._13, m._14},
        {m._21, m._22, m._23, m._24},
        {m._31, m._32, m._33, m._34},
        {m._41, m._42, m._43, m._44},
    };
    std::memcpy(ubo.data() + c.offset, cols, sizeof(cols));
}

void write_std140_mat4x3(std::vector<uint8_t>& ubo, const ReflectedConstant& c, const Fmatrix& m)
{
    if (c.offset + 48u > ubo.size())
        return;
    const float cols[4][4] = {
        {m._11, m._12, m._13, 0.0f},
        {m._21, m._22, m._23, 0.0f},
        {m._31, m._32, m._33, 0.0f},
        {m._41, m._42, m._43, 0.0f},
    };
    const uint32_t copy_bytes = c.size < sizeof(cols) ? c.size : static_cast<uint32_t>(sizeof(cols));
    std::memcpy(ubo.data() + c.offset, cols, copy_bytes);
}

void write_std140_vec4(std::vector<uint8_t>& ubo, const ReflectedConstant& c, float x, float y, float z, float w)
{
    if (c.offset + 16u > ubo.size())
        return;
    const float v[4] = {x, y, z, w};
    std::memcpy(ubo.data() + c.offset, v, sizeof(v));
}

void test_rain_shadow_two_sided_ceiling_occludes_vertical_wall()
{
    CHECK(xray::render::render_sdlgpu::VerifyRainCullOverrideAndStationaryInit());

    const std::filesystem::path shader_root = locate_gpu_shader_root();
    CHECK(!shader_root.empty());
    if (shader_root.empty())
        return;

    auto backend = CreateSdlGpuRenderBackend();
    auto* sdl_gpu = dynamic_cast<RenderBackendSdlGpu*>(backend.get());
    CHECK(sdl_gpu != nullptr);
    if (!sdl_gpu)
        return;

    constexpr uint32_t kSmapSize = 256u;
    constexpr uint32_t kOutSize = 64u;
    RenderInitDesc desc{};
    desc.native_window = nullptr;
    desc.width = kOutSize;
    desc.height = kOutSize;
    if (!sdl_gpu->Create(desc))
    {
        CHECK(false);
        return;
    }

    VariantTable vt;
    std::string vt_err;
    CHECK(vt.LoadFromFile(shader_root / "variants.ltx", &vt_err));

    CompileOptions copts;
    copts.shader_root = shader_root;
    copts.enable_disk_cache = false;
    copts.global_defines = {
        MacroDefine{"SMAP_size", "256.0", false},      MacroDefine{"SSAO_QUALITY", "0", false},
        MacroDefine{"SUN_SHAFTS_QUALITY", "0", false}, MacroDefine{"SSR_QUALITY", "0", false},
        MacroDefine{"SUN_QUALITY", "0", false},        MacroDefine{"MSAA_SAMPLES", "0", false},
        MacroDefine{"SSAO_OPT_DATA", "0", false},
    };
    sdl_gpu->ShaderCache().SetVariantTable(&vt);
    sdl_gpu->ShaderCache().SetBaseCompileOptions(copts);

    const char* depth_vs_src = R"(#version 450
layout(std140, set = 1, binding = 0) uniform XRayGlobalsVS {
    mat4 m_WVP;
};
layout(location = 0) in vec3 a_pos;
void main() {
    gl_Position = m_WVP * vec4(a_pos, 1.0);
}
)";
    const char* depth_ps_src = R"(#version 450
layout(location = 0) out vec4 SV_Target0;
void main() {
    SV_Target0 = vec4(1.0);
}
)";

    std::string err;
    const SdlGpuCompiledStage* depth_vs =
        sdl_gpu->ShaderCache().GetOrCompileSource("rain_smap_vs", depth_vs_src, ShaderStage::Vertex, nullptr, &err);
    const SdlGpuCompiledStage* depth_ps =
        sdl_gpu->ShaderCache().GetOrCompileSource("rain_smap_ps", depth_ps_src, ShaderStage::Pixel, nullptr, &err);
    const SdlGpuCompiledStage* fs_vs =
        sdl_gpu->ShaderCache().GetOrCompileFile("stub_notransform_2uv", ShaderStage::Vertex, nullptr, &err);
    const SdlGpuCompiledStage* rain_ps =
        sdl_gpu->ShaderCache().GetOrCompileFile("rain_patch_normal_nomsaa", ShaderStage::Pixel, nullptr, &err);
    const SdlGpuCompiledStage* rain_new_ps =
        sdl_gpu->ShaderCache().GetOrCompileFile("rain_patch_normal_new_nomsaa", ShaderStage::Pixel, nullptr, &err);
    CHECK(depth_vs != nullptr && depth_ps != nullptr && fs_vs != nullptr && rain_ps != nullptr &&
          rain_new_ps != nullptr);
    if (!depth_vs || !depth_ps || !fs_vs || !rain_ps || !rain_new_ps)
    {
        sdl_gpu->ShaderCache().SetVariantTable(nullptr);
        sdl_gpu->Destroy();
        return;
    }

    SDL_GPUDevice* dev = sdl_gpu->GetDevice();

    // 1. Create 256x256 rt_smap_rain depth texture + color target for Pass 1.
    const RenderHandle smap_depth_h =
        sdl_gpu->CreateRenderTarget(RenderTextureDesc{kSmapSize, kSmapSize, RenderFormat::Depth24Stencil8, 1});
    const RenderHandle smap_color_h =
        sdl_gpu->CreateRenderTarget(RenderTextureDesc{kSmapSize, kSmapSize, RenderFormat::RGBA8, 1});
    const RenderHandle out_rt_h =
        sdl_gpu->CreateRenderTarget(RenderTextureDesc{kOutSize, kOutSize, RenderFormat::RGBA8, 1});
    const RenderHandle out_new_rt_h =
        sdl_gpu->CreateRenderTarget(RenderTextureDesc{kOutSize, kOutSize, RenderFormat::RGBA8, 1});

    SDL_GPUTextureFormat smap_depth_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTextureFormat rgba8_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTexture* gpu_smap_depth = sdl_gpu->GetGPUTexture(smap_depth_h, &smap_depth_fmt);
    SDL_GPUTexture* gpu_smap_color = sdl_gpu->GetGPUTexture(smap_color_h, &rgba8_fmt);
    SDL_GPUTexture* gpu_out_rt = sdl_gpu->GetGPUTexture(out_rt_h);
    SDL_GPUTexture* gpu_out_new_rt = sdl_gpu->GetGPUTexture(out_new_rt_h);
    CHECK(gpu_smap_depth && gpu_smap_color && gpu_out_rt && gpu_out_new_rt);

    auto make_f16_tex = [&]() -> SDL_GPUTexture*
    {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = kOutSize;
        ci.height = kOutSize;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        return SDL_CreateGPUTexture(dev, &ci);
    };
    SDL_GPUTexture* tex_pos = make_f16_tex();
    SDL_GPUTexture* tex_norm = make_f16_tex();
    CHECK(tex_pos != nullptr && tex_norm != nullptr);

    const RenderHandle diffuse_h = sdl_gpu->CreateTexture(RenderTextureDesc{2, 2, RenderFormat::RGBA8, 1});
    const RenderHandle waterfall_h = sdl_gpu->CreateTexture(RenderTextureDesc{2, 2, RenderFormat::RGBA8, 1});
    const RenderHandle jitter_h = sdl_gpu->CreateTexture(RenderTextureDesc{2, 2, RenderFormat::RGBA8, 1});
    const std::array<uint8_t, 16> white_px = {255, 255, 255, 255, 255, 255, 255, 255,
                                              255, 255, 255, 255, 255, 255, 255, 255};
    const std::array<uint8_t, 16> neutral_px = {128, 128, 128, 128, 128, 128, 128, 128,
                                                128, 128, 128, 128, 128, 128, 128, 128};
    CHECK(sdl_gpu->UploadTexture2D(diffuse_h, 2, 2, white_px.data(), 16));
    CHECK(sdl_gpu->UploadTexture2D(waterfall_h, 2, 2, neutral_px.data(), 16));
    CHECK(sdl_gpu->UploadTexture2D(jitter_h, 2, 2, neutral_px.data(), 16));

    SDL_GPUTexture* tex_water3d = nullptr;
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
        tex_water3d = SDL_CreateGPUTexture(dev, &ci);
        CHECK(tex_water3d != nullptr);
    }

    // Populate 64x64 G-buffer as 4 vertical X-columns (uniform in Y, invariant to Metal vs Vulkan Y-flip):
    //   [0..15]  (x < 16):      sheltered interior wall center (0.0, 2.0, 4.0), N=(1,0,0) -> occluded!
    //   [16..31] (16 <= x < 32): sheltered interior wall near ceiling edge (3.85, 2.0, 4.0), N=(1,0,0) ->
    //     old 0.25m push leaks to 4.10m > 4.0m, whereas upward-weighted normalOffset (0.04m) stays <= 3.96m < 4.0m!
    //   [32..47] (32 <= x < 48): exposed outdoor surface (8.0, 2.0, 4.0), N=(0,1,0) -> wet!
    //   [48..63] (x >= 48):     out-of-bounds surface (50.0, 2.0, 4.0), N=(1,0,0) -> in_bounds == 0 -> dry!
    std::vector<uint16_t> pos_data(size_t{kOutSize} * kOutSize * 4u);
    std::vector<uint16_t> norm_data(size_t{kOutSize} * kOutSize * 4u);
    for (uint32_t y = 0; y < kOutSize; ++y)
    {
        for (uint32_t x = 0; x < kOutSize; ++x)
        {
            const size_t idx = (size_t{y} * kOutSize + x) * 4u;
            float px = 0.0f, py = 2.0f, pz = 4.0f;
            float nx = 1.0f, ny = 0.0f, nz = 0.0f;
            if (x >= 16u && x < 32u)
            {
                px = 3.85f;
            }
            else if (x >= 32u && x < 48u)
            {
                px = 8.0f;
                nx = 0.0f;
                ny = 1.0f;
            }
            else if (x >= 48u)
            {
                px = 50.0f;
            }
            pos_data[idx + 0] = float_to_f16(px);
            pos_data[idx + 1] = float_to_f16(py);
            pos_data[idx + 2] = float_to_f16(pz);
            pos_data[idx + 3] = float_to_f16(1.0f);
            norm_data[idx + 0] = float_to_f16(nx);
            norm_data[idx + 1] = float_to_f16(ny);
            norm_data[idx + 2] = float_to_f16(nz);
            norm_data[idx + 3] = float_to_f16(1.0f);
        }
    }

    SDL_GPUSamplerCreateInfo smp_point_ci{};
    smp_point_ci.min_filter = SDL_GPU_FILTER_NEAREST;
    smp_point_ci.mag_filter = SDL_GPU_FILTER_NEAREST;
    smp_point_ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    smp_point_ci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_point_ci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_point_ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    SDL_GPUSampler* smp_point = sdl_gpu->CreateSampler(smp_point_ci, "rain_test_point");

    SDL_GPUSamplerCreateInfo smp_cmp_ci = smp_point_ci;
    smp_cmp_ci.min_filter = SDL_GPU_FILTER_LINEAR;
    smp_cmp_ci.mag_filter = SDL_GPU_FILTER_LINEAR;
    smp_cmp_ci.enable_compare = true;
    smp_cmp_ci.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    SDL_GPUSampler* smp_cmp = sdl_gpu->CreateSampler(smp_cmp_ci, "rain_test_smap_cmp");
    CHECK(smp_point != nullptr && smp_cmp != nullptr);

    // 2. Geometry: downward-facing ceiling quad at y=5, x in [-4, 4], z in [0, 8] + fullscreen triangle for Pass 2.
    struct Pos3
    {
        float x, y, z;
    };
    const std::array<Pos3, 6> ceiling_quad = {{
        {-4.0f, 5.0f, 0.0f},
        {4.0f, 5.0f, 8.0f},
        {4.0f, 5.0f, 0.0f},
        {-4.0f, 5.0f, 0.0f},
        {-4.0f, 5.0f, 8.0f},
        {4.0f, 5.0f, 8.0f},
    }};
    struct TL2uvVert
    {
        float p[4];
        float tc0[2];
        float tc1[2];
        float col[4];
    };
    const std::array<TL2uvVert, 3> fs_tri = {{
        {{-1.0f, -1.0f, 0.0f, 1.0f}, {0.0f, 1.0f}, {0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
        {{3.0f, -1.0f, 0.0f, 1.0f}, {2.0f, 1.0f}, {2.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
        {{-1.0f, 3.0f, 0.0f, 1.0f}, {0.0f, -1.0f}, {0.0f, -1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
    }};
    const RenderHandle vb_ceil = sdl_gpu->CreateBuffer(
        RenderBufferKind::Vertex, static_cast<uint32_t>(sizeof(ceiling_quad)), ceiling_quad.data());
    const RenderHandle vb_fs =
        sdl_gpu->CreateBuffer(RenderBufferKind::Vertex, static_cast<uint32_t>(sizeof(fs_tri)), fs_tri.data());

    // 3. Pipelines: Pass 1 with two-sided SDL_GPU_CULLMODE_NONE (matching ScopedCullModeOverride(CULL_NONE)).
    SdlGpuPsoDesc pso_depth_desc{};
    pso_depth_desc.vertex_shader = depth_vs;
    pso_depth_desc.fragment_shader = depth_ps;
    pso_depth_desc.vertex_buffers.push_back(
        SDL_GPUVertexBufferDescription{0, static_cast<Uint32>(sizeof(Pos3)), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
    pso_depth_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0});
    pso_depth_desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pso_depth_desc.rasterizer_state = MakeDefaultRasterizerState();
    pso_depth_desc.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pso_depth_desc.multisample_state = MakeDefaultMultisampleState();
    pso_depth_desc.depth_stencil_state = MakeDefaultDepthStencilState(true, true);
    pso_depth_desc.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pso_depth_desc.color_targets.push_back(MakeDefaultColorTargetDesc(rgba8_fmt));
    pso_depth_desc.has_depth_stencil_target = true;
    pso_depth_desc.depth_stencil_format = smap_depth_fmt;
    SDL_GPUGraphicsPipeline* pso_depth = sdl_gpu->PsoCache().GetOrCreate(pso_depth_desc, &err);

    auto make_rain_pso = [&](const SdlGpuCompiledStage* ps_stage) -> SDL_GPUGraphicsPipeline*
    {
        SdlGpuPsoDesc pd{};
        pd.vertex_shader = fs_vs;
        pd.fragment_shader = ps_stage;
        pd.vertex_buffers.push_back(SDL_GPUVertexBufferDescription{0, static_cast<Uint32>(sizeof(TL2uvVert)),
                                                                   SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
        pd.vertex_attributes.push_back(SDL_GPUVertexAttribute{3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0});
        pd.vertex_attributes.push_back(SDL_GPUVertexAttribute{8, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 16});
        pd.vertex_attributes.push_back(SDL_GPUVertexAttribute{9, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 24});
        pd.vertex_attributes.push_back(SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 32});
        pd.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pd.rasterizer_state = MakeDefaultRasterizerState();
        pd.multisample_state = MakeDefaultMultisampleState();
        pd.depth_stencil_state = MakeDefaultDepthStencilState(false, false);
        pd.color_targets.push_back(MakeDefaultColorTargetDesc(rgba8_fmt));
        return sdl_gpu->PsoCache().GetOrCreate(pd, &err);
    };
    SDL_GPUGraphicsPipeline* pso_rain = make_rain_pso(rain_ps);
    SDL_GPUGraphicsPipeline* pso_rain_new = make_rain_pso(rain_new_ps);
    CHECK(pso_depth != nullptr && pso_rain != nullptr && pso_rain_new != nullptr);

    // 4. Rain shadow matrices matching r3_R_rain.cpp + r3_rendertarget_draw_rain.cpp.
    Fmatrix mdir_view{}, mdir_proj{}, cull_xform{}, m_texel_adjust{}, m_shadow{};
    mdir_view.build_camera_dir(Fvector{0.0f, 20.0f, 4.0f}, Fvector{0.0f, -1.0f, 0.0f}, Fvector{0.0f, 0.0f, 1.0f});
    xray::render::render_sdlgpu::ComputeOrthoOffCenterLHForTest(mdir_proj, -12.0f, 12.0f, -12.0f, 12.0f, 0.0f, 40.0f);
    cull_xform.mul(mdir_proj, mdir_view);

    const float fTexelOffs = 0.5f / static_cast<float>(kSmapSize);
    const float fBias = -0.00002f;
    m_texel_adjust = {{{0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.5f + fTexelOffs,
                        0.5f + fTexelOffs, fBias, 1.0f}}};
    m_shadow.mul(m_texel_adjust, cull_xform);

    std::vector<uint8_t> depth_vs_ubo(depth_vs->metadata.uniform_buffer.byte_size, 0);
    for (const auto& c : depth_vs->metadata.uniform_buffer.constants)
    {
        if (c.name == "m_WVP")
            write_std140_mat4(depth_vs_ubo, c, cull_xform);
    }

    auto build_rain_ps_ubo = [&](const SdlGpuCompiledStage* ps_stage) -> std::vector<uint8_t>
    {
        std::vector<uint8_t> ubo(ps_stage->metadata.uniform_buffer.byte_size, 0);
        for (const auto& c : ps_stage->metadata.uniform_buffer.constants)
        {
            if (c.name == "m_shadow")
                write_std140_mat4(ubo, c, m_shadow);
            else if (c.name == "m_sunmask" || c.name == "m_V")
                write_std140_mat4x3(ubo, c, Fidentity);
            else if (c.name == "Ldynamic_dir")
                write_std140_vec4(ubo, c, 0.0f, -1.0f, 0.0f, 0.0f);
            else if (c.name == "RainDensity")
                write_std140_vec4(ubo, c, 1.0f, 0.0f, 0.0f, 0.0f);
            else if (c.name == "RainFallof")
                write_std140_vec4(ubo, c, 12.0f, 25.0f, 0.0f, 0.0f);
            else if (c.name == "timers")
                write_std140_vec4(ubo, c, 0.5f, 0.5f, 0.5f, 0.5f);
        }
        return ubo;
    };

    const std::vector<uint8_t> rain_ps_ubo = build_rain_ps_ubo(rain_ps);
    const std::vector<uint8_t> rain_new_ps_ubo = build_rain_ps_ubo(rain_new_ps);

    if (pso_depth && pso_rain && pso_rain_new && tex_pos && tex_norm && tex_water3d && smp_point && smp_cmp)
    {
        auto& tape = sdl_gpu->CommandTape();
        tape.BeginFrame();

        tape.QueueTextureUpload(tex_pos, kOutSize, kOutSize, 1, 0, 0, pos_data.data(),
                                static_cast<uint32_t>(pos_data.size() * sizeof(uint16_t)), false);
        tape.QueueTextureUpload(tex_norm, kOutSize, kOutSize, 1, 0, 0, norm_data.data(),
                                static_cast<uint32_t>(norm_data.size() * sizeof(uint16_t)), false);
        const std::array<uint8_t, 32> water3d_px = {
            128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
            128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
        };
        tape.QueueTextureUpload(tex_water3d, 2, 2, 2, 0, 0, water3d_px.data(), static_cast<uint32_t>(water3d_px.size()),
                                false);

        // Pass 1: render downward-facing single-sided ceiling quad into 256x256 rt_smap_rain.
        SdlGpuPassTargetKey smap_key{};
        smap_key.color[0] = gpu_smap_color;
        smap_key.depth = gpu_smap_depth;
        smap_key.target_w = kSmapSize;
        smap_key.target_h = kSmapSize;
        tape.RecordClearRT(gpu_smap_color, SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f});
        tape.RecordClearZB(gpu_smap_depth, 1.0f, true, 0);

        SdlGpuDrawRecord smap_dc{};
        smap_dc.pipeline = pso_depth;
        smap_dc.viewport =
            SDL_GPUViewport{0.0f, 0.0f, static_cast<float>(kSmapSize), static_cast<float>(kSmapSize), 0.0f, 1.0f};
        smap_dc.vb = sdl_gpu->GetGPUBuffer(vb_ceil);
        smap_dc.vertex_count = 6;
        tape.RecordDraw(smap_key, smap_dc, depth_vs_ubo.data(), static_cast<uint32_t>(depth_vs_ubo.size()), true,
                        nullptr, 0, false, nullptr, 0, nullptr, 0);

        // Pass 2: sample rt_smap_rain with rain_patch_normal_nomsaa & rain_patch_normal_new_nomsaa.
        auto record_rain_pass = [&](SDL_GPUTexture* out_tex, SDL_GPUGraphicsPipeline* pso,
                                    const SdlGpuCompiledStage* ps_stage, const std::vector<uint8_t>& ubo)
        {
            SdlGpuPassTargetKey key{};
            key.color[0] = out_tex;
            key.target_w = kOutSize;
            key.target_h = kOutSize;
            tape.RecordClearRT(out_tex, SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f});

            SdlGpuDrawRecord dc{};
            dc.pipeline = pso;
            dc.viewport =
                SDL_GPUViewport{0.0f, 0.0f, static_cast<float>(kOutSize), static_cast<float>(kOutSize), 0.0f, 1.0f};
            dc.vb = sdl_gpu->GetGPUBuffer(vb_fs);
            dc.vertex_count = 3;

            std::vector<SDL_GPUTextureSamplerBinding> ps_samplers(ps_stage->metadata.samplers.size());
            for (const auto& sdesc : ps_stage->metadata.samplers)
            {
                if (sdesc.name == "s_position")
                    ps_samplers[sdesc.slot] = SDL_GPUTextureSamplerBinding{tex_pos, smp_point};
                else if (sdesc.name == "s_normal")
                    ps_samplers[sdesc.slot] = SDL_GPUTextureSamplerBinding{tex_norm, smp_point};
                else if (sdesc.name == "s_diffuse")
                    ps_samplers[sdesc.slot] =
                        SDL_GPUTextureSamplerBinding{sdl_gpu->GetGPUTexture(diffuse_h), smp_point};
                else if (sdesc.name == "s_smap")
                    ps_samplers[sdesc.slot] = SDL_GPUTextureSamplerBinding{gpu_smap_depth, smp_cmp};
                else if (sdesc.name == "s_water")
                    ps_samplers[sdesc.slot] = SDL_GPUTextureSamplerBinding{tex_water3d, smp_point};
                else if (sdesc.name == "s_waterFall")
                    ps_samplers[sdesc.slot] =
                        SDL_GPUTextureSamplerBinding{sdl_gpu->GetGPUTexture(waterfall_h), smp_point};
                else
                    ps_samplers[sdesc.slot] = SDL_GPUTextureSamplerBinding{sdl_gpu->GetGPUTexture(jitter_h), smp_point};
            }

            tape.RecordDraw(key, dc, nullptr, 0, false, ubo.data(), static_cast<uint32_t>(ubo.size()), true, nullptr, 0,
                            ps_samplers.data(), static_cast<uint32_t>(ps_samplers.size()));
        };

        record_rain_pass(gpu_out_rt, pso_rain, rain_ps, rain_ps_ubo);
        record_rain_pass(gpu_out_new_rt, pso_rain_new, rain_new_ps, rain_new_ps_ubo);
        CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));

        auto verify_columns = [&](RenderHandle rt_h)
        {
            std::vector<uint8_t> rgba;
            CHECK(sdl_gpu->ReadbackFrame(rt_h, kOutSize, kOutSize, rgba));
            CHECK_EQ(rgba.size(), size_t{kOutSize} * kOutSize * 4u);
            if (rgba.size() != size_t{kOutSize} * kOutSize * 4u)
                return;

            const auto alpha_at = [&](uint32_t x, uint32_t y) -> uint8_t
            { return rgba[(size_t{y} * kOutSize + x) * 4u + 3u]; };

            constexpr uint32_t kMidY = kOutSize / 2u;
            // Sheltered wall center (x=8) and ceiling-edge wall (x=24): suppressed to 0.
            CHECK(alpha_at(8u, kMidY) <= uint8_t{5});
            CHECK(alpha_at(24u, kMidY) <= uint8_t{5});
            // Exposed outdoor surface (x=40): wet (> 0.8 -> > 200).
            CHECK(alpha_at(40u, kMidY) >= uint8_t{200});
            // Out-of-bounds surface (x=56): clipped to 0 by in_bounds.
            CHECK(alpha_at(56u, kMidY) <= uint8_t{5});
        };

        verify_columns(out_rt_h);
        verify_columns(out_new_rt_h);
    }

    SDL_WaitForGPUIdle(dev);
    if (tex_water3d)
        SDL_ReleaseGPUTexture(dev, tex_water3d);
    if (tex_norm)
        SDL_ReleaseGPUTexture(dev, tex_norm);
    if (tex_pos)
        SDL_ReleaseGPUTexture(dev, tex_pos);
    sdl_gpu->DestroySampler(smp_cmp);
    sdl_gpu->DestroySampler(smp_point);
    sdl_gpu->DestroyBuffer(vb_fs);
    sdl_gpu->DestroyBuffer(vb_ceil);
    sdl_gpu->DestroyTexture(jitter_h);
    sdl_gpu->DestroyTexture(waterfall_h);
    sdl_gpu->DestroyTexture(diffuse_h);
    sdl_gpu->DestroyRenderTarget(out_new_rt_h);
    sdl_gpu->DestroyRenderTarget(out_rt_h);
    sdl_gpu->DestroyRenderTarget(smap_color_h);
    sdl_gpu->DestroyRenderTarget(smap_depth_h);
    sdl_gpu->ShaderCache().SetVariantTable(nullptr);
    sdl_gpu->Destroy();
}
} // namespace

namespace xray::render::render_sdlgpu
{
// Defined in src/render/backend_sdl_gpu/shared/dxImGuiRender.cpp (xrImGuiSDLGPU is PRIVATE to xrRender_SDLGPU).
[[nodiscard]] bool VerifyImGuiDeviceReset();
// Defined in src/render/backend_sdl_gpu/SdlGpuHW.cpp (CHW is PRIVATE to xrRender_SDLGPU).
[[nodiscard]] bool VerifyShaderMetaUnregisterEvictsPsoCache();
// Defined in src/render/backend_sdl_gpu/shared/DetailManager.cpp.
[[nodiscard]] bool VerifyDetailManagerContinuousFade();
// Defined in src/render/backend_sdl_gpu/SdlGpuDetailManager_VS.cpp.
[[nodiscard]] bool VerifyDetailManagerTimeWrap();
} // namespace xray::render::render_sdlgpu

namespace
{
void test_imgui_device_reset_recreates_tex_transfer_buffer()
{
    CHECK(xray::render::render_sdlgpu::VerifyImGuiDeviceReset());
}

void test_shader_meta_unregister_evicts_pso_cache()
{
    CHECK(xray::render::render_sdlgpu::VerifyShaderMetaUnregisterEvictsPsoCache());
}

struct EnvVarGuard
{
    const char* name;
    std::optional<std::string> prev;

    explicit EnvVarGuard(const char* env_name) : name(env_name)
    {
        if (const char* cur = std::getenv(name))
            prev = cur;
    }

    ~EnvVarGuard()
    {
        if (prev.has_value())
            setenv(name, prev->c_str(), 1);
        else
            unsetenv(name);
    }

    EnvVarGuard(const EnvVarGuard&) = delete;
    EnvVarGuard& operator=(const EnvVarGuard&) = delete;
};

struct ValidationLogCapture
{
    std::vector<std::string> lines;
    LogCallback prev_cb{};

    static void OnLog(void* ctx, const char* s)
    {
        auto* self = static_cast<ValidationLogCapture*>(ctx);
        if (s)
            self->lines.emplace_back(s);
        if (self->prev_cb)
            self->prev_cb(s);
    }

    ValidationLogCapture() : prev_cb(SetLogCB(LogCallback(&ValidationLogCapture::OnLog, this))) {}
    ~ValidationLogCapture() { SetLogCB(prev_cb); }

    ValidationLogCapture(const ValidationLogCapture&) = delete;
    ValidationLogCapture& operator=(const ValidationLogCapture&) = delete;

    [[nodiscard]] bool HasInitLineWithValidation(bool expected) const
    {
        const std::string needle = expected ? "validation=1" : "validation=0";
        for (const auto& line : lines)
        {
            if (line.find("[sdl][gpu][info]: initialized") != std::string::npos &&
                line.find(needle) != std::string::npos)
                return true;
        }
        return false;
    }
};

void test_env_validation_flag_forces_debug_mode()
{
#ifdef DEBUG
    static_assert(SdlGpuHW::DEFAULT_DEBUG_MODE);
#else
    static_assert(!SdlGpuHW::DEFAULT_DEBUG_MODE);
#endif

    EnvVarGuard env_guard("XR_SDL_GPU_VALIDATION");
    ValidationLogCapture capture;

    unsetenv("XR_SDL_GPU_VALIDATION");
    {
        SdlGpuHW hw;
        if (!hw.CreateDevice(nullptr, false))
        {
            CHECK(false);
            return;
        }
        CHECK(capture.HasInitLineWithValidation(false));
        hw.DestroyDevice();
    }

    capture.lines.clear();
    setenv("XR_SDL_GPU_VALIDATION", "0", 1);
    {
        SdlGpuHW hw;
        CHECK(hw.CreateDevice(nullptr, false));
        CHECK(capture.HasInitLineWithValidation(false));
        hw.DestroyDevice();
    }

    capture.lines.clear();
    setenv("XR_SDL_GPU_VALIDATION", "1", 1);
    {
        SdlGpuHW hw;
        CHECK(hw.CreateDevice(nullptr, false));
        CHECK(capture.HasInitLineWithValidation(true));
        hw.DestroyDevice();
    }
}

void test_pso_manifest_roundtrip_and_corruption()
{
    xr_test::TempDir tmp("pso_manifest");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;

    const std::filesystem::path shader_dir = tmp.path() / "shaders";
    const std::filesystem::path manifest_path = tmp.path() / "shader_cache" / "pso_manifest.bin";
    std::filesystem::create_directories(shader_dir);
    std::filesystem::create_directories(manifest_path.parent_path());
    xr_test::WriteFile(shader_dir / "manifest_test.vs", R"(#version 450
layout(location = 0) in vec3 a_pos;
void main() { gl_Position = vec4(a_pos, 1.0); }
)");
    xr_test::WriteFile(shader_dir / "manifest_test.ps", R"(#version 450
layout(location = 0) out vec4 o_col;
void main() { o_col = vec4(0.2, 0.4, 0.6, 1.0); }
)");

    VariantTable vt;
    std::string vt_err;
    CHECK(vt.LoadFromMemory("[variants]\nmanifest_test.vs = manifest_test.vs\nmanifest_test.ps = manifest_test.ps\n",
                            &vt_err));

    auto create_and_init_backend = [&](std::unique_ptr<IRenderBackend>& out_iface) -> RenderBackendSdlGpu*
    {
        out_iface = CreateSdlGpuRenderBackend();
        auto* gpu = dynamic_cast<RenderBackendSdlGpu*>(out_iface.get());
        if (!gpu)
            return nullptr;
        RenderInitDesc desc{};
        desc.native_window = nullptr;
        desc.width = 32;
        desc.height = 32;
        if (!gpu->Create(desc))
            return nullptr;
        CompileOptions opts;
        opts.shader_root = shader_dir;
        opts.enable_disk_cache = false;
        gpu->ShaderCache().SetVariantTable(&vt);
        gpu->ShaderCache().SetBaseCompileOptions(opts);
        return gpu;
    };

    const TargetFormat target_fmt = [&]() -> TargetFormat
    {
        std::unique_ptr<IRenderBackend> probe_iface;
        auto* probe = create_and_init_backend(probe_iface);
        const TargetFormat fmt = probe ? probe->GetHW().CompilerTargetFormat() : TargetFormat::SPIRV;
        if (probe)
            probe->Destroy();
        return fmt;
    }();

    std::string vs_cache_key;
    std::string ps_cache_key;

    // 1. Cold run: compile shaders, create PSO, persist pso_manifest.bin atomically.
    {
        std::unique_ptr<IRenderBackend> iface;
        auto* gpu = create_and_init_backend(iface);
        CHECK(gpu != nullptr);
        if (!gpu)
            return;

        std::string err;
        const SdlGpuCompiledStage* vs =
            gpu->ShaderCache().GetOrCompileFile("manifest_test", ShaderStage::Vertex, nullptr, &err);
        const SdlGpuCompiledStage* ps =
            gpu->ShaderCache().GetOrCompileFile("manifest_test", ShaderStage::Pixel, nullptr, &err);
        CHECK(vs != nullptr);
        CHECK(ps != nullptr);
        if (vs && ps)
        {
            vs_cache_key = vs->metadata.cache_key;
            ps_cache_key = ps->metadata.cache_key;

            SdlGpuPsoDesc desc{};
            desc.vertex_shader = vs;
            desc.fragment_shader = ps;
            SDL_GPUVertexBufferDescription vb{};
            vb.slot = 0;
            vb.pitch = 12;
            vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
            desc.vertex_buffers.push_back(vb);
            SDL_GPUVertexAttribute va{};
            va.location = 0;
            va.buffer_slot = 0;
            va.format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
            va.offset = 0;
            desc.vertex_attributes.push_back(va);
            desc.color_targets.push_back(MakeDefaultColorTargetDesc(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));

            SDL_GPUGraphicsPipeline* pso = gpu->PsoCache().GetOrCreate(desc, &err);
            CHECK(pso != nullptr);
            CHECK_EQ(gpu->PsoCache().CachedPipelineCount(), size_t{1});
            CHECK(gpu->PsoCache().SaveManifest(manifest_path, target_fmt));
            CHECK(std::filesystem::exists(manifest_path));
            std::filesystem::path leftover_tmp = manifest_path;
            leftover_tmp += ".tmp";
            CHECK(!std::filesystem::exists(leftover_tmp));
        }

        gpu->ShaderCache().SetVariantTable(nullptr);
        gpu->Destroy();
    }

    // 2. Warm run: fresh PSO cache warms from pso_manifest.bin cleanly with zero [sdl][gpu][error] logs.
    ValidationLogCapture log_capture;
    {
        std::unique_ptr<IRenderBackend> iface;
        auto* gpu = create_and_init_backend(iface);
        CHECK(gpu != nullptr);
        if (!gpu)
            return;

        const auto resolve = [&](const SdlGpuPsoStageKey& key) -> const SdlGpuCompiledStage*
        {
            const SdlGpuCompiledStage* st = gpu->ShaderCache().GetOrCompileFile(key.logical_name, key.stage, nullptr,
                                                                                nullptr, /*quiet_probe=*/true);
            if (!st || (!key.cache_key.empty() && st->metadata.cache_key != key.cache_key))
                return nullptr;
            return st;
        };

        const SdlGpuPsoManifestStats st = gpu->PsoCache().WarmupFromManifest(manifest_path, target_fmt, resolve);
        CHECK(st.ok);
        CHECK_EQ(st.loaded, size_t{1});
        CHECK_EQ(st.warmed, size_t{1});
        CHECK_EQ(st.skipped, size_t{0});
        CHECK_EQ(gpu->PsoCache().CachedPipelineCount(), size_t{1});

        // Wrong target format must skip silently without errors.
        const TargetFormat wrong_fmt = (target_fmt == TargetFormat::SPIRV) ? TargetFormat::MSL : TargetFormat::SPIRV;
        SdlGpuPsoCache fresh_cache;
        fresh_cache.Initialize(gpu->GetDevice());
        const SdlGpuPsoManifestStats wrong_st = fresh_cache.WarmupFromManifest(manifest_path, wrong_fmt, resolve);
        CHECK(!wrong_st.ok);
        CHECK_EQ(wrong_st.warmed, size_t{0});
        CHECK_EQ(fresh_cache.CachedPipelineCount(), size_t{0});

        // Missing/stale shader cache_key must skip silently without errors.
        const SdlGpuPsoManifestStats stale_st = fresh_cache.WarmupFromManifest(
            manifest_path, target_fmt, [](const SdlGpuPsoStageKey&) -> const SdlGpuCompiledStage* { return nullptr; });
        CHECK(stale_st.ok);
        CHECK_EQ(stale_st.loaded, size_t{1});
        CHECK_EQ(stale_st.warmed, size_t{0});
        CHECK_EQ(stale_st.skipped, size_t{1});

        // Corrupt & truncated manifest resilience: must fail safely with zero [sdl][gpu][error] noise.
        std::vector<uint8_t> bytes;
        {
            std::ifstream in(manifest_path, std::ios::binary | std::ios::ate);
            const auto sz = in.tellg();
            CHECK(in.is_open() && sz > 32);
            if (in.is_open() && sz > 32)
            {
                bytes.resize(static_cast<size_t>(sz));
                in.seekg(0);
                in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
            }
        }
        if (bytes.size() > 32)
        {
            const std::filesystem::path corrupt_path = tmp.path() / "shader_cache" / "corrupt_manifest.bin";
            {
                auto flipped = bytes;
                flipped.back() ^= 0x5Au;
                std::ofstream out(corrupt_path, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<const char*>(flipped.data()), static_cast<std::streamsize>(flipped.size()));
            }
            const SdlGpuPsoManifestStats corrupt_st = fresh_cache.WarmupFromManifest(corrupt_path, target_fmt, resolve);
            CHECK(!corrupt_st.ok);
            CHECK_EQ(fresh_cache.CachedPipelineCount(), size_t{0});

            const std::filesystem::path trunc_path = tmp.path() / "shader_cache" / "trunc_manifest.bin";
            {
                std::ofstream out(trunc_path, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size() / 2));
            }
            const SdlGpuPsoManifestStats trunc_st = fresh_cache.WarmupFromManifest(trunc_path, target_fmt, resolve);
            CHECK(!trunc_st.ok);
            CHECK_EQ(fresh_cache.CachedPipelineCount(), size_t{0});
        }

        fresh_cache.Shutdown();
        gpu->ShaderCache().SetVariantTable(nullptr);
        gpu->Destroy();
    }

    for (const auto& line : log_capture.lines)
    {
        CHECK(line.find("[sdl][gpu][error]") == std::string::npos);
    }
    CHECK(!vs_cache_key.empty());
    CHECK(!ps_cache_key.empty());
}

void test_detail_manager_continuous_fade_and_wave_wrap()
{
    // 1. Bounded [0, PI_MUL_2) wind/wave time wrap across 100,000+ simulated seconds.
    CHECK(xray::render::render_sdlgpu::VerifyDetailManagerTimeWrap());

    // 2. Continuous per-frame slot fade update without 15-30 frame freezing.
    CHECK(xray::render::render_sdlgpu::VerifyDetailManagerContinuousFade());

    // 3. common.h calc_cyclic(x) compiles cleanly to both SPIR-V and MSL and has C1 continuity across x = 1.0.
    const std::filesystem::path gpu_shaders_dir = []() -> std::filesystem::path
    {
        std::error_code ec;
        const std::array<std::filesystem::path, 2> seeds = {
            std::filesystem::path(__FILE__).parent_path(),
            std::filesystem::current_path(ec),
        };
        for (const auto& seed : seeds)
        {
            std::filesystem::path cur = seed;
            for (int depth = 0; depth < 8 && !cur.empty(); ++depth)
            {
                const std::filesystem::path candidate = cur / "res" / "gamedata" / "shaders" / "gpu";
                if (std::filesystem::is_directory(candidate, ec) &&
                    std::filesystem::exists(candidate / "shared" / "common.h", ec))
                {
                    return candidate;
                }
                const std::filesystem::path parent = cur.parent_path();
                if (parent == cur)
                    break;
                cur = parent;
            }
        }
        return {};
    }();
    CHECK(!gpu_shaders_dir.empty());
    if (gpu_shaders_dir.empty())
        return;

    const char* cyclic_vs_src = R"(#version 450
#include "shared/common.h"
layout(location = 0) in vec2 a_pos;
layout(location = 0) out vec2 v_uv;
void main()
{
    float wave = calc_cyclic(a_pos.x);
    gl_Position = vec4(a_pos.x, a_pos.y + 0.0 * wave, 0.0, 1.0);
    v_uv = a_pos * 0.5 + 0.5;
}
)";

    ShaderCompiler compiler;
    CompileOptions spirv_opts{};
    spirv_opts.target = TargetFormat::SPIRV;
    spirv_opts.shader_root = gpu_shaders_dir;
    spirv_opts.enable_disk_cache = false;

    CompileOptions msl_opts = spirv_opts;
    msl_opts.target = TargetFormat::MSL;

    const CompileResult vs_spirv =
        compiler.CompileSource("calc_cyclic_probe.vs", cyclic_vs_src, ShaderStage::Vertex, spirv_opts);
    CHECK(vs_spirv.ok);
    CHECK(!vs_spirv.shader.bytecode.empty());

    const CompileResult vs_msl =
        compiler.CompileSource("calc_cyclic_probe.vs", cyclic_vs_src, ShaderStage::Vertex, msl_opts);
    CHECK(vs_msl.ok);
    CHECK(!vs_msl.shader.bytecode.empty());
    if (vs_msl.ok)
    {
        const std::string msl_text(vs_msl.shader.bytecode.begin(), vs_msl.shader.bytecode.end());
        CHECK(msl_text.find("cos(") != std::string::npos);
        CHECK(msl_text.find("sqrt2") == std::string::npos);
    }

    VariantTable variants;
    std::string vt_err;
    CHECK(variants.LoadFromFile(gpu_shaders_dir / "variants.ltx", &vt_err));
    const CompileResult detail_spirv =
        compiler.CompileFile("deffer_detail_w_flat", ShaderStage::Vertex, &variants, spirv_opts);
    CHECK(detail_spirv.ok);
    const CompileResult detail_msl =
        compiler.CompileFile("deffer_detail_w_flat", ShaderStage::Vertex, &variants, msl_opts);
    CHECK(detail_msl.ok);

    // Execute GPU evaluation of common.h calc_cyclic(x) across wrap boundary x = 1.0.
    auto backend_iface = CreateSdlGpuRenderBackend();
    auto* gpu = dynamic_cast<RenderBackendSdlGpu*>(backend_iface.get());
    CHECK(gpu != nullptr);
    if (!gpu)
        return;

    constexpr uint32_t kOutW = 4;
    constexpr uint32_t kOutH = 1;
    RenderInitDesc init_desc{};
    init_desc.native_window = nullptr;
    init_desc.width = kOutW;
    init_desc.height = kOutH;
    if (!gpu->Create(init_desc))
    {
        CHECK(false);
        return;
    }

    CompileOptions backend_opts{};
    backend_opts.shader_root = gpu_shaders_dir;
    backend_opts.enable_disk_cache = false;
    gpu->ShaderCache().SetBaseCompileOptions(backend_opts);

    const char* eval_ps_src = R"(#version 450
#include "shared/common.h"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 SV_Target0;
void main()
{
    if (v_uv.x < 0.25)
    {
        SV_Target0 = vec4(0.5 + 0.5 * calc_cyclic(0.0), 0.5 + 0.5 * calc_cyclic(0.5),
                          0.5 + 0.5 * calc_cyclic(0.25), 1.0);
    }
    else if (v_uv.x < 0.50)
    {
        const float h = 0.002;
        float d_left = (calc_cyclic(1.0) - calc_cyclic(1.0 - h)) / h;
        float d_right = (calc_cyclic(1.0 + h) - calc_cyclic(1.0)) / h;
        SV_Target0 = vec4(clamp(abs(d_left) / 10.0, 0.0, 1.0), clamp(abs(d_right) / 10.0, 0.0, 1.0),
                          clamp(abs(d_left - d_right) / 16.0, 0.0, 1.0), 1.0);
    }
    else if (v_uv.x < 0.75)
    {
        SV_Target0 = vec4(clamp(abs(calc_cyclic(0.37) - calc_cyclic(1.37)), 0.0, 1.0),
                          clamp(abs(calc_cyclic(0.81) - calc_cyclic(2.81)), 0.0, 1.0),
                          0.5 + 0.5 * calc_cyclic(1.0), 1.0);
    }
    else
    {
        const float h = 0.002;
        float d_left = (calc_cyclic(2.0) - calc_cyclic(2.0 - h)) / h;
        float d_right = (calc_cyclic(2.0 + h) - calc_cyclic(2.0)) / h;
        SV_Target0 = vec4(0.0, 0.0, clamp(abs(d_left - d_right) / 16.0, 0.0, 1.0), 1.0);
    }
}
)";

    std::string sh_err;
    const SdlGpuCompiledStage* vs = gpu->ShaderCache().GetOrCompileSource("calc_cyclic_eval.vs", cyclic_vs_src,
                                                                          ShaderStage::Vertex, nullptr, &sh_err);
    const SdlGpuCompiledStage* ps =
        gpu->ShaderCache().GetOrCompileSource("calc_cyclic_eval.ps", eval_ps_src, ShaderStage::Pixel, nullptr, &sh_err);
    CHECK(vs != nullptr && ps != nullptr);

    RenderTextureDesc rt_desc{};
    rt_desc.width = kOutW;
    rt_desc.height = kOutH;
    rt_desc.format = RenderFormat::RGBA8;
    const RenderHandle rt_h = gpu->CreateRenderTarget(rt_desc);
    CHECK(rt_h != INVALID_RENDER_HANDLE);

    struct Pos2
    {
        float x, y;
    };
    const std::array<Pos2, 3> tri = {{{-1.0f, -1.0f}, {3.0f, -1.0f}, {-1.0f, 3.0f}}};
    const RenderHandle vb_h =
        gpu->CreateBuffer(RenderBufferKind::Vertex, static_cast<uint32_t>(sizeof(tri)), tri.data());
    CHECK(vb_h != INVALID_RENDER_HANDLE);

    SDL_GPUTextureFormat rt_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTexture* gpu_rt = gpu->GetGPUTexture(rt_h, &rt_fmt);
    SDL_GPUBuffer* gpu_vb = gpu->GetGPUBuffer(vb_h);

    if (vs && ps && gpu_rt && gpu_vb)
    {
        SdlGpuPsoDesc pso_desc{};
        pso_desc.vertex_shader = vs;
        pso_desc.fragment_shader = ps;
        pso_desc.vertex_buffers.push_back(
            SDL_GPUVertexBufferDescription{0, static_cast<Uint32>(sizeof(Pos2)), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
        pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0});
        pso_desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pso_desc.rasterizer_state = MakeDefaultRasterizerState();
        pso_desc.multisample_state = MakeDefaultMultisampleState();
        pso_desc.depth_stencil_state = MakeDefaultDepthStencilState(false, false);
        pso_desc.color_targets.push_back(MakeDefaultColorTargetDesc(rt_fmt));

        std::string pso_err;
        SDL_GPUGraphicsPipeline* pso = gpu->PsoCache().GetOrCreate(pso_desc, &pso_err);
        CHECK(pso != nullptr);
        if (pso)
        {
            CHECK(gpu->BeginFrame());
            SDL_GPUCommandBuffer* cmd = gpu->CurrentCommandBuffer();
            CHECK(cmd != nullptr);

            SDL_GPUColorTargetInfo target{};
            target.texture = gpu_rt;
            target.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
            target.load_op = SDL_GPU_LOADOP_CLEAR;
            target.store_op = SDL_GPU_STOREOP_STORE;

            SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
            CHECK(pass != nullptr);
            if (pass)
            {
                const SDL_GPUViewport vp{0.0f, 0.0f, static_cast<float>(kOutW), static_cast<float>(kOutH), 0.0f, 1.0f};
                const SDL_Rect sc{0, 0, static_cast<int>(kOutW), static_cast<int>(kOutH)};
                SDL_SetGPUViewport(pass, &vp);
                SDL_SetGPUScissor(pass, &sc);
                SDL_BindGPUGraphicsPipeline(pass, pso);
                const SDL_GPUBufferBinding vb_bind{gpu_vb, 0};
                SDL_BindGPUVertexBuffers(pass, 0, &vb_bind, 1);
                SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
                SDL_EndGPURenderPass(pass);
            }
            gpu->EndFrame();

            std::vector<uint8_t> rgba;
            CHECK(gpu->ReadbackFrame(rt_h, kOutW, kOutH, rgba));
            CHECK_EQ(rgba.size(), size_t{kOutW} * kOutH * 4u);
            if (rgba.size() == size_t{kOutW} * kOutH * 4u)
            {
                // Pixel 0: cos(0)=+1 (255), cos(pi)=-1 (0), cos(pi/2)=0 (128).
                CHECK(rgba[0] >= uint8_t{253});
                CHECK(rgba[1] <= uint8_t{2});
                CHECK(std::abs(static_cast<int>(rgba[2]) - 128) <= 2);

                // Pixel 1: C1 continuity at x = 1.0 (left/right slopes near 0, jump near 0).
                CHECK(rgba[4] <= uint8_t{3});
                CHECK(rgba[5] <= uint8_t{3});
                CHECK(rgba[6] <= uint8_t{3});

                // Pixel 2: period-1 parity and calc_cyclic(1.0) == +1.0.
                CHECK(rgba[8] <= uint8_t{2});
                CHECK(rgba[9] <= uint8_t{2});
                CHECK(rgba[10] >= uint8_t{253});

                // Pixel 3: C1 continuity at x = 2.0.
                CHECK(rgba[14] <= uint8_t{3});
            }
        }
    }

    gpu->DestroyBuffer(vb_h);
    gpu->DestroyRenderTarget(rt_h);
    gpu->Destroy();
}
} // namespace

int main(int argc, char** argv)
{
    CHECK(xray::render::render_sdlgpu::VerifyDsgraphPassSortStrictWeakOrdering());
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--dsgraph-sort-only") == 0)
            return xr_test::finish("sdl_gpu_offscreen_test");
    }

    ensure_offscreen_video_hint();
    test_depth_stencil_fallback_and_window_flags();
    test_module_and_video_ownership();
    test_env_validation_flag_forces_debug_mode();
    test_shader_fallback_disallowed_and_textured_draw();
    test_small_and_bcn_mip_texture_uploads();
    test_resource_member_alignment();
    test_viewport_and_scissor_clamping_debug_device();
    test_screen_res_refresh_and_luminance_8x8_fill();
    test_pos_decompress_and_texgen_parity();
    test_reset_ctable_and_multicontext_state();
    test_depth_occlusion_ubo_src_and_negative_pso_cache();
    test_vsync_present_mode_resolution();
    test_rain_and_sun_ortho_zero_to_one_z();
    test_rain_wrap_indoor_cover_and_roof_overshoot();
    test_command_tape_pending_clear_coalescing_and_ordering();
    test_shader_cache_schema_version_bumped();
    test_rain_bounding_sphere_covers_wide_aspect_frustum();
    test_rain_shadow_two_sided_ceiling_occludes_vertical_wall();
    test_imgui_device_reset_recreates_tex_transfer_buffer();
    test_shader_meta_unregister_evicts_pso_cache();
    test_pso_manifest_roundtrip_and_corruption();
    test_detail_manager_continuous_fade_and_wave_wrap();
    CHECK(xray::render::render_sdlgpu::VerifyTextureSlotHygieneAndFeedbackGuard());
    CHECK(xray::render::render_sdlgpu::VerifyGameSaveDdsThumbnailTest());
    CHECK(xray::render::render_sdlgpu::VerifyDeferredLightSectorAndSubspaceBounds());
    CHECK(xray::render::render_sdlgpu::VerifyBufferUtilsAtomicRefcounting());
    return xr_test::finish("sdl_gpu_offscreen_test");
}
