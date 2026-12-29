# L2 `audio` (M3.2 #34): `AudioBackend::Null` lifecycle, `ref_sound` without an OpenAL device and
# the late-release rule (a `ref_sound` released after `IAudio::Shutdown()` must not crash).
# No device needed: the null backend makes zero OpenAL calls.
xr_add_l0_test(audio_null         SOURCES audio_null_test.cpp         LIBS xrSound LABELS audio LAYER l2)
xr_add_l0_test(audio_mixer        SOURCES audio_mixer_test.cpp        LIBS xrSound LABELS audio LAYER l2)
xr_add_l0_test(audio_sound_params SOURCES audio_sound_params_test.cpp LIBS xrSound Vorbis::Vorbis LABELS audio LAYER l2)
xr_add_l0_test(audio_pcm_cache    SOURCES audio_pcm_cache_test.cpp    LIBS xrSound Vorbis::Vorbis Vorbis::VorbisEnc Ogg::Ogg LABELS audio LAYER l2)
