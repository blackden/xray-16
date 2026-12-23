// glHW.cpp: implementation of the OpenGL specialisation of CHW.
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#pragma hdrstop

#include "glHW.h"

#include "platform/DisplayMath.hpp"
#include "platform/Platform.hpp"

namespace xray::render::RENDER_NAMESPACE
{
CHW HW;

void CALLBACK OnDebugCallback(GLenum /*source*/, GLenum /*type*/, GLuint id, GLenum severity, GLsizei /*length*/,
                              const GLchar* message, const void* /*userParam*/)
{
    if (severity != GL_DEBUG_SEVERITY_NOTIFICATION)
        Log(message, id);
}

static_assert(std::is_same_v<decltype(&OnDebugCallback), GLDEBUGPROC>);

void UpdateVSync()
{
    if (RDevice().device_flags.test(rsVSync))
    {
        // Try adaptive vsync first (SDL3: false on failure)
        if (!SDL_GL_SetSwapInterval(-1))
            SDL_GL_SetSwapInterval(1);
    }
    else
    {
        SDL_GL_SetSwapInterval(0);
    }
}

void CHW::OnAppActivate()
{
    // Only undo our own minimize: restoring unconditionally also un-zoomed a window the user
    // had just maximized with a title-bar double-click (#116, #48).
    if (m_window && (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED))
        SDL_RestoreWindow(m_window);
}

void CHW::OnAppDeactivate()
{
    if (!m_window)
        return;

    using namespace xray::platform;
    WindowMode mode = WindowMode::Windowed;
    if (RDevice().device_mode.WindowStyle == rsFullscreen)
        mode = WindowMode::Fullscreen;
    else if (RDevice().device_mode.WindowStyle == rsFullscreenBorderless)
        mode = WindowMode::Borderless;

    // macOS fullscreen is a Space: minimizing it on Cmd-Tab fights the Space switch (#99).
    // DefaultBackend() is the running backend here: only the native backend creates an SDL
    // window (`null` has none, so `m_window` is nullptr and we returned above), and a binary
    // holds just the native backend plus `null` (Platform.cpp `available_backends`).
    if (MinimizeOnFocusLoss(DefaultBackend(), mode))
        SDL_MinimizeWindow(m_window);
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
void CHW::CreateDevice(SDL_Window* hWnd)
{
    ZoneScoped;

    m_window = hWnd;

    R_ASSERT(m_window);

    // SDL3 has no per-window display pixel format: the GL framebuffer format comes from
    // the SDL_GL_* attributes set in SetPrimaryAttributes() before the window was created.

    Caps.fTarget = D3DFMT_A8R8G8B8;
    Caps.fDepth = D3DFMT_D24S8;

    // Create the context
    m_context = SDL_GL_CreateContext(m_window);
    if (m_context == nullptr)
    {
        Log("! OpenGL: could not create drawing context:", SDL_GetError());
        return;
    }

    if (MakeContextCurrent(IRender::PrimaryContext) != 0)
    {
        Log("! OpenGL: could not make context current:", SDL_GetError());
        return;
    }

    int version;
    {
        ZoneScopedN("gladLoadGL");
        version = gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress));
    }
    if (version == 0)
    {
        Log("! OpenGL: could not initialize GLAD.");
        if (const auto err = SDL_GetError(); err && err[0])
            Log("SDL Error:", err);
        return;
    }

    if (ThisInstanceIsGlobal())
    {
        UpdateVSync();

#ifdef DEBUG
        if (glDebugMessageCallback)
        {
            CHK_GL(glEnable(GL_DEBUG_OUTPUT));
            CHK_GL(glDebugMessageCallback((GLDEBUGPROC)OnDebugCallback, nullptr));
        }
#endif // DEBUG
    }

