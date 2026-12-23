#include "stdafx.h"

#include "audio/IAudio.hpp"

#include "NullAudio.hpp"
#include "OpenALAudio.hpp"

#include <cstring>

namespace xray::audio
{
namespace
{
// `-platform <name>` value equals `name` (whole word).
bool PlatformArgIs(const char* commandLine, const char* name) noexcept
{
    constexpr const char key[] = "-platform ";
    const char* arg = std::strstr(commandLine, key);
    if (!arg)
        return false;
    arg += sizeof(key) - 1;
    while (*arg == ' ')
        ++arg;
    const size_t len = std::strlen(name);
    return std::strncmp(arg, name, len) == 0 && (arg[len] == '\0' || arg[len] == ' ');
}
} // namespace

AudioBackend SelectAudioBackend(const char* commandLine) noexcept
{
    if (!commandLine)
        return AudioBackend::OpenAL;
    if (std::strstr(commandLine, "-nosound") || std::strstr(commandLine, "-headless") ||
        PlatformArgIs(commandLine, "null"))
        return AudioBackend::Null;
    return AudioBackend::OpenAL;
}

std::unique_ptr<IAudio> CreateAudio(AudioBackend backend)
{
    if (backend == AudioBackend::Null)
        return std::make_unique<NullAudio>();
    return std::make_unique<OpenALAudio>();
}

std::string DescribeDegradation(AudioBackend backend, const AudioCapabilities& caps)
{
    if (backend == AudioBackend::Null)
        return "# AUDIO: null backend (-nosound / -headless / -platform null): sound output disabled";
    if (!caps.present)
        return "# AUDIO: no OpenAL output device could be opened: sound output disabled";

    std::string device = caps.device_name.empty() ? "unknown device" : caps.device_name;
    if (!caps.efx_active && !caps.hrtf_active)
        return "# AUDIO: " + device + ": EFX reverb and HRTF are inactive (flat stereo, no environment reverb)";
    if (!caps.efx_active)
        return "# AUDIO: " + device + ": EFX reverb is inactive (no environment reverb; check snd_efx)";
    if (!caps.hrtf_active)
        return "# AUDIO: " + device + ": HRTF is inactive (status " + std::to_string(caps.hrtf_status) +
               "); 3D positioning falls back to panning";
    return {};
}
} // namespace xray::audio
