#pragma once

#include "shared/HWCaps.h"

#include "render/ContextValidation.hpp"

namespace xray::render::RENDER_NAMESPACE
{
class CHW
{
public:
    void CreateDevice(SDL_Window* sdlWnd);
    void DestroyDevice();

    void Reset();

    void SetPrimaryAttributes(u32& windowFlags);

    IRender::RenderContext GetCurrentContext() const;
    int MakeContextCurrent(IRender::RenderContext context) const;

    static std::pair<u32, u32> GetSurfaceSize();
    DeviceState GetDeviceState() const;
    // Observe the context after sleep/wake (#168); makes it current again when it is not.
    ContextWakeProbe ProbeContextAfterWake() const;

public:
    void BeginScene();
    void EndScene();
    void Present();

public:
    // Main window focus changes, forwarded by L3 through IRenderBackend::OnAppActivate().
    void OnAppActivate();
    void OnAppDeactivate();

private:
    void UpdateViews();
    bool ThisInstanceIsGlobal() const;

public:
    void BeginPixEvent(pcstr name) const;
    void EndPixEvent() const;

public:
    static constexpr auto IMM_CTX_ID = 0;

    CHWCaps Caps;

    u32 BackBufferCount{};
    u32 CurrentBackBuffer{};

    GLuint pFB{};
    GLuint m_defaultVAO{}; // bound when no vertex declaration is set (core profile, #46)

    SDL_Window* m_window{};

    SDL_GLContext m_context{};

    pcstr AdapterName;
    pcstr OpenGLVersionString;
    pcstr ShadingVersion;
    bool ComputeShadersSupported;
};

struct texture_upload_unit
{
    explicit texture_upload_unit(GLenum) {}
};

extern CHW HW;
} // namespace xray::render::RENDER_NAMESPACE
