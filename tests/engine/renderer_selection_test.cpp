// L3 `engine` (M5.A-1 #97): multi-renderer std::span selection, `-renderer <token>` CLI
// priority over `user.ltx` / legacy `-r*`, `RenderBackendKind::SdlGpu`, `Device_create`
// `null_backend` keying, and `SDL_WINDOW_METAL` / `SDL_WINDOW_VULKAN` window flag propagation.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "core/xrCore.h"
#include "platform/IPlatform.hpp"
#include "platform/IWindow.hpp"
#include "render/IRenderBackend.hpp"
#include "render/RenderBackendNull.hpp"
#include "render/RenderBackendSdlGpu.hpp"
#include "render/RendererModule.hpp"
#include "Include/xrRender/IRender.h"

#include "xrEngine/Engine.h"
#include "xrEngine/EngineAPI.h"
#include "xrEngine/EngineRuntime.hpp"
#include "xrEngine/device.h"
#include "xrEngine/x_ray.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
void build_scratch_game_tree(const fs::path& root, const std::string& initial_renderer_ltx = {})
{
    fs::create_directories(root / "gamedata" / "configs");
    fs::create_directories(root / "gamedata" / "shaders");
    fs::create_directories(root / "_appdata_" / "logs");
    fs::create_directories(root / "_appdata_" / "savedgames");
    fs::create_directories(root / "_appdata_" / "screenshots");

    xr_test::WriteFile(root / "fsgame.ltx", "$app_data_root$ = true| false| $fs_root$| _appdata_\\\r\n"
                                            "$arch_dir$ = false| false| $fs_root$\r\n"
                                            "$game_data$ = false| true| $fs_root$| gamedata\\\r\n"
                                            "$game_config$ = true| false| $game_data$| configs\\\r\n"
                                            "$game_shaders$ = true| true| $game_data$| shaders\\\r\n"
                                            "$logs$ = true| false| $app_data_root$| logs\\\r\n"
                                            "$screenshots$ = true| false| $app_data_root$| screenshots\\\r\n"
                                            "$game_saves$ = true| false| $app_data_root$| savedgames\\\r\n"
                                            "$downloads$ = false| false| $app_data_root$\r\n");

    xr_test::WriteFile(root / "gamedata" / "configs" / "system.ltx", "[sound]\r\n"
                                                                     "occlusion_scale = 0.5\r\n");
    xr_test::WriteFile(root / "gamedata" / "configs" / "game.ltx", "[game_type]\r\n");

    if (!initial_renderer_ltx.empty())
        xr_test::WriteFile(root / "_appdata_" / "user.ltx", "renderer " + initial_renderer_ltx + "\r\n");
}

class MockSdlGpuBackend final : public xray::render::IRenderBackend
{
public:
    xray::render::RenderBackendKind GetKind() const noexcept override
    {
        return xray::render::RenderBackendKind::SdlGpu;
    }
    const char* GetName() const noexcept override { return "sdl_gpu_mock"; }

    bool Create(const xray::render::RenderInitDesc& desc) override
    {
        last_init_desc = desc;
        created = true;
        return true;
    }
    void Destroy() override { created = false; }
    bool Reset(uint32_t, uint32_t) override { return true; }
    bool IsCreated() const noexcept override { return created; }
    DeviceState GetDeviceState() const override { return DeviceState::Normal; }
    bool ValidateContextAfterWake() override { return true; }
    void OnAppActivate() override {}
    void OnAppDeactivate() override {}

    bool BeginFrame() override
    {
        if (!created)
            return false;
        ++frames_begun;
        return true;
    }
    void EndFrame() override {}
    void Present(uint32_t, uint32_t) override {}
    void Clear(const xray::render::RenderClearDesc&) override {}
    void OnFrame() override { ++ticks; }

    void SetColorGrading(float, float, float, const Fcolor&) override {}
    xray::render::ColorGrading GetColorGrading() const override { return {}; }

