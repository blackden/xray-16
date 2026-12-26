#include "stdafx.h"

#include "render/backend_sdl_gpu/SdlGpuDevice.hpp"

#include "platform/DisplayMath.hpp"
#include "platform/Platform.hpp"

namespace xray::render
{
namespace
{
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

SdlGpuHW::~SdlGpuHW()
{
    DestroyDevice();
}

bool SdlGpuHW::CreateDevice(SDL_Window* sdl_window, bool debug_mode)
{
    if (m_device)
        return false;

    if (sdl_window == nullptr && SDL_WasInit(SDL_INIT_VIDEO) == 0)
    {
        const char* existing_driver = SDL_GetHint(SDL_HINT_VIDEO_DRIVER);
        if (!existing_driver || existing_driver[0] == '\0')
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");

        if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
        {
            Msg("! [sdl][gpu][error]: SDL_InitSubSystem(SDL_INIT_VIDEO) failed: %s", SDL_GetError());
            return false;
        }
        m_owns_video_subsystem = true;
    }

    m_device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL, debug_mode, nullptr);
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

    Msg("= [sdl][gpu][info]: initialized driver='%s' device='%s' depth_fmt=%d claimed_window=%d", m_driver_name.c_str(),
        m_device_name.c_str(), static_cast<int>(m_depth_stencil_format), m_window_claimed ? 1 : 0);
    return true;
}

void SdlGpuHW::DestroyDevice()
{
    if (m_device)
    {
        SDL_WaitForGPUIdle(m_device);
        if (m_window_claimed && m_window)
            SDL_ReleaseWindowFromGPUDevice(m_device, m_window);
        SDL_DestroyGPUDevice(m_device);
        m_device = nullptr;
    }

    m_window_claimed = false;
    m_window = nullptr;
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
} // namespace render_sdlgpu
} // namespace xray::render
