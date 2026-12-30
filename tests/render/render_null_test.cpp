// CTest `render_null` (M3.3 #35): L2 `render` contracts without a GPU. RenderFrontend frame tick
// and per-frame data, the `renderer_null` module, the null IRenderBackend device / frame /
// resource lifecycle, and a link check of xrParticles (PAPI) against L0 only.

#include "common/xr_test.hpp"

#include "xrCore/xrCore.h"
#include "xrCore/Animation/Bone.hpp"
#include "xrCore/FMesh.hpp"
#include "xrCore/FS.h"
#include "vfs/xr_ini.h"

#include "render/IRenderFrontend.hpp"
#include "render/RenderBackendNull.hpp"
#include "render/RendererModule.hpp"

#include "Include/xrRender/IRender.h"
#include "Include/xrRender/EnvironmentRender.h"
#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/FontRender.h"
#include "Include/xrRender/ImGuiRender.h"
#include "Include/xrRender/Kinematics.h"
#include "Include/xrRender/KinematicsAnimated.h"
#include "Include/xrRender/LensFlareRender.h"
#include "Include/xrRender/ObjectSpaceRender.h"
#include "Include/xrRender/ParticleCustom.h"
#include "Include/xrRender/RainRender.h"
#include "Include/xrRender/RenderFactory.h"
#include "Include/xrRender/RenderVisual.h"
#include "Include/xrRender/StatGraphRender.h"
#include "Include/xrRender/ThunderboltDescRender.h"
#include "Include/xrRender/ThunderboltRender.h"
#include "Include/xrRender/UISequenceVideoItem.h"
#include "Include/xrRender/UIShader.h"
#include "Include/xrRender/WallMarkArray.h"
#include "xrParticles/psystem.h"

#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <thread>

using namespace xray::render;