    xray::render::RenderHandle CreateBuffer(xray::render::RenderBufferKind, uint32_t, const void*) override
    {
        return xray::render::INVALID_RENDER_HANDLE;
    }
    bool UpdateBuffer(xray::render::RenderHandle, uint32_t, uint32_t, const void*) override { return false; }
    void DestroyBuffer(xray::render::RenderHandle) override {}
    xray::render::RenderHandle CreateTexture(const xray::render::RenderTextureDesc&) override
    {
        return xray::render::INVALID_RENDER_HANDLE;
    }
    void DestroyTexture(xray::render::RenderHandle) override {}
    xray::render::RenderHandle CreateRenderTarget(const xray::render::RenderTextureDesc&) override
    {
        return xray::render::INVALID_RENDER_HANDLE;
    }
    void DestroyRenderTarget(xray::render::RenderHandle) override {}

    std::unique_ptr<IImGuiRender> CreateImGuiRender() override { return nullptr; }

    bool created{};
    uint64_t ticks{};
    uint64_t frames_begun{};
    xray::render::RenderInitDesc last_init_desc{};
};

class MockSdlGpuRender final : public IRender
{
public:
    GenerationLevel GetGeneration() const override { return GENERATION_R2; }
    BackendAPI GetBackendAPI() const override { return BackendAPI::OpenGL; }

    bool is_sun_static() override { return false; }
    u32 get_dx_level() override { return 0; }

    void create() override {}
    void destroy() override {}
    void reset_begin() override {}
    void reset_end() override {}

    void level_Load(IReader*) override {}
    void level_Unload() override {}

    HRESULT shader_compile(pcstr, IReader*, pcstr, pcstr, u32, void*&) override { return -1; }
    void DumpStatistics(IGameFont&, IPerformanceAlert*) override {}

    pcstr getShaderPath() override { return "gpu\\"; }
    IRenderVisual* getVisual(int) override { return nullptr; }
    xrImTextureData GetImGuiTextureId(pcstr) override { return {}; }

    void add_Visual(u32, IRenderable*, IRenderVisual*, Fmatrix&) override {}
    void add_StaticWallmark(const wm_shader&, const Fvector&, float, CDB::TRI*, Fvector*) override {}
    void add_StaticWallmark(IWallMarkArray*, const Fvector&, float, CDB::TRI*, Fvector*) override {}
    void clear_static_wallmarks() override {}
    void add_SkeletonWallmark(const Fmatrix*, IKinematics*, IWallMarkArray*, const Fvector&, const Fvector&,
                              float) override
    {
    }

    IRender_ObjectSpecific* ros_create(IRenderable*) override { return nullptr; }
    void ros_destroy(IRender_ObjectSpecific*&) override {}
    IRender_Light* light_create() override { return nullptr; }
    IRender_Glow* glow_create() override { return nullptr; }

    IRenderVisual* model_CreateParticles(pcstr) override { return nullptr; }
    IRenderVisual* model_Create(pcstr, IReader* = 0) override { return nullptr; }
    IRenderVisual* model_CreateChild(pcstr, IReader*) override { return nullptr; }
    IRenderVisual* model_Duplicate(IRenderVisual*) override { return nullptr; }
    void model_Delete(IRenderVisual*&, bool = false) override {}
    void model_Logging(bool) override {}
    void models_Prefetch() override {}
    void models_Clear(bool) override {}

    bool occ_visible(vis_data&) override { return false; }
    bool occ_visible(Fbox&) override { return false; }
    bool occ_visible(sPoly&) override { return false; }

    void Calculate() override {}
    void Render() override {}
    void RenderMenu() override {}
    void BeforeWorldRender() override {}
    void AfterWorldRender() override {}

    void Screenshot(ScreenshotMode = SM_NORMAL, pcstr = nullptr) override {}
    void SetPostProcessParams(const SPPInfo&) override {}

    void setGamma(float) override {}
    void setBrightness(float) override {}
    void setContrast(float) override {}
    void updateGamma() override {}

    void OnDeviceDestroy(bool) override {}
    void Destroy() override {}
    void Reset(SDL_Window*, u32&, u32&, float&, float&) override {}