    int iMaxVTFUnits, iMaxCTIUnits;
    glGetIntegerv(GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS, &iMaxVTFUnits);
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &iMaxCTIUnits);

    AdapterName = reinterpret_cast<pcstr>(glGetString(GL_RENDERER));
    OpenGLVersionString = reinterpret_cast<pcstr>(glGetString(GL_VERSION));
    ShadingVersion = reinterpret_cast<pcstr>(glGetString(GL_SHADING_LANGUAGE_VERSION));

    Msg("* GPU vendor: [%s] device: [%s]", glGetString(GL_VENDOR), AdapterName);
    Msg("* GPU OpenGL version: %s", OpenGLVersionString);
    Msg("* GPU OpenGL shading language version: %s", ShadingVersion);
    Msg("* GPU OpenGL VTF units: [%d] CTI units: [%d]", iMaxVTFUnits, iMaxCTIUnits);

    ComputeShadersSupported = false; // XXX: Implement compute shaders support

    // Core profile requires a non-zero VAO for every draw. Per-format VAOs come from
    // CBackend::set_Format(); a draw issued before the first one, or with a null declaration,
    // hit a GL_INVALID_OPERATION storm on Apple GL 4.1. The persistent default VAO is the
    // known-good fallback for the lifetime of the context.
    glGenVertexArrays(1, &m_defaultVAO);
    CHK_GL(glBindVertexArray(m_defaultVAO));

    if (glGenFramebuffers && glBindFramebuffer)
        UpdateViews();
}

void CHW::DestroyDevice()
{
    if (m_defaultVAO)
    {
        glBindVertexArray(0);
        glDeleteVertexArrays(1, &m_defaultVAO);
        m_defaultVAO = 0;
    }

    CHK_GL(glDeleteFramebuffers(1, &pFB));
    pFB = 0;

    const auto context = SDL_GL_GetCurrentContext();
    if (context == m_context)
        SDL_GL_MakeCurrent(nullptr, nullptr);

    SDL_GL_DestroyContext(m_context);
    m_context = nullptr;
}

//////////////////////////////////////////////////////////////////////
// Resetting device
//////////////////////////////////////////////////////////////////////
void CHW::Reset()
{
    ZoneScoped;

    // Reset is also the wake-recovery path (#168): the context may have been detached or may
    // have lost its objects while asleep.
    // No GL call below may run without a current context: give up, the wake validation reports it.
    if (!m_context)
    {
        Log("! OpenGL: no context to reset");
        return;
    }
    if (GetCurrentContext() != IRender::PrimaryContext && MakeContextCurrent(IRender::PrimaryContext) != 0)
    {
        Log("! OpenGL: could not make context current on reset:", SDL_GetError());
        return;
    }
    // Errors left from before the reset belong to no call below.
    for (int i = 0; i < 32 && glGetError() != GL_NO_ERROR; ++i)
    {
    }

    if (m_defaultVAO == 0 || !glIsVertexArray(m_defaultVAO))
    {
        m_defaultVAO = 0;
        glGenVertexArrays(1, &m_defaultVAO);
    }
    CHK_GL(glBindVertexArray(m_defaultVAO));

    // A framebuffer name the context no longer knows must not be passed back to it.
    if (pFB != 0 && glIsFramebuffer(pFB))
        CHK_GL(glDeleteFramebuffers(1, &pFB));
    pFB = 0;
    UpdateViews();

    UpdateVSync();
}

void CHW::SetPrimaryAttributes(u32& windowFlags)
{
    windowFlags |= SDL_WINDOW_OPENGL;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);

    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);

    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    if (!strstr(Core.Params, "-no_gl_context"))
    {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    }
}

IRender::RenderContext CHW::GetCurrentContext() const
{
    const auto context = SDL_GL_GetCurrentContext();
    if (context == m_context)
        return IRender::PrimaryContext;
    return IRender::NoContext;
}

int CHW::MakeContextCurrent(IRender::RenderContext context) const
{
    switch (context)
    {
    // Keeps the SDL2 contract for callers (0 = success): SDL3 returns bool.
    case IRender::NoContext:
        return SDL_GL_MakeCurrent(nullptr, nullptr) ? 0 : -1;

    case IRender::PrimaryContext:
        return SDL_GL_MakeCurrent(m_window, m_context) ? 0 : -1;

    default:
        NODEFAULT;
    }
    return -1;
}

void CHW::UpdateViews()
{
    // Create the default framebuffer
    glGenFramebuffers(1, &pFB);
    CHK_GL(glBindFramebuffer(GL_FRAMEBUFFER, pFB));

    BackBufferCount = 1;
}

