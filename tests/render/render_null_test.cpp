// CTest `render_null` (M3.3 #35): L2 `render` contracts without a GPU. RenderFrontend frame tick
// and per-frame data, the `renderer_null` module, the null IRenderBackend device / frame /
// resource lifecycle, and a link check of xrParticles (PAPI) against L0 only.

#include "common/xr_test.hpp"

#include "render/IRenderFrontend.hpp"
#include "render/RenderBackendNull.hpp"
#include "xrParticles/psystem.h"

#include <array>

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

    pm->DestroyActionList(alist);
    pm->DestroyEffect(effect);
    CHECK_EQ(pm->CreateEffect(8), effect); // freed slot is reused
    pm->DestroyEffect(effect);
}
} // namespace

int main()
{
    test_frontend_defaults_and_frame_data();
    test_null_renderer_module();
    test_backend_device_lifecycle();
    test_backend_buffers();
    test_backend_textures_and_targets();
    test_backend_imgui_noop();
    test_particles_link();
    return xr_test::finish("render_null");
}