    void ObtainRequiredWindowFlags(u32& windowFlags) override
    {
        ++obtain_flags_calls;
        windowFlags = required_window_flags;
    }
    void SetupStates() override {}
    void OnDeviceCreate(pcstr shName) override
    {
        ++device_create_calls;
        saw_non_null_shaders_path = (shName != nullptr);
        if (shName)
            last_shaders_path = shName;
    }
    void Create(SDL_Window* hWnd, u32&, u32&, float&, float&) override
    {
        ++create_calls;
        last_create_window = hWnd;
    }

    void overdrawBegin() override {}
    void overdrawEnd() override {}

    void DeferredLoad(bool) override {}
    void ResourcesDeferredUpload() override {}
    void ResourcesDeferredUnload() override {}
    void ResourcesGetMemoryUsage(u32& m_base, u32& c_base, u32& m_lmaps, u32& c_lmaps) override
    {
        m_base = c_base = m_lmaps = c_lmaps = 0;
    }
    void ResourcesDestroyNecessaryTextures() override {}
    void ResourcesStoreNecessaryTextures() override {}
    void ResourcesDumpMemoryUsage() override {}
    bool HWSupportsShaderYUV2RGB() override { return false; }

    DeviceState GetDeviceState() override { return DeviceState::Normal; }
    bool GetForceGPU_REF() override { return false; }
    u32 GetCacheStatPolys() override { return 0; }
    void OnCameraUpdated() override {}
    void Begin() override {}
    void Clear() override {}
    void End() override {}
    void ClearTarget() override {}
    void SetCacheXform(Fmatrix&, Fmatrix&) override {}
    void OnAssetsChanged() override {}

    RenderContext GetCurrentContext() const override { return PrimaryContext; }
    void MakeContextCurrent(RenderContext) override {}

    u32 required_window_flags{static_cast<u32>(SDL_WINDOW_VULKAN)};
    uint64_t obtain_flags_calls{};
    uint64_t create_calls{};
    uint64_t device_create_calls{};
    bool saw_non_null_shaders_path{};
    std::string last_shaders_path;
    SDL_Window* last_create_window{};
};

class MockSdlGpuRendererModule final : public RendererModule
{
public:
    const xr_vector<std::pair<pcstr, int>>& ObtainSupportedModes() override
    {
        if (modes.empty())
            modes.emplace_back(xray::render::RENDERER_SDL_GPU_MODE, 1);
        return modes;
    }
    bool CheckGameRequirements() override { return requirements_ok; }
    void SetupEnv(pcstr mode) override { setup_mode = mode ? mode : ""; }
    void ClearEnv() override
    {
        setup_mode.clear();
        modes.clear();
    }
    xray::render::IRenderBackend* GetRenderBackend() noexcept override { return &backend; }
    void BindEngineHost(xray::render::IRenderEngineHost* host) noexcept override { bound_host = host; }
    RendererModuleServices GetServices() noexcept override
    {
        RendererModuleServices services;
        services.render = &render;
        return services;
    }

    MockSdlGpuBackend backend;
    MockSdlGpuRender render;
    xr_vector<std::pair<pcstr, int>> modes;
    bool requirements_ok{true};
    std::string setup_mode;
    xray::render::IRenderEngineHost* bound_host{};
};

class CapturingWindow final : public xray::platform::IWindow
{
public:
    void* GetNativeHandle() const override { return nullptr; }
    std::uint32_t GetId() const override { return 42; }
    void SetTitle(const char*) override {}
    void Show() override {}
    void Hide() override {}
    void Raise() override {}
    void SetPosition(int, int) override {}
    void GetPosition(int& x, int& y) const override { x = y = 0; }
    void SetSize(int, int) override {}
    void GetSize(int& w, int& h) const override
    {
        w = 640;
        h = 480;
    }
    void GetSizeInPixels(int& w, int& h) const override
    {
        w = 640;
        h = 480;
    }
    float GetPixelDensity() const override { return 1.0f; }
    void SetMinimumSize(int, int) override {}
    bool SetMode(xray::platform::WindowMode, const xray::platform::DisplayMode* = nullptr) override { return true; }
    xray::platform::WindowMode GetMode() const override { return xray::platform::WindowMode::Windowed; }
    void SetBordered(bool) override {}
    void SetResizable(bool) override {}
    void SetAlwaysOnTop(bool) override {}
    int GetDisplayIndex() const override { return 0; }
    bool HasInputFocus() const override { return false; }
    bool IsMinimized() const override { return false; }
    void SetMouseGrab(bool) override {}
    void SetKeyboardGrab(bool) override {}
    bool SetOpacity(float) override { return true; }
    float GetOpacity() const override { return 1.0f; }
    bool SetParent(IWindow*) override { return true; }
    bool CreateGLContext(const xray::platform::GLContextDesc&) override { return false; }
    void DestroyGLContext() override {}
    void* GetGLContext() const override { return nullptr; }
    bool MakeCurrent(bool) override { return false; }
    bool SetSwapInterval(int) override { return false; }
    void SwapBuffers() override {}
};

