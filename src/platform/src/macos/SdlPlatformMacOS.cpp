// `macos` backend: SDL3 on Cocoa. Native helpers that SDL3 no longer covers
// live here (CoreGraphics gamma); Spaces / title bar / Retina fixes are M2.5.

#include "sdl/SdlPlatform.hpp"

#include <SDL3/SDL.h>

#include <CoreGraphics/CoreGraphics.h>

#include <memory>
#include <vector>

namespace xray::platform
{
namespace
{
class SdlPlatformMacOS final : public sdl::SdlPlatform
{
public:
    SdlPlatformMacOS() : SdlPlatform(Backend::MacOS) {}

    ~SdlPlatformMacOS() override
    {
        if (m_gamma_changed)
            CGDisplayRestoreColorSyncSettings();
    }

    // Same mechanism as SDL2's Cocoa_SetWindowGammaRamp: the transfer table of
    // the display under the window centre (global top-left coordinates, as SDL).
    bool SetGammaRamp(IWindow& window, const std::uint16_t* red, const std::uint16_t* green, const std::uint16_t* blue,
                      int size) override
    {
        if (size <= 0 || !red || !green || !blue)
            return SDL_SetError("invalid gamma ramp");

        int x = 0, y = 0, w = 0, h = 0;
        window.GetPosition(x, y);
        window.GetSize(w, h);
        CGDirectDisplayID display = 0;
        uint32_t found = 0;
        if (CGGetDisplaysWithPoint(CGPointMake(x + w / 2.0, y + h / 2.0), 1, &display, &found) != kCGErrorSuccess ||
            found == 0)
            display = CGMainDisplayID();

        std::vector<CGGammaValue> r(size), g(size), b(size);
        for (int i = 0; i < size; ++i)
        {
            r[i] = red[i] / 65535.0f;
            g[i] = green[i] / 65535.0f;
            b[i] = blue[i] / 65535.0f;
        }
        if (CGSetDisplayTransferByTable(display, static_cast<uint32_t>(size), r.data(), g.data(), b.data()) !=
            kCGErrorSuccess)
            return SDL_SetError("CGSetDisplayTransferByTable failed");
        m_gamma_changed = true;
        return true;
    }

protected:
    void ApplyPlatformHints(const PlatformDesc& desc) override
    {
        SdlPlatform::ApplyPlatformHints(desc);
        // Fullscreen goes to its own Space (SDL3 default, pinned explicitly).
        SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "1");
    }

private:
    bool m_gamma_changed{};
};
} // namespace

std::unique_ptr<IPlatform> CreateNativePlatform()
{
    return std::make_unique<SdlPlatformMacOS>();
}
} // namespace xray::platform
