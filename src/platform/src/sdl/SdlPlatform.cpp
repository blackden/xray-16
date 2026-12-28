#include "core/xrCore.h"
#include "core/PlatformHooks.h"

#include "sdl/SdlPlatform.hpp"
#include "sdl/SdlWindow.hpp"
#include "platform/AlertFormat.hpp"

#include <SDL3/SDL.h>

#include <atomic>
#include <cstdio>

namespace xray::platform::sdl
{
namespace
{
// The platform whose hooks are installed into `core` (one per process).
std::atomic<SdlPlatform*> g_hooked{nullptr};

constexpr SDL_MessageBoxButtonData assert_buttons[] = {
    /* .flags, .buttonID, .text */
    {0, static_cast<int>(AssertionResult::ignore), "Continue"},
    {0, static_cast<int>(AssertionResult::tryAgain), "Try again"},
    {0, static_cast<int>(AssertionResult::abort), "Cancel"},
};

AssertionResult show_message(pcstr title, pcstr message, bool simple, SDL_Window* parent)
{
    const std::string formatted = message ? TruncateAlertMessage(message) : std::string{};
    pcstr displayMessage = formatted.c_str();

    // SDL3 / AppKit modal alerts must only run on the main thread; off-main-thread callers
    // emit cleanly to stderr so Cocoa / WindowServer can never deadlock.
    if (!SDL_IsMainThread())
    {
        std::fprintf(stderr, "[%s] %s\n", title ? title : "", displayMessage);
        std::fflush(stderr);
        return simple ? AssertionResult::ok : AssertionResult::undefined;
    }

    if (simple)
    {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, displayMessage, parent);
        return AssertionResult::ok;
    }

    const SDL_MessageBoxData data = {
        SDL_MESSAGEBOX_ERROR, parent, title, displayMessage, static_cast<int>(SDL_arraysize(assert_buttons)),
        assert_buttons,       nullptr};