class CapturingInput final : public xray::platform::IInput
{
public:
    const bool* GetKeyboardState(int* numkeys) const override
    {
        static const bool keys[512]{};
        if (numkeys)
            *numkeys = 512;
        return keys;
    }
    std::uint16_t GetModState() const override { return 0; }
    std::uint32_t GetKeyFromScancode(int) const override { return 0; }
    int GetScancodeFromKey(std::uint32_t) const override { return 0; }
    const char* GetScancodeName(int) const override { return ""; }
    const char* GetKeyName(std::uint32_t) const override { return ""; }

    std::uint32_t GetMouseState(float* x, float* y) const override
    {
        if (x)
            *x = 0.0f;
        if (y)
            *y = 0.0f;
        return 0;
    }
    bool SetRelativeMouseMode(xray::platform::IWindow&, bool) override { return true; }
    bool GetRelativeMouseMode(const xray::platform::IWindow&) const override { return false; }
    void WarpMouse(xray::platform::IWindow&, float, float) override {}
    void ShowCursor(bool) override {}
    bool IsCursorVisible() const override { return false; }
    bool SetSystemCursor(xray::platform::SystemCursor) override { return true; }
    xray::platform::SystemCursor GetSystemCursor() const override { return xray::platform::SystemCursor::Arrow; }
    bool CaptureMouse(bool) override { return true; }
    void SetMouseFocusClickthrough(bool) override {}

    void StartTextInput(xray::platform::IWindow&) override {}
    void StopTextInput(xray::platform::IWindow&) override {}
    bool IsTextInputActive(const xray::platform::IWindow&) const override { return false; }
    bool SetTextInputArea(xray::platform::IWindow&, int, int, int, int, int) override { return true; }
};

class CapturingPlatform final : public xray::platform::IPlatform
{
public:
    xray::platform::Backend GetBackend() const override { return xray::platform::Backend::Linux; }
    bool Initialize(const xray::platform::PlatformDesc&) override { return true; }
    void Shutdown() override {}
    void InstallCoreHooks() override {}
    void PumpEvents() override {}
    bool QuitRequested() override { return false; }
    void RequestQuit() override {}
    std::string GetExecutableDir() const override { return {}; }
    std::string GetUserPrefDir(const char*, const char*) const override { return {}; }
    bool SetClipboardText(const char*) override { return false; }
    bool GetClipboardText(std::string&) const override { return false; }
    AssertionResult ShowMessage(const char*, const char*, bool, xray::platform::IWindow*) override
    {
        return static_cast<AssertionResult>(0);
    }
    const char* GetLastError() const override { return ""; }
    std::vector<xray::platform::DisplayInfo> GetDisplays() const override { return {}; }
    std::unique_ptr<xray::platform::IWindow> CreateWindow(const xray::platform::WindowDesc& desc) override
    {
        captured_descs.push_back(desc);
        return std::make_unique<CapturingWindow>();
    }
    std::unique_ptr<xray::platform::IWindow> WrapWindow(void*) override { return nullptr; }
    xray::platform::IInput& GetInput() override { return input; }
    bool SetGammaRamp(xray::platform::IWindow&, const std::uint16_t*, const std::uint16_t*, const std::uint16_t*,
                      int) override
    {
        return false;
    }