void CHW::BeginScene() {}
void CHW::EndScene() {}

void CHW::Present()
{
#if 0 // kept for historical reasons
    RImplementation.Target->phase_flip();
#else
    // The render size is the drawable in pixels (GetSurfaceSize); it can lag behind it for a
    // frame (a display move or Space switch not yet reconciled). Stretch to the whole drawable
    // instead of copying 1:1 into its corner (#212, #100).
    const GLint width = static_cast<GLint>(RDevice().dwWidth);
    const GLint height = static_cast<GLint>(RDevice().dwHeight);
    int drawableW = 0, drawableH = 0;
    if (!SDL_GetWindowSizeInPixels(m_window, &drawableW, &drawableH) || drawableW <= 0 || drawableH <= 0)
    {
        drawableW = width;
        drawableH = height;
    }
    const bool scaled = drawableW != width || drawableH != height;

    // glBlitFramebuffer honours the scissor test: a scissor rect left over from ImGui / UI
    // clipped the whole frame into the bottom-left corner (#27). Off for the blit, then restored.
    const GLboolean scissorWas = glIsEnabled(GL_SCISSOR_TEST);
    if (scissorWas)
        glDisable(GL_SCISSOR_TEST);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, pFB);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, width, height, 0, 0, drawableW, drawableH, GL_COLOR_BUFFER_BIT,
                      scaled ? GL_LINEAR : GL_NEAREST);

    if (scissorWas)
        glEnable(GL_SCISSOR_TEST);
#endif

    SDL_GL_SwapWindow(m_window); // on the web the frame is presented when the loop callback returns
    CurrentBackBuffer = (CurrentBackBuffer + 1) % BackBufferCount;
}

DeviceState CHW::GetDeviceState() const
{
    //  TODO: OGL: Implement GetDeviceState
    return DeviceState::Normal;
}

ContextWakeProbe CHW::ProbeContextAfterWake() const
{
    ContextWakeProbe probe;
    probe.context_present = m_context != nullptr;
    if (!probe.context_present)
        return probe;

    probe.context_current =
        GetCurrentContext() == IRender::PrimaryContext || MakeContextCurrent(IRender::PrimaryContext) == 0;
    if (!probe.context_current)
        return probe;

    // Errors raised while asleep belong to no frame: drop them so the next CHK_GL is honest.
    for (int i = 0; i < 32 && glGetError() != GL_NO_ERROR; ++i)
    {
    }

    // Robustness (GL 4.5 / KHR_robustness) is absent on Apple GL 4.1: the remaining checks
    // still catch a context that lost its objects.
    if (glGetGraphicsResetStatus)
        probe.reset_reported = glGetGraphicsResetStatus() != GL_NO_ERROR;

    GLint drawFramebuffer = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    const GLenum status = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(drawFramebuffer));
    probe.framebuffer_ok = status == GL_FRAMEBUFFER_COMPLETE || status == GL_FRAMEBUFFER_UNDEFINED;

    probe.objects_alive = (pFB == 0 || glIsFramebuffer(pFB)) && (m_defaultVAO == 0 || glIsVertexArray(m_defaultVAO));
    return probe;
}

std::pair<u32, u32> CHW::GetSurfaceSize()
{
    // Physical drawable pixels (Retina 2x), the render size the engine sets dwWidth/dwHeight
    // to; RDevice().device_mode holds logical points and is only the fallback (no window yet, zero size).
    int w = 0, h = 0;
    if (HW.m_window && SDL_GetWindowSizeInPixels(HW.m_window, &w, &h) && w > 0 && h > 0)
        return {static_cast<u32>(w), static_cast<u32>(h)};
    return {RDevice().device_mode.Width, RDevice().device_mode.Height};
}

bool CHW::ThisInstanceIsGlobal() const
{
    return this == &HW;
}

void CHW::BeginPixEvent(pcstr name) const
{
    if (glPushDebugGroup)
        glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0, -1, name);
}

void CHW::EndPixEvent() const
{
    if (glPushDebugGroup)
        glPopDebugGroup();
}
} // namespace xray::render::RENDER_NAMESPACE