    int button = -1;
    SDL_ShowMessageBox(&data, &button);
    return static_cast<AssertionResult>(button);
}

// SDL log → engine log: "<mark> [sdl][<category>][<priority>]: <message>".
void SDLCALL log_output(void* /*userdata*/, int category, SDL_LogPriority priority, const char* message)
{
    pcstr from;
    switch (category)
    {
    case SDL_LOG_CATEGORY_APPLICATION:
        from = "application";
        break;
    case SDL_LOG_CATEGORY_ERROR:
        from = "error";
        break;
    case SDL_LOG_CATEGORY_ASSERT:
        from = "assert";
        break;
    case SDL_LOG_CATEGORY_SYSTEM:
        from = "system";
        break;
    case SDL_LOG_CATEGORY_AUDIO:
        from = "audio";
        break;
    case SDL_LOG_CATEGORY_VIDEO:
        from = "video";
        break;
    case SDL_LOG_CATEGORY_RENDER:
        from = "render";
        break;
    case SDL_LOG_CATEGORY_INPUT:
        from = "input";
        break;
    case SDL_LOG_CATEGORY_TEST:
        from = "test";
        break;
    case SDL_LOG_CATEGORY_GPU:
        from = "gpu";
        break;
    default:
        from = category >= SDL_LOG_CATEGORY_CUSTOM ? "custom" : "unknown";
        break;
    }

    char mark;
    pcstr type;
    switch (priority)
    {
    case SDL_LOG_PRIORITY_TRACE:
        mark = '%';
        type = "trace";
        break;
    case SDL_LOG_PRIORITY_VERBOSE:
        mark = '%';
        type = "verbose";
        break;
    case SDL_LOG_PRIORITY_DEBUG:
        mark = '#';
        type = "debug";
        break;
    case SDL_LOG_PRIORITY_INFO:
        mark = '=';
        type = "info";
        break;
    case SDL_LOG_PRIORITY_WARN:
        mark = '~';
        type = "warn";
        break;
    case SDL_LOG_PRIORITY_ERROR:
        mark = '!';
        type = "error";
        break;
    case SDL_LOG_PRIORITY_CRITICAL:
        mark = '$';
        type = "critical";
        break;
    default:
        mark = ' ';
        type = "unknown";
        break;
    }

    Msg("%c [sdl][%s][%s]: %s", mark, from, type, message ? message : "");
}

// SDL_assert → xrDebug::Fail (same dialog and crash path as engine asserts).
SDL_AssertState SDLCALL assertion_handler(const SDL_AssertData* data, void* /*userdata*/)
{
    if (data->always_ignore)
        return SDL_ASSERTION_ALWAYS_IGNORE;

    static constexpr pcstr desc = "SDL3 assertion triggered";
    bool alwaysIgnore = false;

    const auto result =
        xrDebug::Fail(alwaysIgnore, {data->filename, data->linenum, data->function}, data->condition, desc);

    switch (result)
    {
    case AssertionResult::ignore:
        return SDL_ASSERTION_ALWAYS_IGNORE;
    case AssertionResult::tryAgain:
        return SDL_ASSERTION_RETRY;
    case AssertionResult::abort:
        return SDL_ASSERTION_ABORT;
    case AssertionResult::undefined:
    case AssertionResult::ok:
    default:
        return SDL_ASSERTION_IGNORE;
    }
}

// `core::PlatformHooks` trampolines (plain function pointers).
bool hook_set_clipboard(pcstr utf8)
{
    SdlPlatform* const hooked = g_hooked.load(std::memory_order_acquire);
    return hooked && hooked->SetClipboardText(utf8);
}

bool hook_get_clipboard(xr_string& out)
{
    SdlPlatform* const hooked = g_hooked.load(std::memory_order_acquire);
    std::string text;
    if (!hooked || !hooked->GetClipboardText(text))
        return false;
    out.assign(text.c_str(), text.size());
    return true;
}

AssertionResult hook_show_message(pcstr title, pcstr message, bool simple, void* parent)
{
    return show_message(title, message, simple, static_cast<SDL_Window*>(parent));
}

pcstr hook_last_error()
{
    return SDL_GetError();
}

void hook_pump_events()
{
    SDL_PumpEvents();
}
} // namespace

SdlPlatform::~SdlPlatform()
{
    Shutdown();
}

void SdlPlatform::ApplyPlatformHints(const PlatformDesc& desc)
{
    SDL_SetHint(SDL_HINT_APP_NAME, desc.app_name.c_str());
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_AUTO_CAPTURE, "0");
#if defined(XR_PLATFORM_APPLE)
    // Before SDL_Init: Cocoa reads it when the video subsystem starts. Fullscreen
    // goes to its own Space (SDL3 default, pinned explicitly).
    SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "1");
#endif
}

bool SdlPlatform::Initialize(const PlatformDesc& desc)
{
    if (m_initialized)
        return true;

    ApplyPlatformHints(desc);
    SDL_SetLogOutputFunction(log_output, nullptr);
    SDL_SetAssertionHandler(assertion_handler, nullptr);

    SDL_InitFlags flags = 0;
    if (desc.video)
        flags |= SDL_INIT_VIDEO;
    if (desc.gamepad)
        flags |= SDL_INIT_GAMEPAD;

    // SDL3: true on success; text input is off by default (per window), no SDL_StopTextInput needed.
    m_initialized = SDL_Init(flags);
    return m_initialized;
}

void SdlPlatform::Shutdown()
{
    if (m_hooks_installed)
    {
        ::core::SetPlatformHooks({});
        g_hooked.store(nullptr, std::memory_order_release);
        m_hooks_installed = false;
    }
    if (m_initialized)
    {
        SDL_SetAssertionHandler(nullptr, nullptr);
        m_input.ReleaseCursors(); // SDL_Cursor objects die with the video subsystem
        SDL_Quit();
        m_initialized = false;
    }
}

