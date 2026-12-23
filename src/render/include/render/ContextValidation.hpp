#pragma once

// L2 `render` (M3.4 #36, #168): the decision behind IRenderBackend::ValidateContextAfterWake().
// A backend gathers what it can observe about its context after sleep/wake (or a long stint in the
// background) into a ContextWakeProbe; IsContextUsableAfterWake() says whether rendering can go
// on or the device must be reset. Kept API-free so the policy is unit-tested headless.

namespace xray::render
{
struct ContextWakeProbe
{
    bool context_present{}; // the backend still holds a context
    bool context_current{}; // it is current on the render thread (or was made current again)
    bool reset_reported{};  // the driver reported a context reset (robustness extension)
    // Default framebuffer complete, or not attached yet (window still occluded): a missing
    // drawable is not a broken context and must not cost a reset on every Cmd-Tab.
    bool framebuffer_ok{};
    bool objects_alive{}; // backend-owned objects (offscreen FBO, default VAO) still exist
};

[[nodiscard]] constexpr bool IsContextUsableAfterWake(const ContextWakeProbe& probe) noexcept
{
    return probe.context_present && probe.context_current && !probe.reset_reported && probe.framebuffer_ok &&
           probe.objects_alive;
}
} // namespace xray::render
