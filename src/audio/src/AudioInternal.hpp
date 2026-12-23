#pragma once

// L2 `audio` private: process-default sound manager registration (see IAudio.hpp lifecycle).

class ISoundManager;

namespace xray::audio
{
// Called by the backends only: EnumerateDevices() registers, Shutdown() clears (first).
void SetDefaultSoundManager(ISoundManager* manager) noexcept;
} // namespace xray::audio
