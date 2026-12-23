#pragma once

// OpenAL Soft EFX reverb (AL_EFFECT_EAXREVERB on one auxiliary effect slot). Replaces the
// Creative EAX path (deleted in M3.2 #34). Ported from `ragnar/xray-16-legacy-gl`.

#include "SoundRender_Effects.h"

#if __has_include(<efx.h>)
#include <al.h>
#include <alc.h>
#include <efx.h>

#define XR_HAS_EFX

class CSoundRender_EffectsA_EFX final : public CSoundRender_Effects
{
    // Extension entry points, resolved with alGetProcAddress (AL_ALEXT_PROTOTYPES is off).
    LPALGENEFFECTS alGenEffects{};
    LPALDELETEEFFECTS alDeleteEffects{};
    LPALISEFFECT alIsEffect{};
    LPALEFFECTI alEffecti{};
    LPALEFFECTF alEffectf{};
    LPALGENAUXILIARYEFFECTSLOTS alGenAuxiliaryEffectSlots{};
    LPALDELETEAUXILIARYEFFECTSLOTS alDeleteAuxiliaryEffectSlots{};
    LPALAUXILIARYEFFECTSLOTI alAuxiliaryEffectSloti{};
    LPALISAUXILIARYEFFECTSLOT alIsAuxiliaryEffectSlot{};

    ALuint effect{};
    ALuint slot{};
    bool m_is_supported{};

    bool load_procs();
    void set_param(ALenum param, float value, float min, float max) const;

public:
    CSoundRender_EffectsA_EFX();
    ~CSoundRender_EffectsA_EFX() override;

    CSoundRender_EffectsA_EFX(const CSoundRender_EffectsA_EFX&) = delete;
    CSoundRender_EffectsA_EFX& operator=(const CSoundRender_EffectsA_EFX&) = delete;

    bool initialized() override;

    void set_listener(const CSoundRender_Environment& env) override;
    void get_listener(CSoundRender_Environment& env) override;

    void commit() override;
    void detach() override;
    void attach_source(u32 source) override;
};
#endif // __has_include(<efx.h>)
