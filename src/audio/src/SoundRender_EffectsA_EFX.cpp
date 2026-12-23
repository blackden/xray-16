#include "stdafx.h"

#include "SoundRender_EffectsA_EFX.h"

#ifdef XR_HAS_EFX
#include "SoundRender_CoreA.h"
#include "SoundRender_Environment.h"
#if __has_include(<efx-presets.h>)
#include <efx-presets.h>
#define XR_HAS_EFX_PRESETS
#endif

#include <cmath>

#define LOAD_PROC(x, type)                                                                                             \
    do                                                                                                                 \
    {                                                                                                                  \
        ((x) = (type)alGetProcAddress(#x));                                                                            \
        if (!(x))                                                                                                      \
            return false;                                                                                              \
    } while (false)

bool CSoundRender_EffectsA_EFX::load_procs()
{
    LOAD_PROC(alGenEffects, LPALGENEFFECTS);
    LOAD_PROC(alDeleteEffects, LPALDELETEEFFECTS);
    LOAD_PROC(alIsEffect, LPALISEFFECT);
    LOAD_PROC(alEffecti, LPALEFFECTI);
    LOAD_PROC(alEffectf, LPALEFFECTF);
    LOAD_PROC(alGenAuxiliaryEffectSlots, LPALGENAUXILIARYEFFECTSLOTS);
    LOAD_PROC(alDeleteAuxiliaryEffectSlots, LPALDELETEAUXILIARYEFFECTSLOTS);
    LOAD_PROC(alAuxiliaryEffectSloti, LPALAUXILIARYEFFECTSLOTI);
    LOAD_PROC(alIsAuxiliaryEffectSlot, LPALISAUXILIARYEFFECTSLOT);
    return true;
}

#undef LOAD_PROC

CSoundRender_EffectsA_EFX::CSoundRender_EffectsA_EFX()
{
    if (!load_procs())
    {
        Log("! SOUND: OpenAL: EFX entry points are missing");
        return;
    }

    alGetError();
    alGenEffects(1, &effect);

    // AL_EFFECT_EAXREVERB is the richer reverb model (more parameters than AL_EFFECT_REVERB) and
    // is what makes vanilla CoP environments sound recognizably reverberant. Parameters that the
    // engine env-data doesn't carry (DECAY_LFRATIO, ECHO_*, MODULATION_*, *REFERENCE,
    // DECAY_HFLIMIT) are seeded here with their AL_EAXREVERB_DEFAULT_* values and never touched
    // again; set_listener() drives only the params backed by env data.
    alEffecti(effect, AL_EFFECT_TYPE, AL_EFFECT_EAXREVERB);
    alEffectf(effect, AL_EAXREVERB_DENSITY, AL_EAXREVERB_DEFAULT_DENSITY);
    alEffectf(effect, AL_EAXREVERB_DIFFUSION, AL_EAXREVERB_DEFAULT_DIFFUSION);
    alEffectf(effect, AL_EAXREVERB_GAIN, AL_EAXREVERB_DEFAULT_GAIN);
    alEffectf(effect, AL_EAXREVERB_GAINHF, AL_EAXREVERB_DEFAULT_GAINHF);
    alEffectf(effect, AL_EAXREVERB_GAINLF, AL_EAXREVERB_DEFAULT_GAINLF);
    alEffectf(effect, AL_EAXREVERB_DECAY_TIME, AL_EAXREVERB_DEFAULT_DECAY_TIME);
    alEffectf(effect, AL_EAXREVERB_DECAY_HFRATIO, AL_EAXREVERB_DEFAULT_DECAY_HFRATIO);
    alEffectf(effect, AL_EAXREVERB_DECAY_LFRATIO, AL_EAXREVERB_DEFAULT_DECAY_LFRATIO);
    alEffectf(effect, AL_EAXREVERB_REFLECTIONS_GAIN, AL_EAXREVERB_DEFAULT_REFLECTIONS_GAIN);
    alEffectf(effect, AL_EAXREVERB_REFLECTIONS_DELAY, AL_EAXREVERB_DEFAULT_REFLECTIONS_DELAY);
    alEffectf(effect, AL_EAXREVERB_LATE_REVERB_GAIN, AL_EAXREVERB_DEFAULT_LATE_REVERB_GAIN);
    alEffectf(effect, AL_EAXREVERB_LATE_REVERB_DELAY, AL_EAXREVERB_DEFAULT_LATE_REVERB_DELAY);
    alEffectf(effect, AL_EAXREVERB_ECHO_TIME, AL_EAXREVERB_DEFAULT_ECHO_TIME);
    alEffectf(effect, AL_EAXREVERB_ECHO_DEPTH, AL_EAXREVERB_DEFAULT_ECHO_DEPTH);
    alEffectf(effect, AL_EAXREVERB_MODULATION_TIME, AL_EAXREVERB_DEFAULT_MODULATION_TIME);
    alEffectf(effect, AL_EAXREVERB_MODULATION_DEPTH, AL_EAXREVERB_DEFAULT_MODULATION_DEPTH);
    alEffectf(effect, AL_EAXREVERB_AIR_ABSORPTION_GAINHF, AL_EAXREVERB_DEFAULT_AIR_ABSORPTION_GAINHF);
    alEffectf(effect, AL_EAXREVERB_HFREFERENCE, AL_EAXREVERB_DEFAULT_HFREFERENCE);
    alEffectf(effect, AL_EAXREVERB_LFREFERENCE, AL_EAXREVERB_DEFAULT_LFREFERENCE);
    alEffectf(effect, AL_EAXREVERB_ROOM_ROLLOFF_FACTOR, AL_EAXREVERB_DEFAULT_ROOM_ROLLOFF_FACTOR);
    alEffecti(effect, AL_EAXREVERB_DECAY_HFLIMIT, AL_EAXREVERB_DEFAULT_DECAY_HFLIMIT);

    if (const ALenum err = alGetError(); err != AL_NO_ERROR)
    {
        Log("! SOUND: OpenAL: Failed to init EFX:", alGetString(err));
        if (alIsEffect(effect))
            alDeleteEffects(1, &effect);
        effect = 0;
        return;
    }

    alGenAuxiliaryEffectSlots(1, &slot);
    if (const ALenum err = alGetError(); err != AL_NO_ERROR)
    {
        Log("! SOUND: OpenAL: failed to generate auxiliary slot:", alGetString(err));
        alDeleteEffects(1, &effect);
        effect = 0;
        slot = 0;
        return;
    }

    // AUXILIARY_SEND_AUTO=AL_FALSE: the engine drives reverb gain explicitly per environment zone
    // via set_listener(); openal-soft's auto-attenuation would double-dip on top of it.
    alAuxiliaryEffectSloti(slot, AL_EFFECTSLOT_AUXILIARY_SEND_AUTO, AL_FALSE);

    m_is_supported = true;
    Log("* SOUND: EFX extension:", m_is_supported ? "present" : "absent");
}

CSoundRender_EffectsA_EFX::~CSoundRender_EffectsA_EFX()
{
    if (!m_is_supported)
        return;
    if (alIsAuxiliaryEffectSlot(slot))
    {
        alAuxiliaryEffectSloti(slot, AL_EFFECTSLOT_EFFECT, AL_EFFECT_NULL);
        alDeleteAuxiliaryEffectSlots(1, &slot);
    }
    if (alIsEffect(effect))
        alDeleteEffects(1, &effect);
}

bool CSoundRender_EffectsA_EFX::initialized()
{
    return m_is_supported;
}

void CSoundRender_EffectsA_EFX::set_param(ALenum param, float value, float min, float max) const
{
    // AL rejects out-of-range values with AL_INVALID_VALUE (and A_CHK asserts in debug), while
    // the level env data is authored in EAX 2.0 ranges that can overshoot the EFX limits.
    A_CHK(alEffectf(effect, param, std::clamp(value, min, max)));
}

void CSoundRender_EffectsA_EFX::set_listener(const CSoundRender_Environment& env)
{
    if (!m_is_supported)
        return;

#define XR_EFX_SET(name, value)                                                                                        \
    set_param(AL_EAXREVERB_##name, (value), AL_EAXREVERB_MIN_##name, AL_EAXREVERB_MAX_##name)

#ifdef XR_HAS_EFX_PRESETS
    // Debug preset selector (`snd_efx_preset N`). 0 (default) = drive AL_EAXREVERB_* from level
    // env data (vanilla CoP behaviour). 1..5 = ignore env data, apply a fixed preset.
    static const EFXEAXREVERBPROPERTIES presets[] = {
        EFX_REVERB_PRESET_BATHROOM,      // 1 — tile slap
        EFX_REVERB_PRESET_AUDITORIUM,    // 2 — large hall
        EFX_REVERB_PRESET_HANGAR,        // 3 — metal hangar
        EFX_REVERB_PRESET_STONECORRIDOR, // 4 — stone corridor
        EFX_REVERB_PRESET_CAVE,          // 5 — cavern
    };
    constexpr int presets_count = static_cast<int>(std::size(presets));

    if (psSoundEFXPreset >= 1 && psSoundEFXPreset <= presets_count)
    {
        const EFXEAXREVERBPROPERTIES& p = presets[psSoundEFXPreset - 1];
        XR_EFX_SET(DENSITY, p.flDensity);
        XR_EFX_SET(DIFFUSION, p.flDiffusion);
        XR_EFX_SET(GAIN, p.flGain);
        XR_EFX_SET(GAINHF, p.flGainHF);
        XR_EFX_SET(GAINLF, p.flGainLF);
        XR_EFX_SET(DECAY_TIME, p.flDecayTime);
        XR_EFX_SET(DECAY_HFRATIO, p.flDecayHFRatio);
        XR_EFX_SET(DECAY_LFRATIO, p.flDecayLFRatio);
        XR_EFX_SET(REFLECTIONS_GAIN, p.flReflectionsGain);
        XR_EFX_SET(REFLECTIONS_DELAY, p.flReflectionsDelay);
        XR_EFX_SET(LATE_REVERB_GAIN, p.flLateReverbGain);
        XR_EFX_SET(LATE_REVERB_DELAY, p.flLateReverbDelay);
        XR_EFX_SET(AIR_ABSORPTION_GAINHF, p.flAirAbsorptionGainHF);
        XR_EFX_SET(ROOM_ROLLOFF_FACTOR, p.flRoomRolloffFactor);
        return;
    }
#endif

    // X-Ray env data stores levels in millibels (EAX 2.0 convention); AL_EAXREVERB_* expects
    // linear gain. mB → gain via 10^(mB/2000).
    const auto mB_to_gain = [](float mb) -> float { return std::pow(10.0f, mb / 2000.0f); };

    // http://openal.org/pipermail/openal/2014-March/000083.html
    XR_EFX_SET(DENSITY, std::pow(env.EnvironmentSize, 3.0f) / 16.0f);
    XR_EFX_SET(DIFFUSION, env.EnvironmentDiffusion);
    XR_EFX_SET(GAIN, mB_to_gain(env.Room));
    XR_EFX_SET(GAINHF, mB_to_gain(env.RoomHF));
    XR_EFX_SET(DECAY_TIME, env.DecayTime);
    XR_EFX_SET(DECAY_HFRATIO, env.DecayHFRatio);
    XR_EFX_SET(REFLECTIONS_GAIN, mB_to_gain(env.Reflections));
    XR_EFX_SET(REFLECTIONS_DELAY, env.ReflectionsDelay);
    XR_EFX_SET(LATE_REVERB_DELAY, env.ReverbDelay);
    XR_EFX_SET(LATE_REVERB_GAIN, mB_to_gain(env.Reverb));
    XR_EFX_SET(AIR_ABSORPTION_GAINHF, mB_to_gain(env.AirAbsorptionHF));
    XR_EFX_SET(ROOM_ROLLOFF_FACTOR, env.RoomRolloffFactor);

#undef XR_EFX_SET
}

void CSoundRender_EffectsA_EFX::detach()
{
    // Without this, toggling snd_efx off leaves the last-committed effect playing because
    // set_listener + commit just stop refreshing — the slot keeps applying the stale effect.
    if (m_is_supported && alIsAuxiliaryEffectSlot(slot))
        A_CHK(alAuxiliaryEffectSloti(slot, AL_EFFECTSLOT_EFFECT, AL_EFFECT_NULL));
}

void CSoundRender_EffectsA_EFX::attach_source(u32 source)
{
    // Send 0 of the voice feeds the reverb slot, unfiltered; the dry path is untouched.
    if (m_is_supported)
        A_CHK(alSource3i(source, AL_AUXILIARY_SEND_FILTER, static_cast<ALint>(slot), 0, AL_FILTER_NULL));
}

void CSoundRender_EffectsA_EFX::get_listener(CSoundRender_Environment& /*env*/)
{
    VERIFY(!"Not implemented.");
}

void CSoundRender_EffectsA_EFX::commit()
{
    // Tell the effect slot to use the loaded effect object. This copies the effect properties —
    // modifying `effect` afterward does not affect the slot until the next commit.
    if (m_is_supported)
        A_CHK(alAuxiliaryEffectSloti(slot, AL_EFFECTSLOT_EFFECT, static_cast<ALint>(effect)));
}
#endif // XR_HAS_EFX
