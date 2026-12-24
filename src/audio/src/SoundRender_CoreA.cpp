#include "stdafx.h"
#pragma hdrstop

#include "SoundRender_CoreA.h"
#include "SoundRender_TargetA.h"
#include "OpenALDeviceList.h"
#include "SoundRender_EffectsA_EFX.h"

#include "audio/AudioTypes.hpp"

namespace
{
#ifdef ALC_SOFT_HRTF
ALCint alc_hrtf_value()
{
    switch (xray::audio::ResolveHrtfRequest(xray::audio::NormalizeHrtfMode(psSoundHrtfMode)))
    {
    case xray::audio::HrtfRequest::Enable:
        return ALC_TRUE;
    case xray::audio::HrtfRequest::Disable:
        return ALC_FALSE;
    case xray::audio::HrtfRequest::DontCare:
    default:
        return ALC_DONT_CARE_SOFT;
    }
}

pcstr hrtf_status_name(ALCint status)
{
    switch (status)
    {
    case ALC_HRTF_DISABLED_SOFT:
        return "disabled";
    case ALC_HRTF_ENABLED_SOFT:
        return "enabled";
    case ALC_HRTF_DENIED_SOFT:
        return "denied";
    case ALC_HRTF_REQUIRED_SOFT:
        return "required";
    case ALC_HRTF_HEADPHONES_DETECTED_SOFT:
        return "headphones detected";
    case ALC_HRTF_UNSUPPORTED_FORMAT_SOFT:
        return "unsupported format";
    default:
        return "unknown";
    }
}
#endif
} // namespace

CSoundRender_CoreA::CSoundRender_CoreA(xray::audio::OpenALAudio& p) : CSoundRender_Core(p)
{
    pDevice = nullptr;
    pDeviceList = nullptr;
    pContext = nullptr;
}

void CSoundRender_CoreA::_restart()
{
    inherited::_restart();
#ifdef ALC_SOFT_HRTF
    if (pDevice && alcIsExtensionPresent(pDevice, "ALC_SOFT_HRTF") == ALC_TRUE)
    {
        const auto resetDevice =
            reinterpret_cast<LPALCRESETDEVICESOFT>(alcGetProcAddress(pDevice, "alcResetDeviceSOFT"));
        if (resetDevice)
        {
            const ALCint attrs[] = {ALC_HRTF_SOFT, alc_hrtf_value(), 0};
            if (resetDevice(pDevice, attrs) != ALC_TRUE)
                Log("~ SOUND: OpenAL: alcResetDeviceSOFT failed");
            query_hrtf(true);
        }
    }
#endif
}

void CSoundRender_CoreA::_initialize_devices_list()
{
    pDeviceList = xr_new<ALDeviceList>();

    if (0 == pDeviceList->GetNumDevices())
    {
        Log("! SOUND: OpenAL: No sound devices found.");
        bPresent = false;
        xr_delete(pDeviceList);
        return;
    }
    bPresent = true;
}

ALCcontext* CSoundRender_CoreA::create_context(bool hrtfExtension)
{
#ifdef ALC_SOFT_HRTF
    if (hrtfExtension)
    {
        const ALCint attrs[] = {ALC_HRTF_SOFT, alc_hrtf_value(), 0};
        if (ALCcontext* context = alcCreateContext(pDevice, attrs))
            return context;
        Log("~ SOUND: OpenAL: context with ALC_HRTF_SOFT failed, falling back to the default context");
    }
#else
    (void)hrtfExtension;
#endif
    return alcCreateContext(pDevice, nullptr);
}

void CSoundRender_CoreA::query_hrtf(bool hrtfExtension)
{
    m_hrtf_active = false;
    m_hrtf_status = xray::audio::hrtf_status_unknown;
#ifdef ALC_SOFT_HRTF
    if (hrtfExtension)
    {
        ALCint enabled = ALC_FALSE;
        ALCint status = ALC_HRTF_DISABLED_SOFT;
        alcGetIntegerv(pDevice, ALC_HRTF_SOFT, 1, &enabled);
        alcGetIntegerv(pDevice, ALC_HRTF_STATUS_SOFT, 1, &status);
        m_hrtf_active = enabled == ALC_TRUE;
        m_hrtf_status = status;
        Msg("%s SOUND: OpenAL: HRTF %s (ALC_HRTF_STATUS_SOFT: %s)", m_hrtf_active ? "*" : "~",
            m_hrtf_active ? "active" : "inactive", hrtf_status_name(status));
        return;
    }
#endif
    (void)hrtfExtension;
    Log("~ SOUND: OpenAL: ALC_SOFT_HRTF is not supported by the device");
}

