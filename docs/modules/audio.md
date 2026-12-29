# Module: audio (Layer L2)

## Purpose
Sound output of the engine: device enumeration, the OpenAL Soft mixer with EFX
reverb and HRTF, sound sources/emitters/scenes and the `ref_sound` handle used by
L3/L4 — behind one service interface, `xray::audio::IAudio`. CMake `STATIC`
target `xrSound` (alias `xrAudio`; old name kept for unmigrated L2–L4 consumers),
sources in `src/audio/` (moved from `src/xrSound/`, M3.2 #34).

## Allowed Dependencies
- Lower layers: L0 `core` (`PUBLIC xrCore`), `vfs` (`PUBLIC xrVfs`), `math`
  (`PUBLIC xrMiscMath`), `cdb` (`PRIVATE`: occlusion geometry, `Intersect.hpp`),
  `materials` (`PRIVATE` link; no direct include in `src/audio` today).
- External libraries (`PRIVATE`): `OpenAL::OpenAL` (OpenAL Soft), `Ogg::Ogg`,
  `Vorbis::Vorbis`, `Vorbis::VorbisFile`.
- Forbidden: L1 `platform`, L2 peers (`render`, `physics`, `scripting`,
  `ui_core`), L3 `xrEngine`, L4 `xrGame`/`xrServerEntities` (the former
  `ai_sounds.h` include is gone; `AUDIO_GAME_TYPE_WORLD_AMBIENT` mirrors the one
  value it was used for), `xrAPI`/`GEnv`, `${XRAY_SOURCE_DIR}/src` root includes.
  Removed in #34: EAX (`SoundRender_EffectsA_EAX*`, `guids.cpp`), CD audio
  (`xr_cda*`), `MusicStream*`, `xr_streamsnd*`.

## Backends
| name     | files                         | device | notes |
|----------|-------------------------------|--------|-------|
| `OpenAL` | `src/OpenALAudio.*`, `SoundRender_*` | OpenAL Soft | EFX `AL_EFFECT_EAXREVERB` on one aux slot; HRTF via `ALC_SOFT_HRTF` |
| `Null`   | `src/NullAudio.*`             | none   | zero OpenAL calls, zero device opens, zero file reads |

Selection (`SelectAudioBackend(cmdline)`): `-nosound`, `-headless` or
`-platform null` → `Null`, otherwise `OpenAL`. `CApplication` also forces `Null`
when the L1 platform backend is `null`.

`Null` hands out valid `ref_sound` objects (shared source cache, lower-case name
without extension, length 0) and one shared `ISoundScene`; `play*()` is
accepted but never attaches an emitter, so `ref_sound::_feedback()` stays
`nullptr` and every emitter call is a no-op.

## Public Contract (`include/`)
- `audio/AudioTypes.hpp` (no OpenAL, no engine types): `AudioBackend`
  (`OpenAL`, `Null`), `BackendName()`, `HrtfMode` (`Auto=0`, `On=1`, `Off=2`),
  `HrtfRequest` (`DontCare`, `Enable`, `Disable`), `ResolveHrtfRequest()`,
  `NormalizeHrtfMode()`, `HrtfModeName()`, `ComputeEmitterPriority()` (no 3D
  attenuation for `b2D` sources, `1.15x` hysteresis for playing voices),
  `AudioCapabilities` (`present`, `efx_active`, `hrtf_active`, `hrtf_status`,
  `device_name`; defaults describe "no audio": all `false`,
  `hrtf_status_unknown`, empty name), `AudioStats`, `AUDIO_GAME_TYPE_WORLD_AMBIENT`.
- `audio/IAudio.hpp`: `IAudio` — `GetBackend()`, `EnumerateDevices()`,
  `Initialize()`, `Shutdown()`, `GetSoundManager()`, `IsSoundEnabled()`,
  `GetCapabilities()`, `GetDevicesList()` (`snd_device` tokens, terminated by
  `{nullptr, -1}`), `DumpStatistics(IAudioStatsSink&)`, `RefreshEnvLibrary()`;
  `IAudioStatsSink` (L3 prints the stats; audio has no font);
  `SelectAudioBackend()`, `CreateAudio()`, `DescribeDegradation()` (the
  `# AUDIO:` banner: null backend, no device, EFX and/or HRTF inactive; empty
  when EFX + HRTF are both active, #169).
- `audio/SoundParams.hpp`: `SoundParamsRegistry` and `ResolveSoundSourceMetadata()`
  — 3-tier metadata resolver: (1) `configs/audio/sound_params.ltx` exact match
  overlaying longest-literal wildcard mask (`*`/`?`, slash-normalized,
  case-insensitive); (2) bounds-checked legacy binary `vorbis_comment`
  (`0x0001` 16 B, `0x0002` 20 B, `0x0003` 24 B); (3) safe defaults
  (`minDist=1`, `maxDist=300`, `maxAIDist=300`, `baseVolume=1`, `gameType=0`).
  Loaded once on init and reloaded on `refresh_sources()` / `_restart()`.
- `xrSound/Sound.h` (transitional, for L3/L4): `ref_sound`, `CSound`,
  `ISoundScene`, `ISoundManager`, `psSound*` console variables,
  `DefaultSoundScene`, `xray::audio::GetDefaultSoundManager()`. New code uses
  `audio/IAudio.hpp`.
- `xrSound/SoundRender.h`: forward declarations and stream constants; only
  `src/audio/src` includes it (candidate to move into `src/`).

## Engine wiring (M3.2 #34)
- `CEngine::Sound` is `CEngineSound` (`xrEngine/Engine.h`, replaces
  `CSoundManager`): owns `std::unique_ptr<IAudio>`; `Select(backend)` →
  `CreateDevicesList()` (TaskManager worker) → `Create()` (main thread, prints
  the `# AUDIO:` banner when degraded) → `Destroy()`. `IsSoundEnabled()` and
  `GetDevicesList()` keep the L4/console call sites unchanged.
- `EngineContext::audio` / `EngineContext::sound` are filled on the main thread
  after `Wait(createSoundDevicesList)`; `PublishSoundToLegacy()` mirrors `sound`
  into `GEnv.Sound`. `ClearSound()` clears both before `Destroy()`.
- `CStats::Show()` routes `snd_stats` through `FontAudioStatsSink`.
- Console: `snd_efx` (`ss_EFX`), `snd_efx_preset` 0..5 (new: 0 = level
  environment, 1..5 = fixed EFX reverb preset), `snd_hrtf` (`auto`/`on`/`off`,
  default `auto` → `ALC_DONT_CARE_SOFT`; runtime switch via `alcResetDeviceSOFT`),
  `snd_device`, `snd_restart`, `snd_targets` (default `64`), `snd_cache_size`,
  `snd_pcm_cache_mb` (default `48`, 0..64 MiB), `snd_volume_*`.
- `xrEngine` links `xrSound` `PUBLIC`: `Engine.h` includes `audio/IAudio.hpp`,
  so L4 targets see the audio headers through `xrEngine` until they link it.

## Invariants & Ownership
- One `IAudio` per process, owned by `CEngine::Sound`. Order:
  `CreateAudio` → `EnumerateDevices` → `Initialize` → … → `Shutdown` → destroy.
- `EnumerateDevices()` may run on a worker thread; all other calls are
  main-thread only. `EnumerateDevices()` and `Shutdown()` are idempotent.
- `EnumerateDevices()` registers the backend's `ISoundManager` as the process
  default (`std::atomic`, acquire/release); `Shutdown()` unregisters it first.
  `ref_sound::create()` fails cleanly (`false`, empty handle) while no manager is
  registered.
- Late release: `CSound::~CSound` calls `destroy()` only through the registered
  manager, so a `ref_sound` released after `Shutdown()` — or after the `IAudio`
  object is gone — is a no-op. A stale `ref_sound` must not touch `_handle()`:
  sources die in `Shutdown()`; `clone()` from it returns without reading
  `from->handle` while no manager is registered.
- `DefaultSoundScene` is set by L3 (`IGame_Persistent`, `IGame_Level`) and must
  be cleared before the scene is destroyed; `ref_sound::play*()` is a no-op
  while it is `nullptr`.
- `SoundRender` (`CSoundRender_Core*`) is private to the OpenAL backend, set in
  `EnumerateDevices()` and cleared in `Shutdown()`. `SoundPcmCache` caches
  decoded PCM (`<= 1.5 s`, `<= 4 MiB` per source) as `shared_ptr<const xr_vector<u8>>`
  under `std::mutex` and clears on `_clear()` / `refresh_sources()` / `Shutdown()`.
- Build hygiene: `cxx_std_20` (`PUBLIC`), `-Wall -Wextra -Werror` (`PRIVATE`).

## Verification
- Build: `xr-dev build linux-headless-debug --target xrSound --jobs 2 --errors-only`
- Graph: `xr-dev graph audio` → `target_layer: L2`, `forbidden_includes_total: 0`,
  `has_root_src_include: false`, `singleton_refs: (none)`.
- Unit tests: `ctest -L audio` (labels `l2;audio`, aggregate target `l2_tests`:
  `audio_null`, `audio_mixer`, `audio_sound_params`, `audio_pcm_cache`), run by
  `xr-dev test --headless` and `xr-dev test --asan`. `audio_sound_params`
  (`tests/audio/audio_sound_params_test.cpp`) covers clean `.ogg` defaults,
  text-only Vorbis tags under ASan, legacy v1–v3 and truncated binary comments,
  and `sound_params.ltx` wildcard/exact overlay resolution. `audio_null`
  (`tests/audio/audio_null_test.cpp`): `SelectAudioBackend` flag table,
  `AudioCapabilities` defaults (also on an un-enumerated `OpenAL` backend),
  `DescribeDegradation` cases, `Null` lifecycle (idempotent enumerate/shutdown,
  device token terminator, stats), scenes, `ref_sound`
  create/play/stop/attach_tail/clone/destroy, late `ref_sound` release after
  `Shutdown()` and after the `IAudio` object is destroyed, `clone()` with
  `sg_SourceType` after `Shutdown()` (no-op, empty handle), restart.
  Build one: `xr-dev build linux-headless-debug --target audio_null --jobs 2 --errors-only`.
- Live oracle: run with OpenAL Soft and check the log for `* AUDIO: backend
  openal`, `SOUND: OpenAL: HRTF active` and no `# AUDIO:` banner; `-nosound`
  prints `* AUDIO: backend null` and the null-backend banner.
