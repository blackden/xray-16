#include "stdafx.h"

#include "render/backend_sdl_gpu/SdlGpuDevice.hpp"
#include "SdlGpuHW.h"

#include "platform/DisplayMath.hpp"
#include "platform/Platform.hpp"
#include "vfs/PathEncoding.hpp"

#include <backends/imgui_impl_sdlgpu3.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#if defined(__linux__)
#if defined(__has_feature)
#define XR_SDLGPU_HAS_ASAN __has_feature(address_sanitizer)
#else
#define XR_SDLGPU_HAS_ASAN 0
#endif
#if defined(__SANITIZE_ADDRESS__) || XR_SDLGPU_HAS_ASAN
#define XR_SDLGPU_LINUX_ASAN 1
#include <dlfcn.h>
#endif
#undef XR_SDLGPU_HAS_ASAN
#endif

namespace xray::render
{
namespace
{
void PinLavapipeForLsan() noexcept
{
#if defined(XR_SDLGPU_LINUX_ASAN)
    // Pin libvulkan_lvp.so before vkDestroyInstance dlcloses it so LSan can scan
    // Lavapipe's .bss root pointers at atexit (no-op unless Lavapipe is loaded).
    (void)dlopen("libvulkan_lvp.so", RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE);
#endif
}
bool QueryGpuDepthSupport(SDL_GPUTextureFormat format, void* user_data)
{
    auto* device = static_cast<SDL_GPUDevice*>(user_data);
    return SDL_GPUTextureSupportsFormat(device, format, SDL_GPU_TEXTURETYPE_2D,
                                        SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
}
} // namespace

SDL_GPUTextureFormat ResolveDepthStencilFormatWithProbe(RenderFormat requested, DepthSupportProbe probe,
                                                        void* user_data) noexcept
{
    switch (requested)
    {
    case RenderFormat::RGBA8:
        return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    case RenderFormat::RGBA16F:
        return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    case RenderFormat::R32F:
        return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
    case RenderFormat::Depth24Stencil8:
    default:
        if (probe && probe(SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT, user_data))
            return SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
        if (probe && probe(SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT, user_data))
            return SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
        return SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    }
}

SDL_GPUTextureFormat ResolveDepthStencilFormat(SDL_GPUDevice* device, RenderFormat requested) noexcept
{
    if (!device)
        return SDL_GPU_TEXTUREFORMAT_INVALID;
    return ResolveDepthStencilFormatWithProbe(requested, &QueryGpuDepthSupport, device);
}

SDL_GPUTextureFormat ResolveRenderTextureFormat(SDL_GPUDevice* device, RenderFormat format) noexcept
{
    if (format == RenderFormat::Depth24Stencil8)
        return ResolveDepthStencilFormat(device, format);
    return ResolveDepthStencilFormatWithProbe(format, nullptr, nullptr);
}

SDL_GPUPresentMode ResolveDesiredPresentMode(bool vsync, bool supports_immediate, bool supports_mailbox) noexcept
{
    if (vsync)
        return SDL_GPU_PRESENTMODE_VSYNC;
    if (supports_immediate)
        return SDL_GPU_PRESENTMODE_IMMEDIATE;
    if (supports_mailbox)
        return SDL_GPU_PRESENTMODE_MAILBOX;
    return SDL_GPU_PRESENTMODE_VSYNC;
}

SdlGpuHW::~SdlGpuHW()
{
    DestroyDevice();
}

bool SdlGpuHW::CreateDevice(SDL_Window* sdl_window, bool debug_mode)
{
    if (m_device)
        return false;

    if (!debug_mode)
    {
        const char* validation_env = std::getenv("XR_SDL_GPU_VALIDATION");
        if (validation_env && std::strcmp(validation_env, "1") == 0)
            debug_mode = true;
    }

    if (sdl_window == nullptr && SDL_WasInit(SDL_INIT_VIDEO) == 0)
    {
#if !defined(XR_PLATFORM_APPLE)
        const char* existing_driver = SDL_GetHint(SDL_HINT_VIDEO_DRIVER);
        if (!existing_driver || existing_driver[0] == '\0')
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
#endif

        if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
        {
            Msg("! [sdl][gpu][error]: SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s", SDL_GetError());
            return false;
        }
        m_owns_video_subsystem = true;
    }

#if defined(XR_PLATFORM_APPLE)
    m_device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_MSL, debug_mode, "metal");
#else
    // Match xrShaderCompiler's Vulkan 1.1 / SPIR-V 1.3 target (VUID-VkShaderModuleCreateInfo-pCode-08737).
    constexpr Uint32 kVulkanApiVersion11 = (1u << 22) | (1u << 12);
    SDL_GPUVulkanOptions vk_options{};
    vk_options.vulkan_api_version = kVulkanApiVersion11;

    const SDL_PropertiesID vk_props = SDL_CreateProperties();
    if (vk_props != 0)
    {
        SDL_SetBooleanProperty(vk_props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
        SDL_SetBooleanProperty(vk_props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug_mode);
        SDL_SetPointerProperty(vk_props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &vk_options);
        m_device = SDL_CreateGPUDeviceWithProperties(vk_props);
        SDL_DestroyProperties(vk_props);
    }
    if (!m_device)
        m_device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, debug_mode, nullptr);
#endif
    if (!m_device)
    {
        Msg("! [sdl][gpu][error]: SDL_CreateGPUDevice failed: %s", SDL_GetError());
        if (m_owns_video_subsystem)
        {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            m_owns_video_subsystem = false;
        }
        return false;
    }

