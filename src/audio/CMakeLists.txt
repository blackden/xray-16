# L2 `audio` (M3.2 #34): `IAudio` service with two backends — `OpenAL` (OpenAL Soft: EFX reverb,
# HRTF) and `Null` (headless, zero OpenAL calls). Depends only on L0 + OpenAL/Ogg/Vorbis.
# Target name `xrSound` is kept for the unmigrated L2–L4 consumers; `xrAudio` is an alias.
add_library(xrSound STATIC)
add_library(xrAudio ALIAS xrSound)

target_sources(xrSound PRIVATE
    # Public: service interface + transitional legacy headers (`xrSound/Sound.h` for L3/L4)
    include/audio/AudioTypes.hpp
    include/audio/IAudio.hpp
    include/audio/SoundParams.hpp
    include/xrSound/Sound.h
    include/xrSound/SoundRender.h

    # Service front end and backends
    src/Audio.cpp
    src/NullAudio.cpp
    src/NullAudio.hpp
    src/OpenALAudio.cpp
    src/OpenALAudio.hpp
    src/Sound.cpp
    src/SoundParams.cpp

    # OpenAL backend: core, device enumeration, effects
    src/OpenALDeviceList.cpp
    src/OpenALDeviceList.h
    src/SoundRender_Core.cpp
    src/SoundRender_Core.h
    src/SoundRender_Core_Processor.cpp
    src/SoundRender_Core_SourceManager.cpp
    src/SoundRender_Core_StartStop.cpp
    src/SoundRender_CoreA.cpp
    src/SoundRender_CoreA.h
    src/SoundRender_Effects.h
    src/SoundRender_EffectsA_EFX.cpp
    src/SoundRender_EffectsA_EFX.h

    # Emitters, scenes, environment, sources, targets
    src/SoundRender_Emitter.cpp
    src/SoundRender_Emitter.h
    src/SoundRender_Emitter_FSM.cpp
    src/SoundRender_Emitter_StartStop.cpp
    src/SoundRender_Environment.cpp
    src/SoundRender_Environment.h
    src/SoundRender_Scene.cpp
    src/SoundRender_Scene.h
    src/SoundRender_Source.cpp
    src/SoundRender_Source.h
    src/SoundRender_Target.cpp
    src/SoundRender_Target.h
    src/SoundRender_TargetA.cpp
    src/SoundRender_TargetA.h

    src/stdafx.cpp
    src/stdafx.h
)

target_include_directories(xrSound
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrSound
    PUBLIC
    xrCore
    xrVfs
    xrMiscMath

    PRIVATE
    xrCDB
    xrMaterialSystem
    OpenAL::OpenAL
    Ogg::Ogg
    Vorbis::Vorbis
    Vorbis::VorbisFile
)

target_compile_features(xrSound PUBLIC cxx_std_20)

target_compile_options(xrSound PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrSound PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrSound
    PRIVATE
    src/stdafx.h
)
