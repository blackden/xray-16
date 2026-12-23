#pragma once

// L0 `core` -> L1 `platform` inversion point (M2.4 #26).
// `core` has no SDL and never includes `platform/`. OS services that need a GUI
// session (clipboard, message boxes, event pumping) are callbacks filled by
// `xray::platform::IPlatform::InstallCoreHooks()`. Every pointer defaults to
// `nullptr` (= headless): clipboard is empty, copy only logs, message boxes go
// to stderr. Pure OS paths (no GUI needed) live in `core/OsPaths.h`.

#include "core/xr_types.h"
#include "xrCommon/xr_string.h"

enum class AssertionResult : int;

namespace core
{
struct PlatformHooks
{
    // Clipboard, UTF-8. `set_clipboard_text` returns false on failure.
    bool (*set_clipboard_text)(pcstr utf8) = nullptr;
    // Fills `out` and returns true when the clipboard has text.
    bool (*get_clipboard_text)(xr_string& out) = nullptr;

    // Error dialog. `simple` = one "OK" button (returns `ok`); otherwise
    // Continue / Try again / Cancel → `ignore` / `tryAgain` / `abort`,
    // `undefined` when the dialog could not be shown.
    // `parent` is `IWindowHandler::GetApplicationWindow()` (may be nullptr).
    AssertionResult (*show_message)(pcstr title, pcstr message, bool simple, void* parent) = nullptr;

    // Last backend error text (SDL_GetError); never nullptr when set.
    pcstr (*last_error)() = nullptr;

    // Pump OS events from the main thread while it waits for tasks
    // (TaskManager), so the window server does not mark the app as hung.
    void (*pump_events)() = nullptr;
};

void SetPlatformHooks(const PlatformHooks& hooks);
const PlatformHooks& GetPlatformHooks();

// `hooks.last_error()` or "" when no platform is installed.
pcstr PlatformLastError();
} // namespace core
