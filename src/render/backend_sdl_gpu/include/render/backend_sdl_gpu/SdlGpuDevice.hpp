#pragma once

// L2 `render` / backend_sdl_gpu (M5.A-6 #102, ADR-0006):
// SDL_GPU hardware device wrapper, offscreen video bootstrap, window flag policy,
// and D24S8 -> D32_FLOAT_S8_UINT depth-stencil fallback resolution.

#include "render/IRenderBackend.hpp"
#include "render/shader_compiler/ShaderCompiler.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <string>

namespace xray::render
{
using DepthSupportProbe = bool (*)(SDL_GPUTextureFormat format, void* user_data);

[[nodiscard]] SDL_GPUTextureFormat ResolveDepthStencilFormatWithProbe(RenderFormat requested, DepthSupportProbe probe,
                                                                      void* user_data) noexcept;

[[nodiscard]] SDL_GPUTextureFormat
ResolveDepthStencilFormat(SDL_GPUDevice* device, RenderFormat requested = RenderFormat::Depth24Stencil8) noexcept;

[[nodiscard]] SDL_GPUTextureFormat ResolveRenderTextureFormat(SDL_GPUDevice* device, RenderFormat format) noexcept;

[[nodiscard]] SDL_GPUPresentMode ResolveDesiredPresentMode(bool vsync, bool supports_immediate,
                                                           bool supports_mailbox) noexcept;

class SdlGpuHW
{
public:
#ifdef DEBUG
    static constexpr bool DEFAULT_DEBUG_MODE = true;
#else
    static constexpr bool DEFAULT_DEBUG_MODE = false;
#endif

    SdlGpuHW() = default;
    ~SdlGpuHW();

    SdlGpuHW(const SdlGpuHW&) = delete;
    SdlGpuHW& operator=(const SdlGpuHW&) = delete;

    bool CreateDevice(SDL_Window* sdl_window, bool debug_mode = DEFAULT_DEBUG_MODE);
    void DestroyDevice();

    void SetPrimaryAttributes(uint32_t& window_flags) const noexcept;

    void OnAppActivate();
    void OnAppDeactivate();
    void UpdateSwapchainPresentMode(bool vsync);

    [[nodiscard]] bool IsCreated() const noexcept { return m_device != nullptr; }
    [[nodiscard]] SDL_GPUDevice* GpuDevice() const noexcept { return m_device; }
    [[nodiscard]] SDL_Window* Window() const noexcept { return m_window; }
    [[nodiscard]] bool HasClaimedWindow() const noexcept { return m_window_claimed; }
    [[nodiscard]] bool OwnsVideoSubsystem() const noexcept { return m_owns_video_subsystem; }
    [[nodiscard]] SDL_GPUPresentMode PresentMode() const noexcept { return m_present_mode; }

    [[nodiscard]] SDL_GPUTextureFormat DepthStencilFormat() const noexcept { return m_depth_stencil_format; }
    [[nodiscard]] SDL_GPUTextureFormat SwapchainFormat() const noexcept { return m_swapchain_format; }
    [[nodiscard]] SDL_GPUShaderFormat PreferredShaderFormat() const noexcept;
    [[nodiscard]] shader_compiler::TargetFormat CompilerTargetFormat() const noexcept;

    [[nodiscard]] const std::string& DriverName() const noexcept { return m_driver_name; }
    [[nodiscard]] const std::string& DeviceName() const noexcept { return m_device_name; }

    [[nodiscard]] DeviceState GetDeviceState() const noexcept;
    [[nodiscard]] bool ValidateContextAfterWake() const noexcept;

private:
    SDL_GPUDevice* m_device{};
    SDL_Window* m_window{};
    bool m_owns_video_subsystem{};
    bool m_window_claimed{};
    SDL_GPUTextureFormat m_depth_stencil_format{SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT};
    SDL_GPUTextureFormat m_swapchain_format{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM};
    int m_applied_vsync{-1};
    SDL_GPUPresentMode m_present_mode{SDL_GPU_PRESENTMODE_VSYNC};
    std::string m_driver_name;
    std::string m_device_name;
};

} // namespace xray::render
