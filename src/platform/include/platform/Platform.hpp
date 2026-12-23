#pragma once

// L1 `platform` factory (M2.4 #26).

#include "platform/IPlatform.hpp"

#include <memory>
#include <span>

namespace xray::platform
{
// Backends compiled into this binary, native first (`macos` or `linux`), then `null`.
std::span<const Backend> AvailableBackends();

// Native backend for this OS.
Backend DefaultBackend();

const char* BackendName(Backend backend);
// "macos" / "linux" / "null"; returns false for an unknown or unavailable name.
bool ParseBackend(const char* name, Backend& out);

// Picks the backend from the command line: `-platform <name>` wins; `-headless`
// or `-dedicated` → `null`; else DefaultBackend().
Backend SelectBackend(const char* command_line);

std::unique_ptr<IPlatform> CreatePlatform(Backend backend);
} // namespace xray::platform
