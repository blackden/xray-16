// CTest `platform_backend` (M2.5 #27): backend selection flags and the `null` backend's
// window / input / clipboard bookkeeping. `null` never touches SDL, so no display is needed.

#include "common/xr_test.hpp"

#include "Common/Platform.hpp"
#include "platform/Platform.hpp"

#include <algorithm>
#include <cstdlib>
#include <string>

using namespace xray::platform;

namespace
{
void test_backend_names()
{
    CHECK_STR(BackendName(Backend::MacOS), "macos");
    CHECK_STR(BackendName(Backend::Linux), "linux");
    CHECK_STR(BackendName(Backend::Null), "null");

    Backend parsed{};
    CHECK(ParseBackend("null", parsed) && parsed == Backend::Null);
    CHECK(ParseBackend(BackendName(DefaultBackend()), parsed) && parsed == DefaultBackend());
    CHECK(!ParseBackend(nullptr, parsed));
    CHECK(!ParseBackend("", parsed));
    CHECK(!ParseBackend("NULL", parsed)); // case-sensitive

    const auto available = AvailableBackends();
    CHECK_EQ(available.size(), 2u);
    CHECK(available[0] == DefaultBackend());
    CHECK(std::find(available.begin(), available.end(), Backend::Null) != available.end());
}

void test_select_backend_flags()
{
    CHECK(SelectBackend(nullptr) == DefaultBackend());
    CHECK(SelectBackend("") == DefaultBackend());
    CHECK(SelectBackend("-headless") == Backend::Null);
    CHECK(SelectBackend("-dedicated") == Backend::Null);
    CHECK(SelectBackend("-nointro -headless -ltx user.ltx") == Backend::Null);
    CHECK(SelectBackend("-platform null") == Backend::Null);
    CHECK(SelectBackend("-platform   null -nosound") == Backend::Null);

    // `-platform` wins over -headless.
    const std::string native = std::string("-headless -platform ") + BackendName(DefaultBackend());
    CHECK(SelectBackend(native.c_str()) == DefaultBackend());

    // Whole words only.
    CHECK(SelectBackend("-headlessX") == DefaultBackend());
    CHECK(SelectBackend("x-headless") == DefaultBackend());
    CHECK(SelectBackend("-platformnull") == DefaultBackend());
}

void test_null_window_bookkeeping()
{
    const auto platform = CreatePlatform(Backend::Null);
    CHECK(platform != nullptr);
    if (!platform)
        return;
    CHECK(platform->GetBackend() == Backend::Null);
    CHECK(platform->Initialize({}));
    CHECK(platform->GetDisplays().empty());
    CHECK(platform->WrapWindow(nullptr) == nullptr);

    WindowDesc desc;
    desc.width = 1280;
    desc.height = 720;
    const auto window = platform->CreateWindow(desc);
    CHECK(window != nullptr);
    if (!window)
        return;

    CHECK(window->GetNativeHandle() == nullptr);
    CHECK(window->GetId() != 0);

    int w = 0, h = 0;
    window->GetSize(w, h);
    CHECK_EQ(w, 1280);
    CHECK_EQ(h, 720);
    window->SetSize(1920, 1080);
    window->GetSizeInPixels(w, h); // null: pixels == logical
    CHECK_EQ(w, 1920);
    CHECK_EQ(h, 1080);
    CHECK_NEAR(window->GetPixelDensity(), 1.0, 1e-6);

    CHECK(window->GetMode() == WindowMode::Windowed);
    CHECK(window->SetMode(WindowMode::Borderless));
    CHECK(window->GetMode() == WindowMode::Borderless);
    CHECK(window->SetMode(WindowMode::Fullscreen));
    CHECK(window->GetMode() == WindowMode::Fullscreen);

    // A headless window never has focus: the engine must not grab the mouse for it.
    CHECK(!window->HasInputFocus());
    CHECK(!window->IsMinimized());
    CHECK(!window->CreateGLContext({}));

    // Two windows get distinct ids (the main-window filter relies on it).
    const auto other = platform->CreateWindow(desc);
    CHECK(other != nullptr && other->GetId() != window->GetId());

    IInput& input = platform->GetInput();
    CHECK(!input.IsTextInputActive(*window));
    input.StartTextInput(*window);
    CHECK(input.IsTextInputActive(*window));
    input.StopTextInput(*window);
    CHECK(!input.IsTextInputActive(*window));
    CHECK(input.SetRelativeMouseMode(*window, true) && input.GetRelativeMouseMode(*window));
    int numkeys = 0;
    CHECK(input.GetKeyboardState(&numkeys) != nullptr && numkeys == 512);

    platform->Shutdown();
}

// M3.6 #38: host extensions used by devtools (ImGui viewports, IME, cursor, mouse capture).
void test_null_host_extensions()
{
    static_assert(static_cast<int>(SystemCursor::Arrow) == 0);
    static_assert(static_cast<int>(SystemCursor::NotAllowed) == 10, "SystemCursor order is part of the L1 contract");
    CHECK(!WindowDesc{}.skip_taskbar);

    const auto platform = CreatePlatform(Backend::Null);
    if (!platform)
    {
        CHECK(false);
        return;
    }
    WindowDesc desc;
    desc.skip_taskbar = true;
    const auto main = platform->CreateWindow({});
    const auto child = platform->CreateWindow(desc);
    CHECK(main && child);
    if (!main || !child)
        return;

    CHECK_NEAR(child->GetOpacity(), 1.0, 1e-6);
    CHECK(child->SetOpacity(0.25f));
    CHECK_NEAR(child->GetOpacity(), 0.25, 1e-6);
    CHECK(child->SetOpacity(7.0f)); // clamped
    CHECK_NEAR(child->GetOpacity(), 1.0, 1e-6);
    CHECK(child->SetOpacity(-1.0f));
    CHECK_NEAR(child->GetOpacity(), 0.0, 1e-6);

    CHECK(!child->SetParent(child.get())); // never its own parent
    CHECK(child->SetParent(main.get()));
    CHECK(child->SetParent(nullptr));

    IInput& input = platform->GetInput();
    CHECK(input.GetSystemCursor() == SystemCursor::Arrow);
    for (const SystemCursor cursor :
         {SystemCursor::TextInput, SystemCursor::Wait, SystemCursor::Crosshair, SystemCursor::Progress,
          SystemCursor::ResizeNWSE, SystemCursor::ResizeNESW, SystemCursor::ResizeEW, SystemCursor::ResizeNS,
          SystemCursor::ResizeAll, SystemCursor::NotAllowed, SystemCursor::Arrow})
    {
        CHECK(input.SetSystemCursor(cursor));
        CHECK(input.GetSystemCursor() == cursor);
    }
    CHECK(input.SetTextInputArea(*main, 10, 20, 1, 16, 0));
    CHECK(!input.SetTextInputArea(*main, 0, 0, -1, 16, 0)); // negative size rejected
    CHECK(input.CaptureMouse(true));
    CHECK(input.CaptureMouse(false));
    input.SetMouseFocusClickthrough(true);
    input.SetMouseFocusClickthrough(false);
}

void test_null_clipboard_roundtrip()
{
    const auto platform = CreatePlatform(Backend::Null);
    if (!platform)
    {
        CHECK(false);
        return;
    }
    std::string out;
    CHECK(!platform->GetClipboardText(out));
    const char* utf8 = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xBF\xD1\x8F\xD1\x82\xD1\x8C"; // "Припять"
    CHECK(platform->SetClipboardText(utf8));
    CHECK(platform->GetClipboardText(out));
    CHECK_STR(out, utf8);
    CHECK(platform->SetClipboardText(nullptr));
    CHECK(!platform->GetClipboardText(out));
}

#if !defined(XR_PLATFORM_APPLE)
void test_sdl_offscreen_displays()
{
    const char* prev_driver = std::getenv("SDL_VIDEODRIVER");
    const std::string saved_driver = prev_driver ? prev_driver : "";
    const bool had_driver = (prev_driver != nullptr);

    for (const char* driver : {"offscreen", "dummy"})
    {
        setenv("SDL_VIDEODRIVER", driver, 1);

        const auto platform = CreatePlatform(DefaultBackend());
        CHECK(platform != nullptr);
        if (!platform)
            continue;

        PlatformDesc desc;
        desc.video = true;
        desc.gamepad = false;
        CHECK(platform->Initialize(desc));

        // SDL_VIDEODRIVER=offscreen|dummy has 0 fullscreen modes and NULL array;
        // GetDisplays() must skip SDL_GetFullscreenDisplayModes (UBSan null-pointer memcpy).
        const auto displays = platform->GetDisplays();
        CHECK(!displays.empty());
        if (!displays.empty())
        {
            CHECK(displays[0].desktop.width > 0);
            CHECK(displays[0].desktop.height > 0);
        }

        WindowDesc win_desc;
        win_desc.width = 640;
        win_desc.height = 480;
        win_desc.hidden = true;
        win_desc.opengl = false;
        if (const auto window = platform->CreateWindow(win_desc))
            (void)window->SetMode(WindowMode::Fullscreen);

        platform->Shutdown();
    }

    if (had_driver)
        setenv("SDL_VIDEODRIVER", saved_driver.c_str(), 1);
    else
        unsetenv("SDL_VIDEODRIVER");
}
#endif
} // namespace

int main()
{
    test_backend_names();
    test_select_backend_flags();
    test_null_window_bookkeeping();
    test_null_clipboard_roundtrip();
    test_null_host_extensions();
#if !defined(XR_PLATFORM_APPLE)
    test_sdl_offscreen_displays();
#endif
    return xr_test::finish("platform_backend");
}