namespace
{
class FakeConsoleSink final : public IRenderConsoleSink
{
public:
    void Execute(const char*) override {}
    void PrintLine(const char*) override {}
};

class FakeScriptRegistrar final : public IShaderScriptRegistrar
{
public:
    bool Initialize(Exporter) override { return true; }
    void Shutdown() override {}
    void LoadFileIntoNamespace(const char*, const char*) override {}
    bool HasFunction(const char*, const char*) override { return false; }
    const char* GlobalNamespace() const override { return "_G"; }
    lua_State* GetLuaState() override { return nullptr; }
};

RenderInitDesc make_desc(uint32_t w = 640, uint32_t h = 480)
{
    RenderInitDesc d{};
    d.width = w;
    d.height = h;
    return d;
}

void test_frontend_defaults_and_frame_data()
{
    const auto frontend = CreateRenderFrontend();
    CHECK(frontend != nullptr);
    if (!frontend)
        return;

    CHECK(frontend->GetBackend() == nullptr);
    CHECK_EQ(frontend->GetTickedFrames(), 0u);
    frontend->TickFrame(); // no backend bound: counts the frame, forwards nothing
    CHECK_EQ(frontend->GetTickedFrames(), 1u);

    RenderSceneView view{};
    view.camera_position.set(1.f, 2.f, 3.f);
    view.fov_deg = 67.5f;
    view.frame = 42;
    frontend->SetSceneView(view);
    CHECK_NEAR(frontend->GetSceneView().camera_position.y, 2.f, 0.f);
    CHECK_NEAR(frontend->GetSceneView().fov_deg, 67.5f, 0.f);
    CHECK_EQ(frontend->GetSceneView().frame, 42u);

    RenderEnvFrame env{};
    env.fog_far = 300.f;
    env.main_menu_active = true;
    frontend->SetEnvFrame(env);
    CHECK_NEAR(frontend->GetEnvFrame().fog_far, 300.f, 0.f);
    CHECK(frontend->GetEnvFrame().main_menu_active);

    FakeConsoleSink console;
    FakeScriptRegistrar scripts;
    frontend->SetConsoleSink(&console);
    frontend->SetShaderScriptRegistrar(&scripts);
    CHECK(frontend->GetConsoleSink() == &console);
    CHECK(frontend->GetShaderScriptRegistrar() == &scripts);
    frontend->SetConsoleSink(nullptr);
    frontend->SetShaderScriptRegistrar(nullptr);
    CHECK(frontend->GetConsoleSink() == nullptr);
    CHECK(frontend->GetShaderScriptRegistrar() == nullptr);
}

void test_null_renderer_module()
{
    RendererModule* module = GetNullRendererModule();
    CHECK(module != nullptr);
    if (!module)
        return;
    CHECK(module == GetNullRendererModule()); // process-wide singleton

    const auto& modes = module->ObtainSupportedModes();
    CHECK_EQ(modes.size(), 1u);
    if (!modes.empty())
    {
        CHECK_STR(modes[0].first, RENDERER_NULL_MODE);
        CHECK_STR(modes[0].first, "renderer_null");
        CHECK_EQ(modes[0].second, 0);
    }
    CHECK(module->CheckGameRequirements());
    module->SetupEnv(RENDERER_NULL_MODE);

    IRenderBackend* backend = module->GetRenderBackend();
    CHECK(backend != nullptr);
    if (backend)
    {
        CHECK(backend->GetKind() == RenderBackendKind::Null);
        CHECK_STR(backend->GetName(), "renderer_null");
        CHECK(backend == module->GetRenderBackend()); // owned by the module, stable
    }

    module->ClearEnv();
    CHECK_EQ(module->ObtainSupportedModes().size(), 1u); // re-advertised after ClearEnv
}

void test_backend_device_lifecycle()
{
    const auto backend = CreateNullRenderBackend();
    CHECK(backend != nullptr);
    if (!backend)
        return;

    CHECK(backend->GetKind() == RenderBackendKind::Null);
    CHECK(!backend->IsCreated());
    CHECK(backend->GetDeviceState() == DeviceState::Lost);
    CHECK(!backend->ValidateContextAfterWake());
    CHECK(!backend->BeginFrame()); // no device yet
    CHECK(!backend->Reset(800, 600));

    CHECK(!backend->Create(make_desc(0, 480)));
    CHECK(!backend->Create(make_desc(640, 0)));
    CHECK(backend->Create(make_desc()));
    CHECK(!backend->Create(make_desc())); // already created
    CHECK(backend->IsCreated());
    CHECK(backend->GetDeviceState() == DeviceState::Normal);
    CHECK(backend->ValidateContextAfterWake());

    // One full frame: Begin -> Clear -> End -> Present.
    CHECK(backend->BeginFrame());
    CHECK(!backend->BeginFrame()); // nested frame rejected
    backend->Clear(RenderClearDesc{});
    backend->Present(640, 480); // inside a frame: not counted
    backend->EndFrame();
    backend->EndFrame(); // no open frame: ignored
    backend->Present(640, 480);

    auto stats = GetNullBackendStats(*backend);
    CHECK_EQ(stats.frames_begun, 1u);
    CHECK_EQ(stats.frames_ended, 1u);
    CHECK_EQ(stats.frames_presented, 1u);
    CHECK_EQ(stats.clears, 1u);
    CHECK_EQ(stats.ticks, 0u);

    CHECK(!backend->Reset(0, 600));
    CHECK(!backend->Reset(800, 0));
    CHECK(backend->Reset(1920, 1080));
    CHECK(backend->IsCreated());

    // Colour grading: identity by default, round-trips the uniforms.
    CHECK(backend->GetColorGrading().IsIdentity());
    backend->SetColorGrading(2.2f, 1.1f, 0.9f, Fcolor{1.f, 0.5f, 0.25f, 1.f});
    const ColorGrading g = backend->GetColorGrading();
    CHECK(!g.IsIdentity());
    CHECK_NEAR(g.gamma, 2.2f, 1e-6);
    CHECK_NEAR(g.balance.g, 0.5f, 1e-6);
    backend->SetColorGrading(1.f, 1.f, 1.f, Fcolor{1.f, 1.f, 1.f, 1.f});
    CHECK(backend->GetColorGrading().IsIdentity());

    // TickFrame through the frontend forwards OnFrame() only while the device exists.
    const auto frontend = CreateRenderFrontend();
    frontend->BindBackend(backend.get());
    CHECK(frontend->GetBackend() == backend.get());
    frontend->TickFrame();
    frontend->TickFrame();
    CHECK_EQ(GetNullBackendStats(*backend).ticks, 2u);
    CHECK_EQ(frontend->GetTickedFrames(), 2u);

    backend->Destroy();
    CHECK(!backend->IsCreated());
    CHECK(backend->GetDeviceState() == DeviceState::Lost);
    CHECK(!backend->ValidateContextAfterWake());
    frontend->TickFrame(); // destroyed device: not forwarded
    CHECK_EQ(GetNullBackendStats(*backend).ticks, 2u);
    CHECK_EQ(frontend->GetTickedFrames(), 3u);
    backend->Clear(RenderClearDesc{}); // after Destroy: ignored
    CHECK_EQ(GetNullBackendStats(*backend).clears, 1u);

    frontend->BindBackend(nullptr);
    CHECK(frontend->GetBackend() == nullptr);

    // Re-create after Destroy.
    CHECK(backend->Create(make_desc()));
    CHECK(backend->IsCreated());
}

void test_backend_buffers()
{
    const auto backend = CreateNullRenderBackend();
    const std::array<uint8_t, 16> init{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

    CHECK_EQ(backend->CreateBuffer(RenderBufferKind::Vertex, 16, init.data()), INVALID_RENDER_HANDLE); // no device
    CHECK(backend->Create(make_desc()));
    CHECK_EQ(backend->CreateBuffer(RenderBufferKind::Vertex, 0, nullptr), INVALID_RENDER_HANDLE);

    const RenderHandle vb = backend->CreateBuffer(RenderBufferKind::Vertex, 16, init.data());
    const RenderHandle ib = backend->CreateBuffer(RenderBufferKind::Index, 8, nullptr); // zero-filled
    const RenderHandle cb = backend->CreateBuffer(RenderBufferKind::Constant, 64, nullptr);
    CHECK(vb != INVALID_RENDER_HANDLE);
    CHECK(ib != INVALID_RENDER_HANDLE);
    CHECK(cb != INVALID_RENDER_HANDLE);
    CHECK(vb != ib && ib != cb && vb != cb);
    CHECK_EQ(GetNullBackendStats(*backend).live_buffers, 3u);

    const std::array<uint8_t, 4> patch{0xAA, 0xBB, 0xCC, 0xDD};
    CHECK(backend->UpdateBuffer(vb, 0, 4, patch.data()));
    CHECK(backend->UpdateBuffer(vb, 12, 4, patch.data()));           // exactly to the end
    CHECK(!backend->UpdateBuffer(vb, 13, 4, patch.data()));          // past the end
    CHECK(!backend->UpdateBuffer(vb, 17, 0, patch.data()));          // offset past the end
    CHECK(!backend->UpdateBuffer(vb, 4, 0xFFFFFFFFu, patch.data())); // size overflow
    CHECK(!backend->UpdateBuffer(vb, 0, 4, nullptr));
    CHECK(!backend->UpdateBuffer(INVALID_RENDER_HANDLE, 0, 4, patch.data()));
    CHECK(!backend->UpdateBuffer(0xDEADu, 0, 4, patch.data()));

    backend->DestroyBuffer(vb);
    CHECK_EQ(GetNullBackendStats(*backend).live_buffers, 2u);
    CHECK(!backend->UpdateBuffer(vb, 0, 4, patch.data())); // stale handle
    backend->DestroyBuffer(vb);                            // double destroy: ignored
    backend->DestroyBuffer(INVALID_RENDER_HANDLE);
    CHECK_EQ(GetNullBackendStats(*backend).live_buffers, 2u);

    backend->DestroyBuffer(ib);
    backend->DestroyBuffer(cb);
    CHECK_EQ(GetNullBackendStats(*backend).live_buffers, 0u);
}

void test_backend_textures_and_targets()
{
    const auto backend = CreateNullRenderBackend();
    RenderTextureDesc desc{};
    desc.width = 256;
    desc.height = 128;
    desc.format = RenderFormat::RGBA8;

    CHECK_EQ(backend->CreateTexture(desc), INVALID_RENDER_HANDLE); // no device
    CHECK_EQ(backend->CreateRenderTarget(desc), INVALID_RENDER_HANDLE);
    CHECK(backend->Create(make_desc()));

    RenderTextureDesc bad = desc;
    bad.width = 0;
    CHECK_EQ(backend->CreateTexture(bad), INVALID_RENDER_HANDLE);
    bad = desc;
    bad.height = 0;
    CHECK_EQ(backend->CreateRenderTarget(bad), INVALID_RENDER_HANDLE);
    bad = desc;
    bad.mip_levels = 0;
    CHECK_EQ(backend->CreateTexture(bad), INVALID_RENDER_HANDLE);

    const RenderHandle tex = backend->CreateTexture(desc);
    RenderTextureDesc rt_desc = desc;
    rt_desc.format = RenderFormat::RGBA16F;
    const RenderHandle rt = backend->CreateRenderTarget(rt_desc);
    RenderTextureDesc ds_desc = desc;
    ds_desc.format = RenderFormat::Depth24Stencil8;
    const RenderHandle ds = backend->CreateRenderTarget(ds_desc);
    CHECK(tex != INVALID_RENDER_HANDLE);
    CHECK(rt != INVALID_RENDER_HANDLE);
    CHECK(ds != INVALID_RENDER_HANDLE);
    CHECK(tex != rt && rt != ds && tex != ds); // one handle space across resource kinds

    auto stats = GetNullBackendStats(*backend);
    CHECK_EQ(stats.live_textures, 1u);
    CHECK_EQ(stats.live_render_targets, 2u);

    backend->DestroyTexture(tex);
    backend->DestroyRenderTarget(rt);
    stats = GetNullBackendStats(*backend);
    CHECK_EQ(stats.live_textures, 0u);
    CHECK_EQ(stats.live_render_targets, 1u);

    // Destroy() releases whatever is still alive.
    CHECK(backend->CreateBuffer(RenderBufferKind::Vertex, 4, nullptr) != INVALID_RENDER_HANDLE);
    CHECK(backend->CreateTexture(desc) != INVALID_RENDER_HANDLE);
    backend->Destroy();
    stats = GetNullBackendStats(*backend);
    CHECK_EQ(stats.live_buffers, 0u);
    CHECK_EQ(stats.live_textures, 0u);
    CHECK_EQ(stats.live_render_targets, 0u);
}

void test_backend_imgui_noop()
{
    const auto backend = CreateNullRenderBackend();
    // Available without a device: the dev UI may be constructed before Create().
    auto imgui = backend->CreateImGuiRender();
    CHECK(imgui != nullptr);
    if (!imgui)
        return;
    auto other = backend->CreateImGuiRender();
    CHECK(other != nullptr && other.get() != imgui.get());

    // Every call is a no-op and must accept null ImGui state.
    imgui->OnDeviceCreate(nullptr);
    imgui->Frame();
    imgui->Render(nullptr);
    imgui->OnDeviceResetBegin();
    imgui->OnDeviceResetEnd();
    imgui->Copy(*other);
    imgui->OnDeviceDestroy();
    CHECK(true);
}

void test_particles_link()
{
    // Symbol / link check: PAPI comes from the xrParticles static library (L0 deps only).
    PAPI::IParticleManager* (*factory)() = &PAPI::ParticleManager;
    CHECK(factory != nullptr);

    PAPI::IParticleManager* pm = PAPI::ParticleManager();
    CHECK(pm != nullptr);
    if (!pm)
        return;
    CHECK(pm == PAPI::ParticleManager());

    const int effect = pm->CreateEffect(32);
    CHECK(effect >= 0);
    const int alist = pm->CreateActionList();
    CHECK(alist >= 0);
    if (effect < 0 || alist < 0)
        return;
    CHECK_EQ(pm->GetParticlesCount(effect), 0u);

    PAPI::Particle* particles = nullptr;
    u32 count = 123;
    pm->GetParticles(effect, particles, count);
    CHECK(particles != nullptr);
    CHECK_EQ(count, 0u);

    // Regression (#145): exercise StopEffect(..., false) followed by DestroyActionList(...)
    // so TSan verifies pm_lock remains a leaf lock relative to ParticleActions::pa_lock.
    pm->PlayEffect(effect, alist);
    pm->StopEffect(effect, alist, false);

    pm->DestroyActionList(alist);
    pm->DestroyEffect(effect);
    CHECK_EQ(pm->CreateEffect(8), effect); // freed slot is reused
    pm->DestroyEffect(effect);
}

void test_null_services_factory_and_kinematics()
{
    Core.Initialize("render_null", "", false);

    RendererModule* module = GetNullRendererModule();
    CHECK(module != nullptr);
    if (!module)
    {
        Core._destroy();
        return;
    }

    module->SetupEnv(RENDERER_NULL_MODE);
    const RendererModuleServices services = module->GetServices();
    CHECK(services.render != nullptr);
    CHECK(services.factory != nullptr);
    CHECK(services.draw_utils != nullptr);
    CHECK(services.ui != nullptr);
#ifdef DEBUG
    CHECK(services.debug != nullptr);
#endif
    if (!services.render || !services.factory)
    {
        module->ClearEnv();
        Core._destroy();
        return;
    }

    CHECK_EQ(services.render->GetGeneration(), IRender::GENERATION_R2);
    CHECK(!services.render->GenerationIsR1());
    CHECK(services.render->GetDeviceState() == DeviceState::Normal);
    CHECK(!services.render->GetForceGPU_REF());
    CHECK_EQ(services.render->get_dx_level(), 0u);

    // M2-render (#173): NullRender::GetLoadStats() returns zero-initialized RenderLoadStats and ResetLoadStats() is
    // safe.
    {
        const RenderLoadStats null_stats = services.render->GetLoadStats();
        CHECK_NEAR(null_stats.shader_cache_read_ms, 0.0, 0.0);
        CHECK_NEAR(null_stats.shader_compile_ms, 0.0, 0.0);
        CHECK_NEAR(null_stats.deferred_upload_cpu_ms, 0.0, 0.0);
        CHECK_NEAR(null_stats.deferred_upload_gpu_ms, 0.0, 0.0);
        CHECK_EQ(null_stats.shader_cache_hits, 0u);
        CHECK_EQ(null_stats.shader_cache_misses, 0u);
        CHECK_EQ(null_stats.textures_uploaded, 0u);
        services.render->ResetLoadStats();
        const RenderLoadStats after_reset = services.render->GetLoadStats();
        CHECK_EQ(after_reset.textures_uploaded, 0u);
        CHECK_EQ(after_reset.shader_cache_hits, 0u);
        CHECK_EQ(after_reset.shader_cache_misses, 0u);
    }

    SetActiveRenderFactory(services.factory);
    {
        FactoryPtr<IUISequenceVideoItem> video;
        FactoryPtr<IUIShader> ui_shader;
        FactoryPtr<IStatGraphRender> stat_graph;
        FactoryPtr<IWallMarkArray> wallmarks;
        FactoryPtr<IEnvironmentRender> env;
        FactoryPtr<IEnvDescriptorRender> env_desc;
        FactoryPtr<IRainRender> rain;
        FactoryPtr<ILensFlareRender> lens_flare;
        FactoryPtr<IImGuiRender> imgui;
        FactoryPtr<IThunderboltRender> thunderbolt;
        FactoryPtr<IThunderboltDescRender> thunderbolt_desc;
        FactoryPtr<IFlareRender> flare;
        FactoryPtr<IFontRender> font;
#ifdef DEBUG
        FactoryPtr<IObjectSpaceRender> obj_space;
        CHECK(static_cast<bool>(obj_space));
#endif
        CHECK(static_cast<bool>(video));
        CHECK(static_cast<bool>(ui_shader));
        CHECK(static_cast<bool>(stat_graph));
        CHECK(static_cast<bool>(wallmarks));
        CHECK(static_cast<bool>(env));
        CHECK(static_cast<bool>(env_desc));
        CHECK(static_cast<bool>(rain));
        CHECK(static_cast<bool>(lens_flare));
        CHECK(static_cast<bool>(imgui));
        CHECK(static_cast<bool>(thunderbolt));
        CHECK(static_cast<bool>(thunderbolt_desc));
        CHECK(static_cast<bool>(flare));
        CHECK(static_cast<bool>(font));

        const Ivector2 font_ts = font->GetTextureSize();
        CHECK(font_ts.x > 0 && font_ts.y > 0);

        ui_shader->create("hud\\default", "ui\\ui_common");
        Fvector2 tex_res{};
        CHECK(ui_shader->GetBaseTextureResolution(tex_res));
        CHECK(tex_res.x > 0.f && tex_res.y > 0.f);
    }

    // Particle visual returns non-null IParticleCustom with finite positive time limit.
    IRenderVisual* pvis = services.render->model_CreateParticles("test_fx");
    CHECK(pvis != nullptr);
    if (pvis)
    {
        IParticleCustom* pc = pvis->dcast_ParticleCustom();
        CHECK(pc != nullptr);
        if (pc)
        {
            CHECK(pc->GetTimeLimit() > 0.f);
            pc->Play();
            CHECK(pc->IsPlaying());
            pc->Stop(FALSE);
            CHECK(!pc->IsPlaying());
        }
        services.render->model_Delete(pvis, true);
        CHECK(pvis == nullptr);
    }

    // ROS lifecycle
    IRender_ObjectSpecific* ros = services.render->ros_create(nullptr);
    CHECK(ros != nullptr);
    services.render->ros_destroy(ros);
    CHECK(ros == nullptr);

    // Synthetic MT_SKELETON_RIGID .ogf loading and IKinematics contract
    CMemoryWriter writer;
    ogf_header hdr{};
    hdr.format_version = xrOGF_FormatVersion;
    hdr.type = MT_SKELETON_RIGID;
    hdr.shader_id = 1;
    hdr.bb.min.set(-1.f, -1.f, -1.f);
    hdr.bb.max.set(1.f, 1.f, 1.f);
    hdr.bs.c.set(0.f, 0.f, 0.f);
    hdr.bs.r = 1.732f;
    writer.w_chunk(OGF_HEADER, &hdr, sizeof(hdr));

    writer.open_chunk(OGF_S_BONE_NAMES);
    writer.w_u32(2);
    Fobb obb{};
    obb.m_rotate.identity();
    obb.m_translate.set(0.f, 0.f, 0.f);
    obb.m_halfsize.set(0.5f, 0.5f, 0.5f);
    writer.w_stringZ("root");
    writer.w_stringZ("");
    writer.w(&obb, sizeof(obb));
    writer.w_stringZ("door");
    writer.w_stringZ("root");
    writer.w(&obb, sizeof(obb));
    writer.close_chunk();

    IReader reader(writer.pointer(), static_cast<int>(writer.size()));
    IRenderVisual* skel_vis = services.render->model_Create("synthetic_door", &reader);
    CHECK(skel_vis != nullptr);
    if (skel_vis)
    {
        IKinematics* kin = skel_vis->dcast_PKinematics();
        CHECK(kin != nullptr);
        if (kin)
        {
            CHECK_EQ(kin->LL_BoneCount(), 2u);
            CHECK_EQ(kin->LL_BoneID("root"), 0u);
            CHECK_EQ(kin->LL_BoneID("door"), 1u);
            CHECK_EQ(kin->LL_GetBoneRoot(), 0u);
            kin->CalculateBones(TRUE);
            CHECK(kin->LL_GetBoneVisible(1));
        }

        IRenderVisual* dup = services.render->model_Duplicate(skel_vis);
        CHECK(dup != nullptr);
        if (dup)
        {
            CHECK(dup->dcast_PKinematics() != nullptr);
            CHECK_EQ(dup->dcast_PKinematics()->LL_BoneCount(), 2u);
            services.render->model_Delete(dup, true);
            CHECK(dup == nullptr);
        }

        services.render->model_Delete(skel_vis, true);
        CHECK(skel_vis == nullptr);
    }

    // Regression (#169 Gate 1): NullKinematicsAnimated LL_BuldBoneMatrixDequatize / LL_BoneMatrixBuild
    // and multi-threaded CalculateBones + Bone_GetAnimPos TSan safety.
    {
        CMemoryWriter anim_writer;
        ogf_header anim_hdr{};
        anim_hdr.format_version = xrOGF_FormatVersion;
        anim_hdr.type = MT_SKELETON_ANIM;
        anim_hdr.shader_id = 1;
        anim_hdr.bb.min.set(-1.f, -1.f, -1.f);
        anim_hdr.bb.max.set(1.f, 1.f, 1.f);
        anim_hdr.bs.c.set(0.f, 0.f, 0.f);
        anim_hdr.bs.r = 1.732f;
        anim_writer.w_chunk(OGF_HEADER, &anim_hdr, sizeof(anim_hdr));

        anim_writer.open_chunk(OGF_S_BONE_NAMES);
        anim_writer.w_u32(2);
        Fobb anim_obb{};
        anim_obb.m_rotate.identity();
        anim_obb.m_translate.set(0.f, 0.f, 0.f);
        anim_obb.m_halfsize.set(0.5f, 0.5f, 0.5f);
        anim_writer.w_stringZ("root");
        anim_writer.w_stringZ("");
        anim_writer.w(&anim_obb, sizeof(anim_obb));
        anim_writer.w_stringZ("child");
        anim_writer.w_stringZ("root");
        anim_writer.w(&anim_obb, sizeof(anim_obb));
        anim_writer.close_chunk();

        anim_writer.open_chunk(OGF_S_SMPARAMS);
        anim_writer.w_u16(xrOGF_SMParamsVersion);
        anim_writer.w_u16(1); // part_count
        anim_writer.w_stringZ("default");
        anim_writer.w_u16(2); // bones in part
        anim_writer.w_stringZ("root");
        anim_writer.w_u32(0);
        anim_writer.w_stringZ("child");
        anim_writer.w_u32(1);
        anim_writer.w_u16(2); // mot_count
        // Motion 0: "walk"
        anim_writer.w_stringZ("walk");
        anim_writer.w_u32(0);
        anim_writer.w_u16(0);
        anim_writer.w_u16(0);
        anim_writer.w_float(1.f);
        anim_writer.w_float(1.f);
        anim_writer.w_float(2.f);
        anim_writer.w_float(1.f);
        anim_writer.w_u32(0); // marks
        // Motion 1: "run"
        anim_writer.w_stringZ("run");
        anim_writer.w_u32(0);
        anim_writer.w_u16(0);
        anim_writer.w_u16(1);
        anim_writer.w_float(1.f);
        anim_writer.w_float(1.f);
        anim_writer.w_float(2.f);
        anim_writer.w_float(1.f);
        anim_writer.w_u32(0); // marks
        anim_writer.close_chunk();

        anim_writer.open_chunk(OGF_S_MOTIONS);
        anim_writer.open_chunk(0);
        anim_writer.w_u32(2);
        anim_writer.close_chunk();

        constexpr u32 kFrames = 4;
        const std::array<CKeyQR, kFrames> id_rot{CKeyQR{0, 0, 0, 32767}, CKeyQR{0, 0, 0, 32767}, CKeyQR{0, 0, 0, 32767},
                                                 CKeyQR{0, 0, 0, 32767}};
        const std::array<CKeyQT8, kFrames> zero_t8{CKeyQT8{0, 0, 0}, CKeyQT8{0, 0, 0}, CKeyQT8{0, 0, 0},
                                                   CKeyQT8{0, 0, 0}};
        const u32 crc_rot = crc32(id_rot.data(), static_cast<u32>(sizeof(id_rot)));
        const u32 crc_t8 = crc32(zero_t8.data(), static_cast<u32>(sizeof(zero_t8)));
        const Fvector zero_size{0.f, 0.f, 0.f};

        // Motion 0 ("walk"): root has flTKeyPresent at (1.5, 2.5, 3.5), child at (0, 1, 0)
        anim_writer.open_chunk(1);
        anim_writer.w_stringZ("walk");
        anim_writer.w_u32(kFrames);
        anim_writer.w_u8(flTKeyPresent);
        anim_writer.w_u32(crc_rot);
        anim_writer.w(id_rot.data(), sizeof(id_rot));
        anim_writer.w_u32(crc_t8);
        anim_writer.w(zero_t8.data(), sizeof(zero_t8));
        anim_writer.w_fvector3(zero_size);
        anim_writer.w_fvector3(Fvector{1.5f, 2.5f, 3.5f});
        anim_writer.w_u8(flRKeyAbsent);
        anim_writer.w(&id_rot[0], sizeof(CKeyQR));
        anim_writer.w_fvector3(Fvector{0.f, 1.f, 0.f});
        anim_writer.close_chunk();

        // Motion 1 ("run"): root at (3.5, 2.5, 1.5), child at (0, 2, 0)
        anim_writer.open_chunk(2);
        anim_writer.w_stringZ("run");
        anim_writer.w_u32(kFrames);
        anim_writer.w_u8(flRKeyAbsent);
        anim_writer.w(&id_rot[0], sizeof(CKeyQR));
        anim_writer.w_fvector3(Fvector{3.5f, 2.5f, 1.5f});
        anim_writer.w_u8(flRKeyAbsent);
        anim_writer.w(&id_rot[0], sizeof(CKeyQR));
        anim_writer.w_fvector3(Fvector{0.f, 2.f, 0.f});
        anim_writer.close_chunk();
        anim_writer.close_chunk();

        IReader anim_reader(anim_writer.pointer(), static_cast<int>(anim_writer.size()));
        IRenderVisual* anim_vis = services.render->model_Create("synthetic_anim", &anim_reader);
        CHECK(anim_vis != nullptr);
        if (anim_vis)
        {
            IKinematics* kin = anim_vis->dcast_PKinematics();
            IKinematicsAnimated* ka = anim_vis->dcast_PKinematicsAnimated();
            CHECK(kin != nullptr);
            CHECK(ka != nullptr);
            if (kin && ka)
            {
                const MotionID walk_id = ka->ID_Cycle_Safe("walk");
                const MotionID run_id = ka->ID_Cycle_Safe("run");
                CHECK(walk_id.valid());
                CHECK(run_id.valid());

                CBlend* walk_blend = ka->PlayCycle("walk", FALSE);
                CHECK(walk_blend != nullptr);
                CHECK_EQ(ka->LL_PartBlendsCount(0), 1u);

                // Reproduces animation_movement_controller::get_animation_root_position()
                SKeyTable keys{};
                ka->LL_BuldBoneMatrixDequatize(&kin->LL_GetData(0), u8(1 << 0), keys);
                CHECK_EQ(keys.chanel_blend_conts[0], 1);
                CHECK(keys.blends[0][0] == walk_blend);

                CBoneInstance bi = kin->LL_GetBoneInstance(0);
                ka->LL_BoneMatrixBuild(bi, &Fidentity, keys);
                CHECK_NEAR(bi.mTransform.c.x, 1.5f, 1e-4f);
                CHECK_NEAR(bi.mTransform.c.y, 2.5f, 1e-4f);
                CHECK_NEAR(bi.mTransform.c.z, 3.5f, 1e-4f);

                // Blend channel 0 + channel 1 using m_channel_factors
                CBlend* run_blend = ka->LL_PlayCycle(0, run_id, FALSE, nullptr, nullptr, 1);
                CHECK(run_blend != nullptr);
                SKeyTable blended_keys{};
                ka->LL_BuldBoneMatrixDequatize(&kin->LL_GetData(0), u8((1 << 0) | (1 << 1)), blended_keys);
                CHECK_EQ(blended_keys.chanel_blend_conts[0], 1);
                CHECK_EQ(blended_keys.chanel_blend_conts[1], 1);
                ka->LL_BoneMatrixBuild(bi, &Fidentity, blended_keys);
                CHECK_NEAR(bi.mTransform.c.x, 2.5f, 1e-4f);
                CHECK_NEAR(bi.mTransform.c.y, 2.5f, 1e-4f);
                CHECK_NEAR(bi.mTransform.c.z, 2.5f, 1e-4f);

                // Empty key table yields identity matrix
                SKeyTable empty_keys{};
                ka->LL_BoneMatrixBuild(bi, nullptr, empty_keys);
                CHECK_NEAR(bi.mTransform._11, 1.f, 1e-5f);
                CHECK_NEAR(bi.mTransform.c.x, 0.f, 1e-5f);

                // Close cycles cleans m_blend_instances
                ka->LL_CloseCycle(0, u8((1 << 0) | (1 << 1)));
                SKeyTable cleared_keys{};
                ka->LL_BuldBoneMatrixDequatize(&kin->LL_GetData(0), u8(-1), cleared_keys);
                CHECK_EQ(cleared_keys.chanel_blend_conts[0], 0);
                CHECK_EQ(cleared_keys.chanel_blend_conts[1], 0);

                // Multi-threaded TSan stress: CalculateBones + Bone_GetAnimPos + LL_PlayCycle + LL_SetBoneVisible
                CHECK(ka->PlayCycle("walk", FALSE) != nullptr);
                std::atomic<bool> all_valid{true};
                constexpr int kIters = 200;
                std::array<std::thread, 4> workers{
                    std::thread(
                        [&]
                        {
                            for (int i = 0; i < kIters; ++i)
                            {
                                kin->CalculateBones_Invalidate();
                                kin->CalculateBones(TRUE);
                            }
                        }),
                    std::thread(
                        [&]
                        {
                            for (int i = 0; i < kIters; ++i)
                            {
                                Fmatrix pos{};
                                kin->Bone_GetAnimPos(pos, 1, u8(-1), false);
                                if (!_valid(pos))
                                    all_valid.store(false, std::memory_order_relaxed);
                            }
                        }),
                    std::thread(
                        [&]
                        {
                            for (int i = 0; i < kIters; ++i)
                            {
                                ka->LL_PlayCycle(0, (i & 1) ? run_id : walk_id, TRUE, nullptr, nullptr, 0);
                                ka->LL_UpdateTracks(0.016f, true, false);
                            }
                        }),
                    std::thread(
                        [&]
                        {
                            for (int i = 0; i < kIters; ++i)
                            {
                                kin->LL_SetBoneVisible(1, TRUE, FALSE);
                                Fmatrix pos{};
                                kin->Bone_GetAnimPos(pos, 1, u8(1 << 0), true);
                                if (!_valid(pos))
                                    all_valid.store(false, std::memory_order_relaxed);
                            }
                        }),
                };
                for (auto& w : workers)
                    w.join();
                CHECK(all_valid.load());
                // Wave B2-L2: NullKinematics LL_BoneID(shared_str) + NullKinematicsAnimated BlendAdd with NaN
                // blendAmount.
                CHECK(kin->LL_BoneID(shared_str("root")) != BI_NONE);
                CHECK_EQ(kin->LL_BoneID(shared_str("nonexistent_bone")), BI_NONE);
                const float qnan = std::numeric_limits<float>::quiet_NaN();
                for (u32 i = 0; i < MAX_BLENDED + 2u; ++i)
                {
                    CBlend* b = ka->LL_PlayCycle(0, walk_id, FALSE, nullptr, nullptr, 0);
                    CHECK(b != nullptr);
                    if (b && (i % 2u == 0u))
                        b->blendAmount = qnan;
                }
                ka->LL_CloseCycle(0, u8(-1));
            }

            services.render->model_Delete(anim_vis, true);
            CHECK(anim_vis == nullptr);
        }
    }

    SetActiveRenderFactory(nullptr);
    module->ClearEnv();
    Core._destroy();
}
} // namespace

// L3 (`src/engine/src/Render.cpp`) defines these destructors; provide local stubs for the L2-only test binary.
IRender_Light::~IRender_Light() = default;
IRender_Glow::~IRender_Glow() = default;

int main()
{
    test_frontend_defaults_and_frame_data();
    test_null_renderer_module();
    test_backend_device_lifecycle();
    test_backend_buffers();
    test_backend_textures_and_targets();
    test_backend_imgui_noop();
    test_particles_link();
    test_null_services_factory_and_kinematics();
    return xr_test::finish("render_null");
}