void SdlPlatform::InstallCoreHooks()
{
    ::core::PlatformHooks hooks;
    hooks.set_clipboard_text = hook_set_clipboard;
    hooks.get_clipboard_text = hook_get_clipboard;
    hooks.show_message = hook_show_message;
    hooks.last_error = hook_last_error;
    hooks.pump_events = hook_pump_events;
    g_hooked.store(this, std::memory_order_release);
    ::core::SetPlatformHooks(hooks);
    m_hooks_installed = true;
}

void SdlPlatform::PumpEvents()
{
    SDL_PumpEvents();
}

bool SdlPlatform::QuitRequested()
{
    // SDL2's SDL_QuitRequested() macro, removed in SDL3.
    SDL_PumpEvents();
    return SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_EVENT_QUIT, SDL_EVENT_QUIT) > 0;
}

void SdlPlatform::RequestQuit()
{
    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&quit);
}

std::string SdlPlatform::GetExecutableDir() const
{
    const char* base = SDL_GetBasePath(); // SDL3: cached by SDL, never freed by the caller
    return base ? base : "";
}

std::string SdlPlatform::GetUserPrefDir(const char* org, const char* app) const
{
    char* pref = SDL_GetPrefPath(org, app); // SDL3: caller frees
    std::string result = pref ? pref : "";
    SDL_free(pref);
    return result;
}

bool SdlPlatform::SetClipboardText(const char* utf8)
{
    return SDL_SetClipboardText(utf8);
}

bool SdlPlatform::GetClipboardText(std::string& out) const
{
    if (!SDL_HasClipboardText())
        return false;
    char* text = SDL_GetClipboardText(); // "" (not nullptr) on failure
    if (!text)
        return false;
    out = text;
    SDL_free(text);
    return !out.empty();
}

AssertionResult SdlPlatform::ShowMessage(const char* title, const char* message, bool simple, IWindow* parent)
{
    return show_message(title, message, simple, parent ? static_cast<SDL_Window*>(parent->GetNativeHandle()) : nullptr);
}

const char* SdlPlatform::GetLastError() const
{
    return SDL_GetError();
}

std::vector<DisplayInfo> SdlPlatform::GetDisplays() const
{
    std::vector<DisplayInfo> result;
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    for (int i = 0; displays && i < count; ++i)
    {
        DisplayInfo info;
        info.id = displays[i];
        if (const char* name = SDL_GetDisplayName(displays[i]))
            info.name = name;

        SDL_Rect bounds{};
        if (SDL_GetDisplayBounds(displays[i], &bounds))
        {
            info.x = bounds.x;
            info.y = bounds.y;
            info.width = bounds.w;
            info.height = bounds.h;
        }
        if (const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(displays[i]))
            info.desktop = {desktop->w, desktop->h, desktop->refresh_rate, desktop->pixel_density};

        if (!IsHeadlessVideoDriver())
        {
            int mode_count = 0;
            SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(displays[i], &mode_count);
            for (int m = 0; modes && m < mode_count; ++m)
                info.fullscreen_modes.push_back(
                    {modes[m]->w, modes[m]->h, modes[m]->refresh_rate, modes[m]->pixel_density});
            SDL_free(modes);
        }
        else if (info.desktop.width > 0 && info.desktop.height > 0)
        {
            info.fullscreen_modes.push_back(info.desktop);
        }

        result.push_back(std::move(info));
    }
    SDL_free(displays);
    return result;
}

std::unique_ptr<IWindow> SdlPlatform::CreateWindow(const WindowDesc& desc)
{
    auto window = std::make_unique<SdlWindow>(desc);
    if (!window->IsValid())
        return nullptr;
    return window;
}

bool SdlPlatform::SetGammaRamp(IWindow& /*window*/, const std::uint16_t* /*red*/, const std::uint16_t* /*green*/,
                               const std::uint16_t* /*blue*/, int /*size*/)
{
    return SDL_SetError("gamma ramps are not available in SDL3 on this backend");
}

std::unique_ptr<IWindow> SdlPlatform::WrapWindow(void* native_handle)
{
    if (!native_handle)
        return nullptr;
    return std::make_unique<SdlWindow>(static_cast<SDL_Window*>(native_handle));
}
} // namespace xray::platform::sdl