    m_window = sdl_window;
    if (m_window != nullptr)
    {
        if (!SDL_ClaimWindowForGPUDevice(m_device, m_window))
        {
            Msg("! [sdl][gpu][error]: SDL_ClaimWindowForGPUDevice failed: %s", SDL_GetError());
            PinLavapipeForLsan();
            SDL_DestroyGPUDevice(m_device);
            m_device = nullptr;
            m_window = nullptr;
            if (m_owns_video_subsystem)
            {
                SDL_QuitSubSystem(SDL_INIT_VIDEO);
                m_owns_video_subsystem = false;
            }
            return false;
        }
        m_window_claimed = true;
        m_swapchain_format = SDL_GetGPUSwapchainTextureFormat(m_device, m_window);
    }
    else
    {
        m_window_claimed = false;
        m_swapchain_format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    }

    const char* driver = SDL_GetGPUDeviceDriver(m_device);
    m_driver_name = driver ? driver : "";

    const SDL_PropertiesID props = SDL_GetGPUDeviceProperties(m_device);
    const char* dev_name = props ? SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_NAME_STRING, nullptr) : nullptr;
    m_device_name = dev_name ? dev_name : m_driver_name;

    m_depth_stencil_format = ResolveDepthStencilFormat(m_device, RenderFormat::Depth24Stencil8);

    Msg("= [sdl][gpu][info]: initialized driver='%s' device='%s' depth_fmt=%d claimed_window=%d validation=%d",
        m_driver_name.c_str(), m_device_name.c_str(), static_cast<int>(m_depth_stencil_format),
        m_window_claimed ? 1 : 0, debug_mode ? 1 : 0);
    return true;
}

void SdlGpuHW::DestroyDevice()
{
    if (m_device)
    {
        SDL_WaitForGPUIdle(m_device);
        if (m_window_claimed && m_window)
            SDL_ReleaseWindowFromGPUDevice(m_device, m_window);
        PinLavapipeForLsan();
        SDL_DestroyGPUDevice(m_device);
        m_device = nullptr;
    }

    m_window_claimed = false;
    m_window = nullptr;
    m_applied_vsync = -1;
    m_present_mode = SDL_GPU_PRESENTMODE_VSYNC;
    m_driver_name.clear();
    m_device_name.clear();

    if (m_owns_video_subsystem)
    {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        m_owns_video_subsystem = false;
    }
}

void SdlGpuHW::SetPrimaryAttributes(uint32_t& window_flags) const noexcept
{
    window_flags &= ~static_cast<uint32_t>(SDL_WINDOW_OPENGL);
#if defined(XR_PLATFORM_APPLE)
    window_flags |= static_cast<uint32_t>(SDL_WINDOW_METAL);
#else
    window_flags |= static_cast<uint32_t>(SDL_WINDOW_VULKAN);
#endif
}

