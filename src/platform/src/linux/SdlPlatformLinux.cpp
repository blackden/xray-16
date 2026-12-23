// `linux` backend: SDL3 on X11 / Wayland.

#include "sdl/SdlPlatform.hpp"

#include <SDL3/SDL.h>

#include <memory>

namespace xray::platform
{
namespace
{
class SdlPlatformLinux final : public sdl::SdlPlatform
{
public:
    SdlPlatformLinux() : SdlPlatform(Backend::Linux) {}

protected:
    void ApplyPlatformHints(const PlatformDesc& desc) override
    {
        SdlPlatform::ApplyPlatformHints(desc);
        // Desktop entry / Wayland app id, so the compositor groups windows and icons.
        SDL_SetHint(SDL_HINT_APP_ID, "openxray");
    }
};
} // namespace

std::unique_ptr<IPlatform> CreateNativePlatform()
{
    return std::make_unique<SdlPlatformLinux>();
}
} // namespace xray::platform
