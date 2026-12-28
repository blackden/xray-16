#include "core/xrCore.h"
#include "core/OsPaths.h"
#include "core/PlatformHooks.h"

#include "null/NullPlatform.hpp"

#include <atomic>
#include <cstdio>

namespace xray::platform::null
{
namespace
{
constexpr int NULL_SCANCODE_COUNT = 512; // == SDL_SCANCODE_COUNT; no SDL in `null`

std::atomic<std::uint32_t> g_next_window_id{1};
std::atomic<NullPlatform*> g_hooked{nullptr};

bool hook_set_clipboard(pcstr utf8)
{
    NullPlatform* const hooked = g_hooked.load(std::memory_order_acquire);
    return hooked && hooked->SetClipboardText(utf8);
}

bool hook_get_clipboard(xr_string& out)
{
    NullPlatform* const hooked = g_hooked.load(std::memory_order_acquire);
    std::string text;
    if (!hooked || !hooked->GetClipboardText(text))
        return false;
    out.assign(text.c_str(), text.size());
    return true;
}

AssertionResult hook_show_message(pcstr title, pcstr message, bool simple, void* /*parent*/)
{
    NullPlatform* const hooked = g_hooked.load(std::memory_order_acquire);
    return hooked ? hooked->ShowMessage(title, message, simple, nullptr) : AssertionResult::undefined;
}

pcstr hook_last_error()
{
    NullPlatform* const hooked = g_hooked.load(std::memory_order_acquire);
    return hooked ? hooked->GetLastError() : "";
}
} // namespace

NullWindow::NullWindow(const WindowDesc& desc)
    : m_title(desc.title), m_id(g_next_window_id.fetch_add(1)), m_width(desc.width), m_height(desc.height),
      m_mode(desc.mode), m_visible(!desc.hidden), m_skip_taskbar(desc.skip_taskbar)
{
}

bool NullWindow::SetOpacity(float alpha)
{
    m_opacity = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
    return true;
}

bool NullWindow::SetParent(IWindow* parent)
{
    if (parent == this)
        return false;
    m_parent = parent;
    return true;
}

bool NullWindow::SetMode(WindowMode mode, const DisplayMode* /*fullscreen_mode*/)
{
    m_mode = mode;
    return true;
}

const bool* NullInput::GetKeyboardState(int* numkeys) const
{
    static const bool keys[NULL_SCANCODE_COUNT]{};
    if (numkeys)
        *numkeys = NULL_SCANCODE_COUNT;
    return keys;
}

bool NullInput::SetTextInputArea(IWindow&, int x, int y, int w, int h, int cursor)
{
    if (w < 0 || h < 0)
        return false;
    m_text_area = {x, y, w, h, cursor};
    return true;
}

std::uint32_t NullInput::GetMouseState(float* x, float* y) const
{
    if (x)
        *x = 0.0f;
    if (y)
        *y = 0.0f;
    return 0;
}

NullPlatform::~NullPlatform()
{
    Shutdown();
}

void NullPlatform::Shutdown()
{
    if (m_hooks_installed)
    {
        ::core::SetPlatformHooks({});
        g_hooked.store(nullptr, std::memory_order_release);
        m_hooks_installed = false;
    }
}

void NullPlatform::InstallCoreHooks()
{
    ::core::PlatformHooks hooks;
    hooks.set_clipboard_text = hook_set_clipboard;
    hooks.get_clipboard_text = hook_get_clipboard;
    hooks.show_message = hook_show_message;
    hooks.last_error = hook_last_error;
    hooks.pump_events = nullptr; // nothing to pump
    g_hooked.store(this, std::memory_order_release);
    ::core::SetPlatformHooks(hooks);
    m_hooks_installed = true;
}

std::string NullPlatform::GetExecutableDir() const
{
    string_path dir{};
    return ::core::GetExecutableDir(dir, sizeof dir) ? dir : "";
}

std::string NullPlatform::GetUserPrefDir(const char* org, const char* app) const
{
    string_path dir{};
    return ::core::GetUserPrefDir(org, app, dir, sizeof dir) ? dir : "";
}

bool NullPlatform::SetClipboardText(const char* utf8)
{
    std::lock_guard<std::mutex> lock(m_clipboard_mutex);
    m_clipboard = utf8 ? utf8 : "";
    return true;
}

bool NullPlatform::GetClipboardText(std::string& out) const
{
    std::lock_guard<std::mutex> lock(m_clipboard_mutex);
    out = m_clipboard;
    return !out.empty();
}

AssertionResult NullPlatform::ShowMessage(const char* title, const char* message, bool simple, IWindow* /*parent*/)
{
    std::fprintf(stderr, "[%s] %s\n", title ? title : "", message ? message : "");
    std::fflush(stderr);
    return simple ? AssertionResult::ok : AssertionResult::undefined;
}

std::unique_ptr<IWindow> NullPlatform::CreateWindow(const WindowDesc& desc)
{
    return std::make_unique<NullWindow>(desc);
}
} // namespace xray::platform::null
