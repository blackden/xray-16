#pragma once

// L2 `render` / backend_null (M3.3 #35): headless IRenderBackend for forge/hal9000/CI smoke
// tests. No GL, SDL, shader files or engine state: resources are in-memory records, frames are
// counted, ImGui rendering is a no-op object.

#include "render/IRenderBackend.hpp"
#include "render/RendererModule.hpp"

namespace xray::render
{
inline constexpr pcstr RENDERER_NULL_MODE = "renderer_null";

struct NullBackendStats
{
    uint64_t frames_begun{};
    uint64_t frames_ended{};
    uint64_t frames_presented{};
    uint64_t clears{};
    uint64_t ticks{}; // OnFrame() calls
    uint32_t live_buffers{};
    uint32_t live_textures{};
    uint32_t live_render_targets{};
};

[[nodiscard]] std::unique_ptr<IRenderBackend> CreateNullRenderBackend();

// Counters of a backend created by CreateNullRenderBackend() (or the module's backend);
// zeroed stats for any other backend.
[[nodiscard]] NullBackendStats GetNullBackendStats(const IRenderBackend& backend) noexcept;

// Process-wide module advertising `renderer_null`; GetRenderBackend() returns its own null backend.
[[nodiscard]] RendererModule* GetNullRendererModule();
} // namespace xray::render