void CSoundRender_CoreA::_initialize()
{
    ZoneScoped;

    if (!pDeviceList)
    {
        VERIFY2(pDeviceList,
                "Probably incorrect initialization order. Make sure to call _initialize_devices_list() first.");
        bPresent = false;
        return;
    }

    pDeviceList->SelectBestDevice();
    R_ASSERT(snd_device_id >= 0 && snd_device_id < pDeviceList->GetNumDevices());
    const ALDeviceDesc& deviceDesc = pDeviceList->GetDeviceDesc(snd_device_id);

    // OpenAL device
    pDevice = alcOpenDevice(deviceDesc.name);
    if (!pDevice)
    {
        Log("! SOUND: OpenAL: Failed to create device.");
        bPresent = false;
        return;
    }

    // Get the device specifier.
    // const ALCchar* deviceSpecifier = alcGetString(pDevice, ALC_DEVICE_SPECIFIER);

    m_device_name = deviceDesc.name;
    const bool hrtfExtension = alcIsExtensionPresent(pDevice, "ALC_SOFT_HRTF") == ALC_TRUE;

    // Create context (HRTF requested when the device supports it)
    pContext = create_context(hrtfExtension);
    if (!pContext)
    {
        Log("! SOUND: OpenAL: Failed to create context.");
        bPresent = false;
        alcCloseDevice(pDevice);
        pDevice = nullptr;
        return;
    }

    // clear errors
    alGetError();
    alcGetError(pDevice);

    // Set active context
    AC_CHK(alcMakeContextCurrent(pContext));

    query_hrtf(hrtfExtension);

    // initialize listener
    A_CHK(alListener3f(AL_POSITION, 0.f, 0.f, 0.f));
    A_CHK(alListener3f(AL_VELOCITY, 0.f, 0.f, 0.f));
    Fvector orient[2] = {{0.f, 0.f, 1.f}, {0.f, 1.f, 0.f}};
    A_CHK(alListenerfv(AL_ORIENTATION, (const ALfloat*)&orient[0].x));
    A_CHK(alListenerf(AL_GAIN, 1.f));

    supports_float_pcm = alIsExtensionPresent("AL_EXT_FLOAT32")     // first is OpenAL Soft,
                         || alIsExtensionPresent("AL_EXT_float32"); // second is macOS

    supports_float_pcm &= psSoundFlags.test(ss_UseFloat32);

#if defined(XR_HAS_EFX)
    // EFX reverb (OpenAL Soft); targets created below route their send 0 into it.
    if (deviceDesc.props.efx && !m_effects)
    {
        m_effects = xr_new<CSoundRender_EffectsA_EFX>();
        if (!m_effects->initialized())
        {
            Log("! SOUND: OpenAL: Failed to initialize EFX.");
            xr_delete(m_effects);
        }
    }
#endif
    if (!m_effects)
        Log("~ SOUND: OpenAL: EFX reverb is not available on this device");
    inherited::_initialize();

    // Pre-create targets
    CSoundRender_Target* T = nullptr;
    for (u32 tit = 0; tit < u32(psSoundTargets); tit++)
    {
        T = xr_new<CSoundRender_TargetA>();
        if (T->_initialize())
        {
            s_targets.emplace_back(T);
        }
        else
        {
            Log("! SOUND: OpenAL: Max targets - ", tit);
            T->_destroy();
            xr_delete(T);
            break;
        }
    }
}

void CSoundRender_CoreA::set_master_volume(float f)
{
    if (bPresent)
        A_CHK(alListenerf(AL_GAIN, f));
}

void CSoundRender_CoreA::_clear()
{
    inherited::_clear();
    // remove targets (their sources still reference the effect slot)
    for (auto& T : s_targets)
    {
        T->_destroy();
        xr_delete(T);
    }
    s_targets.clear();
    xr_delete(m_effects);
    m_effects_attached = false;
    if (pContext)
    {
        // Reset the current context to NULL and release it.
        alcMakeContextCurrent(nullptr);
        alcDestroyContext(pContext);
        pContext = nullptr;
    }
    if (pDevice)
    {
        alcCloseDevice(pDevice);
        pDevice = nullptr;
    }
    xr_delete(pDeviceList);
    m_hrtf_active = false;
}

void CSoundRender_CoreA::update_listener(const Fvector& P, const Fvector& D, const Fvector& N, const Fvector& R,
                                         float dt)
{
    inherited::update_listener(P, D, N, R, dt);

    const auto listener = Listener.ToRHS();

    A_CHK(alListener3f(AL_POSITION, listener.position.x, listener.position.y, listener.position.z));
    A_CHK(alListener3f(AL_VELOCITY, 0.f, 0.f, 0.f));
    A_CHK(alListenerfv(AL_ORIENTATION, &listener.orientation[0].x));
}
