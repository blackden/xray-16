#include "stdafx.h"

#include "AudioInternal.hpp"

#include <atomic>

u32 snd_device_id = u32(-1);

ISoundScene* DefaultSoundScene{};

namespace xray::audio
{
namespace
{
// Written by EnumerateDevices() (may be a worker task) and Shutdown(); read by every ref_sound.
std::atomic<ISoundManager*> g_default_sound_manager{nullptr};
} // namespace

ISoundManager* GetDefaultSoundManager() noexcept
{
    return g_default_sound_manager.load(std::memory_order_acquire);
}

void SetDefaultSoundManager(ISoundManager* manager) noexcept
{
    g_default_sound_manager.store(manager, std::memory_order_release);
}
} // namespace xray::audio