void SdlGpuHW::UpdateSwapchainPresentMode(bool vsync)
{
    if (!m_window_claimed || !m_device || !m_window)
        return;

    const int want_vsync = vsync ? 1 : 0;
    if (want_vsync == m_applied_vsync)
        return;

    const bool supports_immediate = SDL_WindowSupportsGPUPresentMode(m_device, m_window, SDL_GPU_PRESENTMODE_IMMEDIATE);
    const bool supports_mailbox = SDL_WindowSupportsGPUPresentMode(m_device, m_window, SDL_GPU_PRESENTMODE_MAILBOX);
    const SDL_GPUPresentMode mode = ResolveDesiredPresentMode(vsync, supports_immediate, supports_mailbox);

    if (SDL_SetGPUSwapchainParameters(m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
    {
        m_present_mode = mode;
        m_applied_vsync = want_vsync;
        Msg("= [sdl][gpu][info]: swapchain present_mode=%d (vsync=%d immediate=%d mailbox=%d)", static_cast<int>(mode),
            want_vsync, supports_immediate ? 1 : 0, supports_mailbox ? 1 : 0);
    }
    else
    {
        Msg("! [sdl][gpu][warn]: SDL_SetGPUSwapchainParameters(mode=%d) failed: %s", static_cast<int>(mode),
            SDL_GetError());
        m_applied_vsync = want_vsync;
    }
}

void SdlGpuHW::OnAppActivate()
{
    if (m_window && (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED))
        SDL_RestoreWindow(m_window);
}

void SdlGpuHW::OnAppDeactivate()
{
    if (!m_window)
        return;

    using namespace xray::platform;
    WindowMode mode = WindowMode::Windowed;
    if (SDL_GetWindowFlags(m_window) & SDL_WINDOW_FULLSCREEN)
        mode = SDL_GetWindowFullscreenMode(m_window) ? WindowMode::Fullscreen : WindowMode::Borderless;

    if (MinimizeOnFocusLoss(DefaultBackend(), mode))
        SDL_MinimizeWindow(m_window);
}

SDL_GPUShaderFormat SdlGpuHW::PreferredShaderFormat() const noexcept
{
    if (!m_device)
        return SDL_GPU_SHADERFORMAT_INVALID;
    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(m_device);
    if (supported & SDL_GPU_SHADERFORMAT_MSL)
        return SDL_GPU_SHADERFORMAT_MSL;
    if (supported & SDL_GPU_SHADERFORMAT_SPIRV)
        return SDL_GPU_SHADERFORMAT_SPIRV;
    return SDL_GPU_SHADERFORMAT_INVALID;
}

shader_compiler::TargetFormat SdlGpuHW::CompilerTargetFormat() const noexcept
{
    if (PreferredShaderFormat() == SDL_GPU_SHADERFORMAT_MSL)
        return shader_compiler::TargetFormat::MSL;
    return shader_compiler::TargetFormat::SPIRV;
}

DeviceState SdlGpuHW::GetDeviceState() const noexcept
{
    return m_device ? DeviceState::Normal : DeviceState::Lost;
}

bool SdlGpuHW::ValidateContextAfterWake() const noexcept
{
    return m_device != nullptr;
}

namespace render_sdlgpu
{
CHW HW;

size_t CHW::SamplerKeyHash::operator()(const SdlGpuSamplerKey& k) const noexcept
{
    size_t h = 0;
    auto mix = [&](size_t v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6U) + (h >> 2U); };
    mix(k.address_u);
    mix(k.address_v);
    mix(k.address_w);
    mix(k.mag_filter);
    mix(k.min_filter);
    mix(k.mip_filter);
    mix(k.max_anisotropy);
    uint32_t bias_bits = 0;
    std::memcpy(&bias_bits, &k.lod_bias, sizeof(bias_bits));
    mix(bias_bits);
    mix(k.compare_enable);
    mix(k.compare_func);
    return h;
}

CHW::~CHW()
{
    DestroyDevice();
}

bool CHW::CreateDevice(SDL_Window* sdl_window, bool debug_mode)
{
    if (!SdlGpuHW::CreateDevice(sdl_window, debug_mode))
        return false;

    m_window = sdl_window;
    Caps.fTarget = D3DFMT_A8R8G8B8;
    Caps.fDepth = D3DFMT_D24S8;
    BackBufferCount = 1;
    CurrentBackBuffer = 0;

    m_tape.Initialize(GpuDevice());
    m_pso_cache.Initialize(GpuDevice());
    ResetLoadStats();
    CreateDummyTextures();
    UpdateSwapchainPresentMode();
    return true;
}

void CHW::DestroyDevice()
{
    SavePsoManifest();
    m_queued_imgui_draw_data = nullptr;
    m_imgui_frame_ready = false;
    m_imgui_initialized = false;
    m_static_vb_data.clear();
    for (auto& [buf, ring] : m_stream_rings)
    {
        (void)buf;
        if (ring)
        {
            m_tape.UnregisterStreamRing(ring.get());
            ring->Destroy(GpuDevice());
        }
    }
    m_stream_rings.clear();
    DestroyWidenedVBs();
    DestroySamplers();
    DestroyDummyTextures();
    m_pso_cache.Shutdown();
    m_tape.Shutdown();
    m_shader_meta.clear();
    for (auto& slot : m_shader_meta_mru)
        slot.Invalidate();
    m_texture_meta.clear();
    for (auto& slot : m_texture_meta_mru)
        slot.Invalidate();
    m_widened_vb_mru.Invalidate();
    m_variants.Clear();
    m_variants_loaded = false;
    m_compiler.reset();
    m_window = nullptr;
    SdlGpuHW::DestroyDevice();
}

shader_compiler::ShaderCompiler& CHW::Compiler()
{
    if (!m_compiler)
        m_compiler = std::make_unique<shader_compiler::ShaderCompiler>();
    return *m_compiler;
}

void CHW::Reset()
{
    m_queued_imgui_draw_data = nullptr;
    m_imgui_frame_ready = false;
    if (GpuDevice())
        SDL_WaitForGPUIdle(GpuDevice());
    m_tape.CancelFrame();
}

std::pair<u32, u32> CHW::GetSurfaceSize()
{
    if (g_device_state && RDevice().dwWidth > 0 && RDevice().dwHeight > 0)
        return {RDevice().dwWidth, RDevice().dwHeight};
    int w = 0, h = 0;
    if (HW.m_window && SDL_GetWindowSizeInPixels(HW.m_window, &w, &h) && w > 0 && h > 0)
        return {static_cast<u32>(w), static_cast<u32>(h)};
    if (g_device_state)
        return {RDevice().device_mode.Width, RDevice().device_mode.Height};
    return {1280u, 720u};
}

void CHW::UpdateSwapchainPresentMode()
{
    if (!HasClaimedWindow() || !GpuDevice() || !Window() || !g_device_state)
        return;

    SdlGpuHW::UpdateSwapchainPresentMode(RDevice().device_flags.test(rsVSync));
}

void CHW::BeginScene()
{
    UpdateSwapchainPresentMode();
    m_tape.BeginFrame();
}

void CHW::EndScene() {}

void CHW::Present()
{
    SDL_GPUTexture* present_src = nullptr;
    u32 src_w = 0;
    u32 src_h = 0;
    if (RImplementation.Target && !RImplementation.Target->rt_Base.empty() &&
        RImplementation.Target->rt_Base[CurrentBackBuffer])
    {
        present_src = RImplementation.Target->get_base_rt();
        src_w = RImplementation.Target->rt_Base[CurrentBackBuffer]->dwWidth;
        src_h = RImplementation.Target->rt_Base[CurrentBackBuffer]->dwHeight;
    }

    m_tape.Flush(Window(), HasClaimedWindow(), present_src, src_w, src_h, m_queued_imgui_draw_data);
    m_queued_imgui_draw_data = nullptr;
    if (BackBufferCount > 0)
        CurrentBackBuffer = (CurrentBackBuffer + 1) % BackBufferCount;
}

void CHW::BeginPixEvent(pcstr /*name*/) const {}
void CHW::EndPixEvent() const {}

void CHW::InitImGui()
{
    if (m_imgui_initialized || !GpuDevice())
        return;

    m_imgui_frame_ready = false;
    ImGui_ImplSDLGPU3_InitInfo info{GpuDevice(), SwapchainFormat(), SDL_GPU_SAMPLECOUNT_1,
                                    SDL_GPU_SWAPCHAINCOMPOSITION_SDR, PresentMode()};
    if (ImGui_ImplSDLGPU3_Init(&info))
        m_imgui_initialized = true;
}

void CHW::ShutdownImGui()
{
    m_queued_imgui_draw_data = nullptr;
    m_imgui_frame_ready = false;
    if (m_imgui_initialized)
    {
        if (GpuDevice())
            ImGui_ImplSDLGPU3_Shutdown();
        m_imgui_initialized = false;
    }
}

void CHW::QueueImGuiDrawData(ImDrawData* data)
{
    if (!m_imgui_initialized || !m_imgui_frame_ready || !data || !data->Valid)
    {
        m_queued_imgui_draw_data = nullptr;
        return;
    }
    m_queued_imgui_draw_data = data;
}

const shader_compiler::VariantTable& CHW::Variants()
{
    if (!m_variants_loaded && xr_FS && FS.path_exist("$game_shaders$"))
    {
        string_path vrel{};
        strconcat(vrel, RImplementation.getShaderPath(), "variants.ltx");
        IReader* vr = FS.r_open("$game_shaders$", vrel);
        if (vr)
        {
            std::string err;
            const std::string_view content =
                (vr->length() > 0 && vr->pointer())
                    ? std::string_view(static_cast<const char*>(vr->pointer()), vr->length())
                    : std::string_view{};
            if (!m_variants.LoadFromMemory(content, &err))
                Msg("! [sdl][gpu][error]: failed to parse variants.ltx '%s': %s", vrel, err.c_str());
            FS.r_close(vr);
        }
        else
        {
            Msg("! [sdl][gpu][error]: failed to open variants.ltx '$game_shaders$/%s'", vrel);
        }
        m_variants_loaded = true;
    }
    return m_variants;
}

void CHW::RegisterShaderMeta(SDL_GPUShader* sh, std::unique_ptr<SdlGpuCompiledStage> meta)
{
    if (!sh || !meta)
        return;
    const SdlGpuCompiledStage* raw = meta.get();
    auto& slot = m_shader_meta[sh];
    if (slot)
    {
        m_shader_meta_mru[PtrMruSlot(sh, kShaderMruSlots - 1)].Invalidate();
        m_pso_cache.InvalidateShaderStage(slot.get());
    }
    slot = std::move(meta);
    m_shader_meta_mru[PtrMruSlot(sh, kShaderMruSlots - 1)].Store(sh, raw);
}

void CHW::UnregisterShaderMeta(SDL_GPUShader* sh)
{
    if (!sh)
        return;
    m_shader_meta_mru[PtrMruSlot(sh, kShaderMruSlots - 1)].Invalidate();
    if (const auto it = m_shader_meta.find(sh); it != m_shader_meta.end())
    {
        m_pso_cache.InvalidateShaderStage(it->second.get());
        m_shader_meta.erase(it);
    }
    else
    {
        m_pso_cache.ClearFast();
    }
}

const SdlGpuCompiledStage* CHW::FindShaderMeta(SDL_GPUShader* sh) const noexcept
{
    if (!sh)
        return nullptr;
    const size_t idx = PtrMruSlot(sh, kShaderMruSlots - 1);
    if (const auto* cached = m_shader_meta_mru[idx].Lookup(sh))
        return cached;
    const auto it = m_shader_meta.find(sh);
    if (it == m_shader_meta.end())
        return nullptr;
    const SdlGpuCompiledStage* res = it->second.get();
    if (res)
        m_shader_meta_mru[idx].Store(sh, res);
    return res;
}

void CHW::RegisterTextureMeta(SDL_GPUTexture* tex, SdlGpuTextureMeta meta)
{
    if (!tex)
        return;
    m_texture_meta_mru[PtrMruSlot(tex, kTextureMruSlots - 1)].Invalidate();
    m_texture_meta[tex] = meta;
}

void CHW::UnregisterTextureMeta(SDL_GPUTexture* tex)
{
    if (!tex)
        return;
    m_texture_meta_mru[PtrMruSlot(tex, kTextureMruSlots - 1)].Invalidate();
    m_texture_meta.erase(tex);
}

const SdlGpuTextureMeta* CHW::FindTextureMeta(SDL_GPUTexture* tex) const noexcept
{
    if (!tex)
        return nullptr;
    const size_t idx = PtrMruSlot(tex, kTextureMruSlots - 1);
    if (const auto* cached = m_texture_meta_mru[idx].Lookup(tex))
        return cached;
    const auto it = m_texture_meta.find(tex);
    if (it == m_texture_meta.end())
        return nullptr;
    const SdlGpuTextureMeta* res = &it->second;
    m_texture_meta_mru[idx].Store(tex, res);
    return res;
}

SDL_GPUSampler* CHW::GetOrCreateSampler(const SdlGpuSamplerKey& key)
{
    if (!GpuDevice())
        return nullptr;
    if (const auto it = m_samplers.find(key); it != m_samplers.end())
        return it->second;

    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = SdlGpuStateUtils::ConvertTextureFilter(key.min_filter);
    info.mag_filter = SdlGpuStateUtils::ConvertTextureFilter(key.mag_filter);
    info.mipmap_mode = SdlGpuStateUtils::ConvertMipmapMode(key.mip_filter);
    info.address_mode_u = SdlGpuStateUtils::ConvertTextureAddressMode(key.address_u);
    info.address_mode_v = SdlGpuStateUtils::ConvertTextureAddressMode(key.address_v);
    info.address_mode_w = SdlGpuStateUtils::ConvertTextureAddressMode(key.address_w);
    info.mip_lod_bias = key.lod_bias;
    info.max_anisotropy = static_cast<float>(key.max_anisotropy > 0 ? key.max_anisotropy : 1u);
    info.enable_anisotropy =
        key.max_anisotropy > 1 && (key.min_filter == D3DTEXF_ANISOTROPIC || key.mag_filter == D3DTEXF_ANISOTROPIC);
    info.compare_op = SdlGpuStateUtils::ConvertCmpFunction(key.compare_func);
    info.enable_compare = (key.compare_enable != 0);
    info.min_lod = 0.f;
    info.max_lod = 1000.f;

    SDL_GPUSampler* sampler = SDL_CreateGPUSampler(GpuDevice(), &info);
    if (!sampler)
    {
        Msg("! [sdl][gpu][error]: SDL_CreateGPUSampler failed: %s", SDL_GetError());
        return nullptr;
    }
    m_samplers.emplace(key, sampler);
    return sampler;
}

void CHW::CreateDummyTextures()
{
    SDL_GPUDevice* dev = GpuDevice();
    if (!dev)
        return;

    const u32 zero_pixel = 0x00000000u;

    {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = 1;
        ci.height = 1;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        m_dummy_2d = SDL_CreateGPUTexture(dev, &ci);
        if (m_dummy_2d)
            m_tape.QueueTextureUpload(m_dummy_2d, 1, 1, 1, 0, 0, &zero_pixel, 4);
    }

    {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_CUBE;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = 1;
        ci.height = 1;
        ci.layer_count_or_depth = 6;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        m_dummy_cube = SDL_CreateGPUTexture(dev, &ci);
        if (m_dummy_cube)
        {
            for (u32 face = 0; face < 6; ++face)
                m_tape.QueueTextureUpload(m_dummy_cube, 1, 1, 1, 0, face, &zero_pixel, 4);
        }
    }

    {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_3D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = 1;
        ci.height = 1;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        m_dummy_3d = SDL_CreateGPUTexture(dev, &ci);
        if (m_dummy_3d)
            m_tape.QueueTextureUpload(m_dummy_3d, 1, 1, 1, 0, 0, &zero_pixel, 4);
    }

    {
        const SDL_GPUTextureFormat dfmt = DepthStencilFormat();
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = dfmt;
        ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        ci.width = 1;
        ci.height = 1;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        if (SDL_GPUTextureSupportsFormat(dev, dfmt, SDL_GPU_TEXTURETYPE_2D,
                                         SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER))
        {
            ci.usage |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
            m_dummy_depth = SDL_CreateGPUTexture(dev, &ci);
            if (m_dummy_depth)
                m_tape.RecordClearZB(m_dummy_depth, 1.0f, true, 0);
        }
    }

    {
        shader_compiler::CompileOptions opts;
        opts.target = CompilerTargetFormat();
        opts.global_defines.push_back(shader_compiler::MacroDefine{"XRAY_STAGE_PS", "1", false});
        const auto res = Compiler().CompileSource("null.ps", "#version 450\nvoid main() {}\n",
                                                  shader_compiler::ShaderStage::Pixel, opts);
        if (res.ok)
        {
            SDL_GPUShaderCreateInfo sci{};
            sci.code = res.shader.bytecode.data();
            sci.code_size = res.shader.bytecode.size();
            sci.entrypoint = res.shader.entry_point.c_str();
            sci.format = (res.shader.format == shader_compiler::TargetFormat::MSL) ? SDL_GPU_SHADERFORMAT_MSL
                                                                                   : SDL_GPU_SHADERFORMAT_SPIRV;
            sci.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
            SDL_GPUShader* gpu_sh = SDL_CreateGPUShader(dev, &sci);
            if (gpu_sh)
            {
                auto stage = std::make_unique<SdlGpuCompiledStage>();
                stage->gpu_shader = gpu_sh;
                stage->metadata = res.shader;
                stage->logical_name = "null";
                stage->canonical_file = "null.ps";
                stage->debug_label = "null[null.ps]";
                m_null_ps = std::move(stage);
            }
        }
        else
        {
            Msg("! [sdl][gpu]: failed to compile null depth-only fragment shader: %s", res.error.c_str());
        }
    }
}

void CHW::DestroyDummyTextures()
{
    SDL_GPUDevice* dev = GpuDevice();
    if (dev)
    {
        if (m_null_ps && m_null_ps->gpu_shader)
            SDL_ReleaseGPUShader(dev, m_null_ps->gpu_shader);
        if (m_dummy_2d)
            SDL_ReleaseGPUTexture(dev, m_dummy_2d);
        if (m_dummy_cube)
            SDL_ReleaseGPUTexture(dev, m_dummy_cube);
        if (m_dummy_3d)
            SDL_ReleaseGPUTexture(dev, m_dummy_3d);
        if (m_dummy_depth)
            SDL_ReleaseGPUTexture(dev, m_dummy_depth);
    }
    m_dummy_2d = nullptr;
    m_dummy_cube = nullptr;
    m_dummy_3d = nullptr;
    m_dummy_depth = nullptr;
    m_null_ps.reset();
}

void CHW::DestroySamplers()
{
    SDL_GPUDevice* dev = GpuDevice();
    if (dev)
    {
        for (auto& [k, smp] : m_samplers)
        {
            (void)k;
            if (smp)
                SDL_ReleaseGPUSampler(dev, smp);
        }
    }
    m_samplers.clear();
    ++m_sampler_gen;
    for (auto& cs : m_ctx_states)
    {
        for (u32 i = 0; i < CTexture::mtMaxCombinedShaderTextures; ++i)
        {
            cs.resolved_samplers[i] = nullptr;
            cs.resolved_sampler_valid[i] = false;
        }
    }
}

void CHW::DestroyWidenedVBs()
{
    SDL_GPUDevice* dev = GpuDevice();
    if (dev)
    {
        for (auto& [orig, w] : m_widened_vbs)
        {
            (void)orig;
            if (w.buffer)
                SDL_ReleaseGPUBuffer(dev, w.buffer);
        }
    }
    m_widened_vb_mru.Invalidate();
    if (!m_widened_vbs.empty())
        m_pso_cache.ClearFast();
    m_widened_vbs.clear();
}

SDL_GPUTexture* CHW::GetDummyTexture(shader_compiler::ReflectedTextureType type)
{
    switch (type)
    {
    case shader_compiler::ReflectedTextureType::TextureCube:
        return m_dummy_cube ? m_dummy_cube : m_dummy_2d;
    case shader_compiler::ReflectedTextureType::Texture3D:
        return m_dummy_3d ? m_dummy_3d : m_dummy_2d;
    default:
        return m_dummy_2d;
    }
}

void CHW::RegisterWidenedVB(SDL_GPUBuffer* orig_vb, SdlGpuWidenedVB widened)
{
    if (!orig_vb)
        return;
    UnregisterWidenedVB(orig_vb);
    m_widened_vbs.emplace(orig_vb, std::move(widened));
}

void CHW::UnregisterWidenedVB(SDL_GPUBuffer* orig_vb)
{
    if (!orig_vb)
        return;
    const auto it = m_widened_vbs.find(orig_vb);
    if (it != m_widened_vbs.end())
    {
        m_widened_vb_mru.Invalidate();
        m_pso_cache.ClearFast();
        if (it->second.buffer && GpuDevice())
            SDL_ReleaseGPUBuffer(GpuDevice(), it->second.buffer);
        m_widened_vbs.erase(it);
    }
}

const SdlGpuWidenedVB* CHW::FindWidenedVB(SDL_GPUBuffer* orig_vb) const noexcept
{
    if (!orig_vb)
        return nullptr;
    if (const auto* cached = m_widened_vb_mru.Lookup(orig_vb))
        return cached;
    const auto it = m_widened_vbs.find(orig_vb);
    if (it == m_widened_vbs.end())
        return nullptr;
    const SdlGpuWidenedVB* res = &it->second;
    m_widened_vb_mru.Store(orig_vb, res);
    return res;
}

void CHW::RegisterStreamRing(SDL_GPUBuffer* buf, std::unique_ptr<SdlGpuStreamRing> ring)
{
    if (!buf || !ring)
        return;
    UnregisterStreamRing(buf);
    m_stream_rings.emplace(buf, std::move(ring));
}

void CHW::UnregisterStreamRing(SDL_GPUBuffer* buf)
{
    if (!buf)
        return;
    const auto it = m_stream_rings.find(buf);
    if (it != m_stream_rings.end())
    {
        if (it->second)
        {
            m_tape.UnregisterStreamRing(it->second.get());
            it->second->Destroy(GpuDevice());
        }
        m_stream_rings.erase(it);
    }
}

SdlGpuStreamRing* CHW::FindStreamRing(SDL_GPUBuffer* buf) const noexcept
{
    const auto it = m_stream_rings.find(buf);
    return (it != m_stream_rings.end()) ? it->second.get() : nullptr;
}

void CHW::RegisterStaticVBData(SDL_GPUBuffer* buf, const void* data, size_t size_bytes)
{
    if (!buf || !data || size_bytes == 0)
        return;
    auto& dst = m_static_vb_data[buf];
    dst.resize(size_bytes);
    std::memcpy(dst.data(), data, size_bytes);
}

void CHW::UnregisterStaticVBData(SDL_GPUBuffer* buf)
{
    if (!buf)
        return;
    m_static_vb_data.erase(buf);
}

const xr_vector<u8>* CHW::FindStaticVBData(SDL_GPUBuffer* buf) const noexcept
{
    const auto it = m_static_vb_data.find(buf);
    return (it != m_static_vb_data.end()) ? &it->second : nullptr;
}

void CHW::RecordShaderTiming(bool from_cache, uint64_t cache_read_ns, uint64_t compile_ns) noexcept
{
    std::scoped_lock lock(m_load_stats_mutex);
    if (from_cache)
    {
        ++m_load_stats.shader_cache_hits;
        m_load_stats.shader_cache_read_ms += static_cast<double>(cache_read_ns) * 1e-6;
    }
    else
    {
        ++m_load_stats.shader_cache_misses;
        m_load_stats.shader_compile_ms += static_cast<double>(compile_ns) * 1e-6;
    }
}

void CHW::RecordDeferredUploadStats(double cpu_ms, double gpu_ms, u32 textures_uploaded) noexcept
{
    std::scoped_lock lock(m_load_stats_mutex);
    m_load_stats.deferred_upload_cpu_ms += cpu_ms;
    m_load_stats.deferred_upload_gpu_ms += gpu_ms;
    m_load_stats.textures_uploaded += textures_uploaded;
}

RenderLoadStats CHW::GetLoadStats() const noexcept
{
    std::scoped_lock lock(m_load_stats_mutex);
    return m_load_stats;
}

void CHW::ResetLoadStats() noexcept
{
    std::scoped_lock lock(m_load_stats_mutex);
    m_load_stats = RenderLoadStats{};
}

std::filesystem::path CHW::PsoManifestPath() const
{
    if (!xr_FS || !FS.path_exist("$app_data_root$"))
        return {};

    string_path manifest_path{};
    FS.update_path(manifest_path, "$app_data_root$", "shader_cache" DELIMITER "pso_manifest.bin");
    const xr_string os_path = xray::vfs::ToPosixPath(manifest_path);
    return os_path.empty() ? std::filesystem::path{} : std::filesystem::path(os_path.c_str());
}

void CHW::WarmupPsoManifest()
{
    if (!GpuDevice())
        return;

    const std::filesystem::path path = PsoManifestPath();
    if (path.empty())
        return;

    std::unordered_map<std::string, const SdlGpuCompiledStage*> loaded_stages;
    loaded_stages.reserve(m_shader_meta.size() + 1u);

    auto make_stage_map_key = [](std::string_view logical_name, std::string_view canonical_file,
                                 shader_compiler::ShaderStage stage, std::string_view cache_key)
    {
        std::string out;
        out.reserve(logical_name.size() + canonical_file.size() + cache_key.size() + 16);
        out.append(logical_name);
        out.push_back('\x1F');
        out.append(canonical_file);
        out.push_back('\x1F');
        out.push_back(stage == shader_compiler::ShaderStage::Vertex ? 'V' : 'P');
        out.push_back('\x1F');
        out.append(cache_key);
        return out;
    };

    for (const auto& [sh, meta] : m_shader_meta)
    {
        (void)sh;
        if (meta && meta->gpu_shader)
        {
            loaded_stages.emplace(make_stage_map_key(meta->logical_name, meta->canonical_file, meta->metadata.stage,
                                                     meta->metadata.cache_key),
                                  meta.get());
        }
    }
    if (m_null_ps && m_null_ps->gpu_shader)
    {
        loaded_stages.emplace(make_stage_map_key(m_null_ps->logical_name, m_null_ps->canonical_file,
                                                 m_null_ps->metadata.stage, m_null_ps->metadata.cache_key),
                              m_null_ps.get());
    }

    const SdlGpuPsoManifestStats stats = m_pso_cache.WarmupFromManifest(
        path, CompilerTargetFormat(),
        [&loaded_stages, &make_stage_map_key](const SdlGpuPsoStageKey& key) -> const SdlGpuCompiledStage*
        {
            const auto it =
                loaded_stages.find(make_stage_map_key(key.logical_name, key.canonical_file, key.stage, key.cache_key));
            return (it != loaded_stages.end()) ? it->second : nullptr;
        });

    if (stats.ok && stats.loaded > 0)
    {
        Msg("* [sdl][gpu][pso]: warmup loaded=%zu warmed=%zu skipped=%zu", stats.loaded, stats.warmed, stats.skipped);
    }
}

void CHW::SavePsoManifest() const
{
    if (!GpuDevice() || m_pso_cache.CachedPipelineCount() == 0)
        return;

    const std::filesystem::path path = PsoManifestPath();
    if (path.empty())
        return;

    (void)m_pso_cache.SaveManifest(path, CompilerTargetFormat());
}

bool VerifyShaderMetaUnregisterEvictsPsoCache()
{
    CHW hw;
    if (!hw.CreateDevice(nullptr, false))
        return false;

    const auto make_stage = [&](const char* name, const char* src, shader_compiler::ShaderStage stage_kind,
                                SDL_GPUShaderStage gpu_stage,
                                SDL_GPUShader*& out_gpu_shader) -> std::unique_ptr<SdlGpuCompiledStage>
    {
        shader_compiler::CompileOptions opts;
        opts.target = hw.CompilerTargetFormat();
        opts.enable_disk_cache = false;
        opts.global_defines.push_back(shader_compiler::MacroDefine{
            stage_kind == shader_compiler::ShaderStage::Vertex ? "XRAY_STAGE_VS" : "XRAY_STAGE_PS", "1", false});
        const auto res = hw.Compiler().CompileSource(name, src, stage_kind, opts);
        if (!res.ok)
            return nullptr;

        SDL_GPUShaderCreateInfo sci{};
        sci.code = res.shader.bytecode.data();
        sci.code_size = res.shader.bytecode.size();
        sci.entrypoint = res.shader.entry_point.c_str();
        sci.format = (res.shader.format == shader_compiler::TargetFormat::MSL) ? SDL_GPU_SHADERFORMAT_MSL
                                                                               : SDL_GPU_SHADERFORMAT_SPIRV;
        sci.stage = gpu_stage;
        out_gpu_shader = SDL_CreateGPUShader(hw.GpuDevice(), &sci);
        if (!out_gpu_shader)
            return nullptr;

        auto stage = std::make_unique<SdlGpuCompiledStage>();
        stage->gpu_shader = out_gpu_shader;
        stage->metadata = res.shader;
        stage->logical_name = name;
        stage->canonical_file = name;
        stage->debug_label = name;
        return stage;
    };

    const char* vs_src = "#version 450\nvoid main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }\n";
    const char* ps_src = "#version 450\nlayout(location = 0) out vec4 o;\nvoid main() { o = vec4(1.0); }\n";

    SDL_GPUShader* vs1 = nullptr;
    SDL_GPUShader* ps1 = nullptr;
    SDL_GPUShader* vs2 = nullptr;
    SDL_GPUShader* ps2 = nullptr;
    auto m_vs1 =
        make_stage("evict_vs1.vs", vs_src, shader_compiler::ShaderStage::Vertex, SDL_GPU_SHADERSTAGE_VERTEX, vs1);
    auto m_ps1 =
        make_stage("evict_ps1.ps", ps_src, shader_compiler::ShaderStage::Pixel, SDL_GPU_SHADERSTAGE_FRAGMENT, ps1);
    auto m_vs2 =
        make_stage("evict_vs2.vs", vs_src, shader_compiler::ShaderStage::Vertex, SDL_GPU_SHADERSTAGE_VERTEX, vs2);
    auto m_ps2 =
        make_stage("evict_ps2.ps", ps_src, shader_compiler::ShaderStage::Pixel, SDL_GPU_SHADERSTAGE_FRAGMENT, ps2);

    bool ok = (m_vs1 && m_ps1 && m_vs2 && m_ps2);
    if (ok)
    {
        hw.RegisterShaderMeta(vs1, std::move(m_vs1));
        hw.RegisterShaderMeta(ps1, std::move(m_ps1));
        hw.RegisterShaderMeta(vs2, std::move(m_vs2));
        hw.RegisterShaderMeta(ps2, std::move(m_ps2));

        const auto make_desc = [](const SdlGpuCompiledStage* vs, const SdlGpuCompiledStage* ps)
        {
            SdlGpuPsoDesc desc{};
            desc.vertex_shader = vs;
            desc.fragment_shader = ps;
            desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            desc.color_targets.push_back(MakeDefaultColorTargetDesc(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));
            return desc;
        };

        const SdlGpuCompiledStage* s_vs1 = hw.FindShaderMeta(vs1);
        const SdlGpuCompiledStage* s_ps1 = hw.FindShaderMeta(ps1);
        const SdlGpuCompiledStage* s_vs2 = hw.FindShaderMeta(vs2);
        const SdlGpuCompiledStage* s_ps2 = hw.FindShaderMeta(ps2);

        SDL_GPUGraphicsPipeline* pso1 = hw.PsoCache().GetOrCreate(make_desc(s_vs1, s_ps1));
        SDL_GPUGraphicsPipeline* pso2 = hw.PsoCache().GetOrCreate(make_desc(s_vs2, s_ps2));
        ok = ok && (pso1 != nullptr) && (pso2 != nullptr) && (hw.PsoCache().CachedPipelineCount() == 2u);

        SdlGpuFastPsoKey fast_key{};
        fast_key.vs_stage = s_vs1;
        fast_key.ps_stage = s_ps1;
        hw.PsoCache().RememberFast(fast_key, pso1);

        // Unregister vs1: evicts pso1 (both slow m_pipelines and fast cache) while keeping pso2 intact.
        SDL_GPUShader* old_vs1 = vs1;
        hw.UnregisterShaderMeta(vs1);
        SDL_ReleaseGPUShader(hw.GpuDevice(), vs1);
        vs1 = nullptr;

        SDL_GPUGraphicsPipeline* fast_hit = nullptr;
        ok = ok && (hw.FindShaderMeta(old_vs1) == nullptr) && (hw.PsoCache().CachedPipelineCount() == 1u) &&
             !hw.PsoCache().FindFast(fast_key, fast_hit);

        // Re-query and insert a new PSO reusing ps1 after vs1 was freed (must not UAF freed SdlGpuCompiledStage).
        SDL_GPUGraphicsPipeline* pso3 = hw.PsoCache().GetOrCreate(make_desc(s_vs2, s_ps1));
        ok = ok && (pso3 != nullptr) && (hw.PsoCache().CachedPipelineCount() == 2u);
        ok = ok && (hw.PsoCache().GetOrCreate(make_desc(s_vs2, s_ps1)) == pso3);

        // Overwrite ps1 metadata via RegisterShaderMeta: must evict pso3 before destroying old ps1 metadata.
        auto m_ps1_dup = std::make_unique<SdlGpuCompiledStage>(*s_ps1);
        hw.RegisterShaderMeta(ps1, std::move(m_ps1_dup));
        ok = ok && (hw.PsoCache().CachedPipelineCount() == 1u);

        // Unregister remaining stages and verify cache returns to 0.
        hw.UnregisterShaderMeta(ps1);
        ok = ok && (hw.PsoCache().CachedPipelineCount() == 1u);
        hw.UnregisterShaderMeta(vs2);
        ok = ok && (hw.PsoCache().CachedPipelineCount() == 0u);
        hw.UnregisterShaderMeta(ps2);
        ok = ok && (hw.PsoCache().CachedPipelineCount() == 0u);
    }

    if (vs1)
        SDL_ReleaseGPUShader(hw.GpuDevice(), vs1);
    if (ps1)
        SDL_ReleaseGPUShader(hw.GpuDevice(), ps1);
    if (vs2)
        SDL_ReleaseGPUShader(hw.GpuDevice(), vs2);
    if (ps2)
        SDL_ReleaseGPUShader(hw.GpuDevice(), ps2);

    hw.DestroyDevice();
    return ok;
}
} // namespace render_sdlgpu
} // namespace xray::render