    CapturingInput input;
    std::vector<xray::platform::WindowDesc> captured_descs;
};

void test_window_desc_defaults_and_backend_kind()
{
    const xray::platform::WindowDesc defaults;
    CHECK(defaults.opengl);
    CHECK(!defaults.vulkan);
    CHECK(!defaults.metal);

    CHECK(xray::render::RenderBackendKind::Null != xray::render::RenderBackendKind::OpenGL);
    CHECK(xray::render::RenderBackendKind::Null != xray::render::RenderBackendKind::SdlGpu);
    CHECK(xray::render::RenderBackendKind::OpenGL != xray::render::RenderBackendKind::SdlGpu);
    CHECK_STR(xray::render::RENDERER_SDL_GPU_MODE, "renderer_sdl_gpu");
}

void test_renderer_cli_priority_and_window_flags()
{
    xr_test::TempDir root("renderer_sel_cli");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    CHECK(fsltx.find(' ') == std::string::npos);

    // Pre-seed user.ltx with renderer_null to prove `-renderer renderer_sdl_gpu` wins
    // over both `user.ltx` and legacy `-r3`, and does not overwrite user.ltx on exit.
    build_scratch_game_tree(root.path(), "renderer_null");

    renderer_allow_override = true;
    const std::string cmd =
        "-platform null -nogame -nosound -max_frames 2 -r3 -renderer renderer_sdl_gpu -fsltx " + fsltx;
    const auto platform_backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(platform_backend.has_value());
    if (!platform_backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    MockSdlGpuRendererModule sdl_gpu_module;
    sdl_gpu_module.render.required_window_flags = static_cast<u32>(SDL_WINDOW_METAL);

    const std::array<RendererModule*, 2> modules = {null_module, &sdl_gpu_module};
    {
        CApplication app(cmd.c_str(), *platform_backend, nullptr, std::span<RendererModule* const>{modules});

        const xray::engine::EngineContext* const runtime = xray::engine::TryRuntime();
        CHECK(runtime != nullptr);
        if (runtime)
        {
            CHECK(runtime->render == &sdl_gpu_module.render);
            CHECK(runtime->render_frontend != nullptr);
        }

        CHECK(!renderer_allow_override);
        CHECK_STR(sdl_gpu_module.setup_mode, "renderer_sdl_gpu");
        CHECK(sdl_gpu_module.bound_host != nullptr);
        CHECK(sdl_gpu_module.backend.IsCreated());
        CHECK(sdl_gpu_module.backend.GetKind() == xray::render::RenderBackendKind::SdlGpu);
        CHECK(sdl_gpu_module.render.obtain_flags_calls >= 1u);
        CHECK(sdl_gpu_module.render.create_calls == 1u);
        CHECK(sdl_gpu_module.render.device_create_calls == 1u);
        // `null_backend` in Device_create.cpp keys on RenderBackendKind::Null, not Backend::Null platform.
        CHECK(sdl_gpu_module.render.saw_non_null_shaders_path);

        // Probe CRenderDevice::Initialize() WindowDesc flag propagation for Metal, Vulkan, OpenGL.
        CapturingPlatform capturing;
        {
            CRenderDevice probe_device;
            probe_device.SetPlatform(&capturing);

            sdl_gpu_module.render.required_window_flags = static_cast<u32>(SDL_WINDOW_METAL);
            probe_device.Initialize();
            probe_device.Destroy();

            sdl_gpu_module.render.required_window_flags = static_cast<u32>(SDL_WINDOW_VULKAN);
            probe_device.Initialize();
            probe_device.Destroy();

            sdl_gpu_module.render.required_window_flags = static_cast<u32>(SDL_WINDOW_OPENGL);
            probe_device.Initialize();
            probe_device.Destroy();
        }
        if (runtime && runtime->device)
            xrDebug::SetWindowHandler(runtime->device);

        CHECK_EQ(capturing.captured_descs.size(), size_t{3});
        if (capturing.captured_descs.size() == 3)
        {
            CHECK(!capturing.captured_descs[0].opengl);
            CHECK(!capturing.captured_descs[0].vulkan);
            CHECK(capturing.captured_descs[0].metal);

            CHECK(!capturing.captured_descs[1].opengl);
            CHECK(capturing.captured_descs[1].vulkan);
            CHECK(!capturing.captured_descs[1].metal);

            CHECK(capturing.captured_descs[2].opengl);
            CHECK(!capturing.captured_descs[2].vulkan);
            CHECK(!capturing.captured_descs[2].metal);
        }

        CHECK_EQ(app.Run(), 0);
        CHECK(sdl_gpu_module.backend.ticks >= 2u);
    }

    CHECK(sdl_gpu_module.bound_host == nullptr);
    CHECK(!sdl_gpu_module.backend.IsCreated());

    const std::string saved_ltx = xr_test::ReadFile(root.path() / "_appdata_" / "user.ltx");
    CHECK(saved_ltx.find("renderer renderer_null") != std::string::npos);
    CHECK(saved_ltx.find("renderer renderer_sdl_gpu") == std::string::npos);
}

void test_user_ltx_selects_sdlgpu_without_cli_override()
{
    xr_test::TempDir root("renderer_sel_ltx");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    CHECK(fsltx.find(' ') == std::string::npos);

    build_scratch_game_tree(root.path(), "renderer_sdl_gpu");

    renderer_allow_override = true;
    const std::string cmd = "-platform null -nogame -nosound -max_frames 1 -fsltx " + fsltx;
    const auto platform_backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(platform_backend.has_value());
    if (!platform_backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    MockSdlGpuRendererModule sdl_gpu_module;
    const std::array<RendererModule*, 2> modules = {null_module, &sdl_gpu_module};
    {
        CApplication app(cmd.c_str(), *platform_backend, nullptr, std::span<RendererModule* const>{modules});
        const xray::engine::EngineContext* const runtime = xray::engine::TryRuntime();
        CHECK(runtime != nullptr);
        if (runtime)
            CHECK(runtime->render == &sdl_gpu_module.render);
        CHECK(renderer_allow_override);
        CHECK_STR(sdl_gpu_module.setup_mode, "renderer_sdl_gpu");
        CHECK_EQ(app.Run(), 0);
    }
}

void test_malformed_renderer_flag_falls_back_to_user_ltx()
{
    xr_test::TempDir root("renderer_sel_malformed");
    CHECK(root.ok());
    if (!root.ok())
        return;

    const std::string fsltx = (root.path() / "fsgame.ltx").string();
    CHECK(fsltx.find(' ') == std::string::npos);

    build_scratch_game_tree(root.path(), "renderer_null");

    renderer_allow_override = true;
    // `-renderer` without a value followed by `-nogame` must not treat `-nogame` as a renderer token.
    const std::string cmd = "-platform null -renderer -nogame -nosound -max_frames 1 -fsltx " + fsltx;
    const auto platform_backend = CApplication::SelectPlatform(cmd.c_str());
    CHECK(platform_backend.has_value());
    if (!platform_backend)
        return;

    RendererModule* const null_module = xray::render::GetNullRendererModule();
    CHECK(null_module != nullptr);
    if (!null_module)
        return;

    MockSdlGpuRendererModule sdl_gpu_module;
    const std::array<RendererModule*, 2> modules = {null_module, &sdl_gpu_module};
    {
        CApplication app(cmd.c_str(), *platform_backend, nullptr, std::span<RendererModule* const>{modules});
        const xray::engine::EngineContext* const runtime = xray::engine::TryRuntime();
        CHECK(runtime != nullptr);
        if (runtime)
            CHECK(runtime->render != &sdl_gpu_module.render);
        CHECK(sdl_gpu_module.setup_mode.empty());
        CHECK_EQ(app.Run(), 0);
    }
}
} // namespace

int main()
{
    test_window_desc_defaults_and_backend_kind();
    test_renderer_cli_priority_and_window_flags();
    test_user_ltx_selects_sdlgpu_without_cli_override();
    test_malformed_renderer_flag_falls_back_to_user_ltx();
    return xr_test::finish("renderer_selection_test");
}
