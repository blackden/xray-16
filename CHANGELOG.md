# Changelog

All notable changes to the Modular X-Ray Engine (`blackden/xray-16`) are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [1.2.1] - 2026-12-29

### Wave 4.5 (`v1.2.1` Patch, `#180`) — Warm RAM Quickload Retention, Runtime Micro-Stutter Elimination & `node-ctl` Fleet Jobserver
- **Warm Level Asset Retention & Adaptive RAM Budget (`perf(render,cdb,engine,game)`):** Retains GPU textures, static level geometry (`nVB`/`xVB`/`nIB`/`xIB`/`nDC`/`xDC`/`SWIs`), `.ogf` models, `Details`, `Lights`, `HOM`, and `CDB` `ObjectSpace`/`rmPortals` across same-level save reloads (`level_name == prev_level_name` with level identity + CRC check), reconstructing only dynamic `ALife` and `Lua` state from `.scop`, with guaranteed teardown on cross-level transitions (`Zaton -> Jupiter`) and shutdown plus adaptive memory ceilings (`Low8GiB` vs `Standard16GiBPlus` LRU). Measured on Zaton (`linux-release` `renderer_sdl_gpu` / `llvmpipe`): **cold load `5,497.9 ms` (`1,437` textures) -> warm quickload `1,758.8–1,805.8 ms` (`0` texture re-uploads, `cdb=0.0 ms`, `upload_cpu=0.0 ms`, `upload_gpu=0.0 ms`)**, `30/30` soak cycles `RM_Dump=0`.
- **Background Atomic Quicksave (`perf(game)`):** Captures a synchronous `CMemoryWriter` RAM snapshot on the main thread and offloads compression, `.dds` thumbnail encoding, and atomic `.tmp -> .scop` rename to `TaskScheduler` (`src/xrGame/alife_storage_manager.cpp`, `MainMenu.cpp`, `GamePersistent.cpp`), with deterministic flush barriers before quickload, level transitions, and shutdown.
- **PSO Warmup Manifest & `PreCache` Reduction (`perf(render,engine)`):** Persists `pso_manifest.bin` (`src/render/backend_sdl_gpu/SdlGpuPsoCache.cpp`, `SdlGpuHW.cpp`) to precompile `SDL_GPUGraphicsPipeline` states during level load and reduces legacy `PreCache(60)` to `1–2` frames (`src/engine/src/device.cpp`).
- **Frame Pacer, Background Sleep, Audio RAM PCM-Cache & Frame-Slack LuaJIT GC (`perf(engine,audio,game)`):** Switched frame limiting to nanosecond `SDL_DelayPrecise` with `5 Hz` minimized/occluded background sleep (`src/engine/src/device.cpp`), added a `32–64 MiB` `L2 audio` RAM PCM cache for short combat/UI sounds (`< 1.5 s`, `src/audio/src/SoundRender_{Core,Source,Emitter}.cpp`, `tests/audio/audio_pcm_cache_test.cpp`), and scaled incremental `LuaJIT GC` (`src/xrGame/Level.cpp`) to remaining frame slack before vsync.
- **Fleet Jobserver & Ephemeral `/dev/shm` `TMPDIR` (`feat(xr-dev)`, `#179`, `#180`):** Connected `xr-dev` (`--jobs auto` / default `MAKEFLAGS` POSIX FIFO + Docker bind-mount) to the `tools/node-ctl` fleet jobserver and added memory-guarded ephemeral `/dev/shm` `TMPDIR` provisioning with `trap` cleanup on `hal9000` (`tools-rs/crates/xr-dev/src/{hal,qa}.rs`).

## [1.2.0] - 2026-12-29

### Wave 4 (`v1.2.0` Final, `#177`) — Portable Linux/Steam Deck Vulkan Release, SPIR-V/`SDL_GPU` QA Gate & Dual-Platform Workflow
- **Portable Linux `x86_64` & Steam Deck Package (`feat(linux,build)`):** Added `scripts/linux/package_linux.sh` to build and bundle `OpenXRay-<ver>-Linux-x86_64.tar.gz` and split `OpenXRay-<ver>-Linux-x86_64-debug-symbols.tar.zst` targeting `GLIBC <= 2.31` / `GLIBCXX <= 3.4.28` (Ubuntu 22.04+ and SteamOS 3.x Sniper) with `$ORIGIN` `DT_RUNPATH` via `patchelf`, generated `openxray` launcher with automatic Steam / Steam Deck Call of Pripyat game-data discovery, `XRAY_SDL3_SHARED=ON` shared `SDL3` build option in `cmake/XRay.SDL3.cmake`, `CMAKE_DL_LIBS` linkage on `xrCore` (`src/core/CMakeLists.txt`), and 1-to-1 unit tests in `scripts/linux/test_package_linux.sh`.
- **`SdlGpuPsoCache` Eviction Fix & Regression Coverage (`fix(render)`):** Added `SdlGpuPsoCache::InvalidateShaderStage()` invoked from `SdlGpuHW::UnregisterShaderMeta()` (`src/render/backend_sdl_gpu/include/render/backend_sdl_gpu/SdlGpuPsoCache.hpp`, `SdlGpuPsoCache.cpp`, `SdlGpuHW.cpp`) to evict cached graphics pipelines referencing destroyed shader stages and prevent heap-use-after-free across level transitions, verified by `VerifyShaderMetaUnregisterEvictsPsoCache()` (`tests/render/sdl_gpu_offscreen_test.cpp`).
- **Vulkan SPIR-V/`SDL_GPU` QA Gate & Dual-Platform Release CI (`feat(xr-dev,ci)`):** Extended `xr-dev hal qa --renderer renderer_sdl_gpu` (`tools-rs/crates/xr-dev/src/{cli,qa}.rs`) to validate the Vulkan `SDL_GPU` pipeline (`shader_corpus_parity_test` across `290` SPIR-V shaders, Vulkan validation-layer `VUID` oracle, and `5/5` QA scenarios including `level_transitions` across Zaton `1,437`, Jupiter `878`, and Pripyat `620` textures with `0` `[sdl][gpu][tex]` errors and `RM_Dump=0`), and updated `.github/workflows/release.yml` for dual-platform macOS `arm64` + Linux `x86_64` (`ubuntu:20.04`) release builds.
- **VFS UTF-8 Save Masks & DDS GPU Format Verification (`fix(vfs,render)`, `#175` / PR `#176`):** Added two-pass UTF-8/CP1251 `file_list` mask matching and live save rescanning (`src/vfs/src/LocatorAPI.cpp`, `res/gamedata/scripts/ui_{load,save}_dialog.script`, `tests/vfs/vfs_encoding_test.cpp`) and GPU readback verification across all supported DDS formats (`DXT1`/`BC1`, `DXT3`/`BC2`, `DXT5`/`BC3`, `RGBA8`, `BGRA8`, `BGR8`, `A8`, and 6-face cubemap) in `tests/render/render_load_accel_test.cpp`.

### Wave 3 (`v1.2.0-rc1`, `#173` / PR `#174`) — `[LOAD_STATS]` Phase Telemetry, Parallel Resource/Texture Loading & `LoadDraw()` Throttling
- **Phase Stopwatch Telemetry (`feat(vfs,render,engine,game)`):** Added `CLocatorAPI::GetInitTimeMs()`, atomic `m_iLockRescan`/`m_rescan_pending` rescan guards (`src/vfs/src/LocatorAPI.cpp`), `RenderLoadStats` tracking `.xsgc` shader cache hits/misses and `DeferredUpload` CPU/GPU times (`src/render/shader_compiler/src/ShaderCompiler.cpp`, `src/render/backend_sdl_gpu/SdlGpuShaderCache.cpp`, `D3DXRenderBase.cpp`), and unified `* [LOAD_STATS]` summary emission at load completion (`src/engine/include/xrEngine/LoadStats.hpp`, `src/engine/src/IGame_Persistent.cpp`, `src/engine/src/device.cpp`, `src/xrGame/`), isolated from `CRenderDevice::Reset(true)` window resizes.
- **Parallel Texture/Model Prefetch, Batched GPU Uploads & `LoadDraw()` Cap (`perf(render,engine)`):** Split `CResourceManager::DeferredUpload()` and `CModelPool::Prefetch()` into a lock-safe `xr_parallel_for` CPU stage (parallel VFS reads, `lzokay` decompression, and `.dds`/`.ogf` parsing with zero off-thread `SDL_GPU` calls) plus batched main-thread `SDL_GPUCopyPass` uploads via `SdlGpuCommandTape::{BeginUploadBatch, EndUploadBatch, FlushUploadChunk}` (`64 MiB` chunks, 3-slot fence ring); throttled synchronous `LoadDraw()` redraws via `LoadDrawThrottle` (`33 ms` / ~30 Hz with guaranteed first and final `100%` frames). Certified `5.07x–5.62x` faster `UI + DeferredUpload` (`3,313 ms -> 590–653 ms` across `1,437` textures) and `2.51x–3.32x` faster `Prefetch` (`3,449 ms -> 1,038–1,372 ms`) on `hal9000` (`linux-release` `renderer_sdl_gpu`).
- **ASan/LSan Memory Fixes & 1-to-1 Regression Tests (`fix(materials,render)`):** Fixed a 10-byte `crc32` heap out-of-bounds read in `CGameMtlLibrary::Load()` and replaced static `shared_str` in `assign_default_acoustics()` with `constexpr std::string_view` (`src/materials/src/GameMtlLib.cpp`); fixed heap staging buffer ownership (`BufferUtils.h`, `FVisual.cpp`, `FSkinned.cpp`) and `s_bones_array_const` teardown in `CModelPool::Destroy()`. Added deterministic tests in `tests/vfs/vfs_hardening_test.cpp`, `tests/render/render_null_test.cpp`, `tests/render/render_load_accel_test.cpp`, and `tests/engine/load_stats_and_throttle_test.cpp`.

## [1.1.2] - 2026-12-28

### Wave 2 (`v1.1.2` Final, `#169` / PR `#170`) — `L4` Lock-Bypass Cleanup, Single-Process `5/5` Golden Runner, Multi-Level Transitions & `30`-Cycle Soak
- **`L3/L4` Concurrency & Phase-1 Kinematics Fixes (`fix(engine,render,game)`):** Guarded `CRenderDevice::seqPhase1Read` with `m_phase1_read_lock` (`src/engine/include/xrEngine/device.h`, `src/engine/src/device.cpp`, `src/engine/src/Device_destroy.cpp`); migrated all 10 remaining `L4 xrGame` direct `seqParallel` (`detail_path_builder.h`, `level_path_builder.h`, `ai_stalker.cpp`) and `ps_needtoplay` (`Actor.cpp`, `Actor_Network.cpp`, `Level_Bullet_Manager.cpp`, `Level_bullet_manager_firetrace.cpp`, `burer.cpp`, `physics_game.cpp`, `step_manager.cpp`) callers onto `L3` helpers (`AddSeqParallel`/`HasSeqParallel`/`ps_schedule_play`); implemented `NullKinematicsAnimated::{LL_BuldBoneMatrixDequatize, LL_BoneMatrixBuild}` (`src/render/backend_null/src/NullVisuals.{hpp,cpp}`) fixing Jupiter animated-object `VERIFY(key)` aborts; locked `CKinematics::Bone_GetAnimPos()` (`src/render/backend_sdl_gpu/shared/SkeletonRigid.cpp`, `NullVisuals.cpp`) under `m_ucalc_mutex` to eliminate the Phase-1 `Exec_Visibility` vs `CalculateBones` TSan data race (`tests/render/render_null_test.cpp`, `tests/engine/engine_smoke_test.cpp`).
- **Single-Process `5/5` Golden Batch Runner (`feat(game,xr-dev)`):** Added `CLevel::ProcessRssKb()` (`level.process_rss_kb()`), `GoldenBatchState` and `QaSessionState` persistence across `CALifeSimulator` script VM restarts, `-golden verify:all` (`src/xrGame/Level.{h,cpp}`, `src/xrGame/level_script.cpp`, `res/gamedata/scripts/xr_golden.script`), and `xr-dev mac verify --single-process` / `--isolated-processes` with silent post-`SCENE_DONE` crash attribution (`tools-rs/crates/xr-dev/src/{cli,verify,air15}.rs`, `tools-rs/crates/xr-dev/tests/verify_single_process_regression.rs`).
- **Multi-Level Transitions & `30`-Cycle Soak (`feat(qa,xr-dev)`):** Added `level_transitions` (`zaton -> jupiter -> pripyat -> pripyat_reloaded`, certified under `ASan/UBSan`, `TSan`, and `Release SDL_GPU Vulkan`) and `30`-cycle `soak_stability` (`save/load` + `default_clear`/`default_thunder` weather toggle + double `OnUIReset` + PDA spot hint survival + post-warmup RSS ceiling) in `res/gamedata/scripts/xr_qa_bot.script` and `tools-rs/crates/xr-dev/src/qa.rs`.

### Wave 1 (`v1.1.2-rc1`, `#167` / PR `#168`) — `L0–L3` Concurrency Hardening, Dead MP `PPMd` Removal & Full `ThinLTO` `.dSYM`
- **Build, `.dSYM` & Static Ratchets (`build(macos,xr-dev)`):** Baked `-Wl,-object_path_lto,${CMAKE_CURRENT_BINARY_DIR}/xr_3da_lto` into `src/xr_3da/CMakeLists.txt`, enabled `-g` in `CMakePresets.json` (`macos-arm64-release`), added fail-closed `nm -pa` `N_OSO` (`total_oso > 0 && empty_oso == 0`) and `dwarfdump --debug-line` (`device.cpp` + `map_location.cpp`) gates in `.github/workflows/release.yml`, and added `split-refcount-dec` and `dock-zero-ref` high-severity detectors to `xr-dev audit`.
- **Dead MP `PPMd` / `rtc9` Pruning & `L0` Thread-Safety (`fix(core,vfs,cdb)`):** Deleted unreachable multiplayer `PPMd` (`SubAlloc.hpp`, `Model.cpp`, `ppmd_compressor.*`), `rt_compressor9.cpp`, `Level_network_compressed_updates.cpp`, `traffic_optimization.*`, and `xrServer_updates_compressor.*` (~3,500 LOC + `THIRD_PARTY_NOTICES.md` row); made `LzHuf` stateless per-call and `trivial_encryptor` immutable across `russian`/`worldwide` keys; snapshotted `CEventNotifier` callbacks outside `m_lock`; synchronized `pauseMngr` and null-checked `out_of_memory_handler`; fixed `CLocatorAPI::unload_archive()` early `break`, nulled caller pointer in `r_close(CStreamReader*&)`, synchronized `m_files`/`m_disk_path_overrides` outside `logCS`, and converted `XRC` to `thread_local xrXRC XRC("tls")`.
- **`L1–L3` Fault-Domain Guards & Render/Audio/Engine Concurrency (`fix(platform,render,audio,scripting,engine)`):** Removed off-main-thread `CApplication::SplashProc()` background thread (blitting directly on main thread in `ShowSplash()`) and guarded `SdlPlatform::show_message()` with `SDL_IsMainThread()` + atomic flags; converted all 4 `BufferUtils.h` `m_RefCounter`s to `std::atomic<u32>`; guarded `CKinematics` bounds (`m_vis_bounds_mutex`), `ModelPool::ModelsToDelete`, `ParticleEffect::pe_lock`, `CHW::RegisterTextureMeta` MRU, and `audio` (`isLocked`, `m_sound_params_lock`, immutable per-scene `m_identity_environment`); added `CScriptEngine::VerifyLuaOwnerThread()` (`FATAL_F`), atomic `CRenderDevice::FramePhase` + `m_seq_parallel_lock` batch swap, atomic `CEventAPI::OnFrame()` deferred-batch swap under `CS`, and atomic `IGame_Persistent::ll_dwReference` + `m_particles_lock`.
- **1-to-1 Regression Tests:** Added concurrent stress and invariant tests across `tests/core/task_manager_test.cpp`, `tests/cdb/cdb_raycast_test.cpp`, `tests/vfs/vfs_hardening_test.cpp`, `tests/render/sdl_gpu_offscreen_test.cpp`, `tests/scripting/scripting_service_test.cpp`, `tests/engine/engine_smoke_test.cpp`, and `tools-rs/crates/xr-dev/src/audit.rs`.

## [1.1.1] - 2026-12-28

### Fixed (`#165`)
- **Audio prefill focus-pause deadlock (`fix(audio,engine)`):** Switched `CSoundRender_Emitter::prefill_in_flight` to `std::atomic<bool>` (updated under `prefill_mutex` with release/acquire), replaced the blocking CV wait in `wait_prefill()` with a cooperative `TaskScheduler->ExecuteOneTask()` + 1 ms timed `prefill_cv.wait_for(...)` fallback, and guarded `TaskScheduler->Pause(true)` on focus loss in `CRenderDevice` (`src/engine/src/device.cpp`) with `if (!b_is_Active)` while keeping `Pause(false)` unconditional on focus gain. Added 1-to-1 regression tests in `tests/core/task_manager_test.cpp` (`test_cooperative_wait_under_pause`), `tests/audio/audio_null_test.cpp` (OpenAL null-driver paused-`TaskScheduler` LIFO prefill repro), and `tests/engine/engine_smoke_test.cpp` (`test_window_deactivate_respects_always_active_task_pause`).
- **ImGui `SDL_GPU` device reset `SIGSEGV` (`fix(render,engine)`):** Bound `ImGui::SetCurrentContext(ctx)` in `DevToolsHost::OnDeviceResetBegin/End` (`src/engine/src/DevToolsHost.cpp`) and drained the GPU (`SDL_WaitForGPUIdle`) plus tore down and reinitialized the ImGui `SDL_GPU` backend (`HW.ShutdownImGui()` / `HW.InitImGui()`) across device resets in `dxImGuiRender` (`src/render/backend_sdl_gpu/shared/dxImGuiRender.{h,cpp}`), eliminating upstream Dear ImGui's stale `TexTransferBufferSize` / null `TexTransferBuffer` `memcpy(0x0)` crash on post-reset font atlas upload without modifying the `Externals/imgui` submodule (`3fb22b836`). Added offscreen GPU regression test `VerifyImGuiDeviceReset()` wired into `tests/render/sdl_gpu_offscreen_test.cpp`.
- **PDA `OnUIReset()` `"no hint"` wipe and child stacking (`fix(game)`):** Added `bReload` mode to `CMapLocation::LoadSpot()` and virtual `OnUIReset(pcstr default_type)` (`CRelationMapLocation` reloads `m_curr_spot_name`) so `CMapManager::OnUIReset()` preserves dynamic hints, `m_flags`, and `m_ttl` while refreshing scaled visuals and clearing all 6 cached `m_*_spot_border*` pointers (`src/xrGame/map_location.{h,cpp}`, `src/xrGame/map_manager.cpp`). Detached existing child statics before recreation in `CMapSpot::Load()` and `CComplexMapSpot::Load()` (`src/xrGame/map_spot.cpp`). Exposed `level.qa_map_spot_hint(id, spot_type)` (`src/xrGame/level_script.cpp`) and extended `res/gamedata/scripts/xr_qa_bot.script` `save_load_cycle` to assert live serialized and vanilla `primary_object` spot hints across `ui_scale` UI resets and save/load.

## [1.1.0] - 2026-12-28

### M5.0 — Studio QA Shield (`#70–#83`, PRs `#75–#79`, `#84–#88`)
- **`#70` (PR #77, `372519bd9`):** Hardened strict-aliasing, `OPCODE`/`LevelStructure` UB, and added `linux-ubsan-opt` / `linux-tsan` CMake presets.
- **`#71` (PR #76, `eab41c42d`):** Added 64-slot lock-free `FlightRecorder` blackbox in L0, Release `SIGSEGV` handler, and macOS `dSYM` archiving.
- **`#72` (PR #75, `7c6b0f4a7`):** Established Studio Engineering Standard, `ADR-0005`, and QA policies (`WORKFLOW.md`).
- **`#73` (PR #78, `c10d8dc80`):** Added Debug (`-O0`) vs Release (`-O3`) differential oracle probe and `xr-dev diff` / `hal diff`.
- **`#74` (PR #79, `fea301f42`):** Added `xr-dev pak verify`, CI `Fast Checks`, and save corpus verifier.
- **`#82` (PR #84, `fab02337f`):** Added `libFuzzer` parser targets (`inifile`, `xml`, `level_node`, `vfs_header`), seed corpus replay, and bounds hardening.
- **`#80` (PR #85, `e7a6ebd9e`):** Added headless QA bot (`-platform null -qa_headless`), `NullRender` services, and `xr-dev hal qa`.
- **`#83` (PR #86, `91aeea1d5`):** Added `TSan` CI coverage, race fixes, 24h flaky-test quarantine flags (`-LE flaky`), and nightly matrix expansion.
- **`#81` (PR #87, `14d2043c7`):** Added NVIDIA FLIP / SSIM perceptual visual diff and golden capture freeze.
- **PR #88 (`851467046`):** Isolated sanitizer output directories and aligned `CLevelGraph::CHeader` reads.

### M5 — Zero-UBSan (`#89–#92`, PRs `#93–#96`)
- **`#89` (PR #93, `9e2975ddf`):** Accepted raw unaligned pointers in `CDB::MODEL` and `CObjectSpace::Load`.
- **`#90` (PR #94, `fa292b475`):** Eliminated unaligned packed access UB in `CGameLevelCrossTable`, `CGameGraph`, and `CLevelPoint`.
- **`#91` (PR #95, `754b09e54`):** Switched `secure_messaging::xray_crypt` to byte-wise `std::memcpy`.
- **`#92` (PR #96, `131cc3a24`):** Removed all UBSan alignment suppressions from `xr-dev hal qa`.

### M5.A — Native `SDL_GPU` & Metal Playtest Hardening (`#97–#123`, PRs `#105–#112`, `#114`, `#116`, `#118`, `#121`, `#124`)
- **`#97` (PR #107, `b88885587`):** Added `ADR-0006`, `RenderBackendKind::SdlGpu`, and multi-renderer `EngineAPI` selection.
- **`#98` (PR #105, `4f531d5af`):** Added `xrShaderCompiler` (`glslang` + `SPIRV-Cross`), variant resolver, and `.xsgc` cache.
- **`#99` (PR #106, `6a46240f9`):** Added `--renderer`, `--compare-renderer` FLIP oracle, and shader-census gate to `hal qa` and `mac verify`.
- **`#101` (PR #108, `f2bba3535`):** Isolated API-neutral R2/R3 scene manifest for dual-namespace compilation.
- **`#102` (PR #109, `9f69a7bc1`):** Bootstrapped `backend_sdl_gpu` device, resources, PSO cache, and headless Lavapipe CTest.
- **`#100` (PR #110, `d7b240454`):** Built unified `res/gamedata/shaders/gpu` corpus and collapsed 162 wrapper stubs.
- **`#103` (PR #111, `80a9e264d`):** Wired full CoP R2/R3 deferred renderer onto `backend_sdl_gpu` with isolated per-shader render bench.
- **`#104` (PR #112, `4fb8193eb`):** Certified `SDL_GPU` backend on Lavapipe and Metal.
- **`#113` (PR #114, `75f3e6c95`):** Resolved Metal playtest reset UAF, shadow depth state, `lplanes` PSO, and legacy UTF-8 save names.
- **`#115` (PR #116, `1fb7fcb76`):** Fixed Metal ortho `[0,1]` Z, indoor rain wrap, POSIX `UserName`, and `CInventoryOwner` UTF-8 names.
- **`#117` (PR #118, `8c24792c2`):** Sequenced `RayPick` height before `RenewItem` in `CEffect_Rain::Born`.
- **`#120` (PR #121, `e87e3f220`):** Eliminated Metal SSR water attachment feedback hazard and texture-slot bleed.
- **`#123` (PR #124, `d7aa01fc7`):** Retired legacy OpenGL backend and GLSL shader tree; deleted 85 dead shader/script assets.

### Architecture Atlas & Open Data Tooling (`#119`, `#125`)
- **`#119` (PR #122, `83fbe4279`):** Added deterministic `xr-dev atlas` generator (`docs/ATLAS.md`) and `xr-dev check` drift gate.
- **`#125` (PR #126, `80d96ad32`):** Added open audio metadata registry (`sound_params.ltx`) and bidirectional `.xr` <-> `.toml` codec in `xr-dev pak`.

### Post-1.0.1 Docs & Mods (`PR #66–#69`)
- **PR #66 (`3881c5a50`):** Overhauled `README.md` and added Russian `README.ru.md`.
- **PR #67 (`1c8c6a1fa`):** Auto-transcoded UTF-8 XML strings to CP1251 and added opt-in save hook.
- **PR #68 (`a5ea8acc5`) & PR #69 (`4dbf9787f`):** Added standalone CoP Director's Cut overlay and fixed `B`/`H` hotkeys.

### M5.E — Multicore Job System, 3-Phase Frame & Render CPU Optimization (`#135–#138`, `#142`, `#145`, PRs `#139–#141`, `#143`, `#146`, `#152`)
- **`#135` (PR #139, `b1278bd9d`):** Fixed placement-new lifetime UB in `Task.hpp`, replaced `TaskQueue` with a lock-free Chase-Lev circular work-stealing deque (direct atomic synchronization, epoch-guarded batch wake, startup barrier), switched `ParallelFor` to right-spine binary splits, made `CRandom` use an atomic `u32` CAS LCG, and converted `ISpatial_DB` to `std::shared_mutex` with stack-local query results.
- **`#136` (PR #140, `a7b730474`):** Added `mt_job_system` cvar and 3-phase `CRenderDevice` frame pipeline (`seqPhase1Read`, `FlushPhase1ReadJobs()`, synchronous fallback when `mt_job_system == 0`, Lua `engine_total_ms`/`render_total_ms`), `IRenderEngineHost::IsMtJobSystemEnabled()`, parallel `PostUpdateCL` and rain sky-probe sweeps, thread-safe `CCF_Skeleton::_RayQuery`, lock-free parallel `ParticleRenderStream`, and per-skeleton `CKinematics` mutex with atomic `UCalc_Time`.
- **`#137` (PR #141, `727da81e0`):** Routed Phase-1A/1B AI vision, sound player, bullets, and particle updates through `seqPhase1Read`, guarded `CEntityAlive` hit-bone lazy init with `m_hit_bones_mutex`, kept LuaJIT GC / ALife / object handler / UI map+logs strictly on Phase-2 main thread, made `shared_str` refcounts atomic, released `INetQueue` lock before dispatch, added `hal qa --preset linux-tsan`, and added `[GOLDEN] CPU_STATS` telemetry to `xr_golden.script`.
- **`#138` (PR #143, `11dc1cb5c`):** Exposed unsmoothed `FrameMove` / `DoRender` milliseconds in `CRenderDevice` and raised parallel job dispatch thresholds.
- **`#142` (PR #146, `2e6b20e2c`):** Eliminated the `DoRender()` CPU bottleneck (`-75.7%` CPU ms, `217 FPS` @ 720p M1) via `SdlGpuCommandTape`, `SdlGpuPsoCache`, and `dxRainRender` optimizations.

### M5.F — Unicode Fonts, Playtest Polish & Runtime Hardening (`#144`, `#148`, `#151`, `#153`, `#155`, `#157`, PRs `#147`, `#149–#150`, `#152`, `#154`, `#156`, `#158`)
- **`#144` (PR #147, `9558d34b3`):** Added native UTF-8 Unicode gateway and HiDPI TrueType (`.ttf`) vector font engine.
- **`#148` (PR #149, `29886ae00`; PR #150, `3c618910b`):** Fixed `.app` bundled font path slash, fullscreen `vid_mode` and async macOS fullscreen Space startup race, save DDS thumbnails, restored `ui_font_scale=1.0`, and added `xr-dev audit`.
- **`#151` & `#145` (PR #152, `165e6fee6`):** Shipped Path A OFL-1.1 Zone `.ttf` fonts, indoor rain occlusion, `rs_fps`, VFS UTF-8 path fixes, and TSan data-race fixes.
- **`#153` (PR #154, `fca917025`):** Propagated deferred `sector_id` to shadowed point-light omniparts and guarded `build_subspace`.
- **`#155` (PR #156, `b171af395`):** Added macOS quit-to-OS localized strings, bundled configs/scripts overlays, and indoor rain occlusion refinements.
- **`#157` (PR #158, `a8e46cdf3`):** Fixed `str_container::dock` UAF race, MainMenu Lua reset lifecycle, and LuaJIT aliasing/GC64 guard.
- **`#163`:** Guarded null `Level().CurrentEntity()` in `CMapLocation::UpdateSpotPointer` (`src/xrGame/map_location.cpp`) to prevent a transient post-reload segfault on `CUIMiniMap::UpdateSpots()` under 30 FPS pacing (`user_qa.ltx` `rs_fps_limit 30`).

### M5.QA-2 & Legal Package (`#127–#130`, PRs `#131–#134`)
- **`#127` (PR #131, `df14ca6a0`):** Dual-contour legal package (`PolyForm-Noncommercial-1.0.0`), replacement of GPL `liblzo2` with vendored MIT `lzokay`, and UBSan hardening.
- **`#128` (PR #132, `52c37221b`):** Sanitizer `llvm-symbolizer` fail-closed gate (`R1`) and default `MTL_DEBUG_LAYER=1` (`R2`).
- **`#129` (PR #133, `582a820b1`):** Scoped `--fix-format` (`R4`), `pak` allowlist ceiling (`R8`), `atlas` fix, and non-rewritable git history policy (`R3`).
- **`#130` (PR #134, `82f073fb4`):** Golden `.xr` SHA-256 round-trip gate (`R5`), self-contained `core/FS.h`, test external-link hygiene check (`R6`), and CI sync.

### macOS Hermetic Packaging & L0–L3 Category `(A)` Concurrency Hardening (`#159`, `#161`, PR `#160`)
- **`#159` (PR #160, `bca511f35`):** Added hermetic macOS `14.0` dependency prefix (`scripts/mac/bootstrap_macos14_deps.sh`) and enforced `minos <= 14.0` + non-Homebrew `otool -L` closure in `scripts/mac/package_app.sh`.
- **`#161` (`b3352c367..e6ac6bc45`):** Fixed 17 Category `(A)` L0–L3 silent memory-safety, atomic refcount, pool lifetime, and data-race defects with 1-to-1 regression tests (`xr_resource`/`resptr_base`, `smem_container`/`ref_smem`, `motions_container`/`shared_motions`, `shared_container`/`shared_item`, `intrusive_ptr`, `xrstring` economy underflow, atomic `CPU::qpc_counter`, `ppmd_compressor` mutex & RAII guard, `_ListToSequence` local buffer, `Lock` self-move guard, `g_open_files` mutex & teardown ordering, `check_cached_files` caller-owned path buffer, `CDB::MODEL` atomic `status` & scoped build lock, `CSoundRender_Emitter` prefill CV/mutex, `CSoundRender_Core` source dedup/snapshot, `CStats::errors` mutex, and `CScriptCallbackEx` self-assignment guard).
- **Deferred to `v2.0.0-dev` (pre-M5.F Jolt Physics):** Category `(B)` structural and fault-domain items (`FATAL_F` thread-affinity traps, phase/ownership refactors, legacy 64-bit PPMd/LzHuf rewrites, and `xr-dev audit` ratchets) are intentionally deferred out of `v1.1.0` to preserve vanilla runtime stability.

## [1.0.1] - 2026-12-24

### Fixed
- **Release `-O3` OBB / Door Raycast Regression (`fix(math)`, PR #64, `75b31bd69`):** Replaced strict-aliasing `(u32&)` / `*(int*)&` float type-punning with `std::memcpy` in `src/math/include/math/_fbox.h` (`Fbox3::IntRref`), `src/math/include/math/_fbox2.h` (`Fbox2::IR`), and `src/math/include/math/_bitwise.h` (`fis_gremlin`, `fis_denormal`). Under AppleClang `-O3`, TBAA dropped reads/sign checks in `Fbox3::Pick2`, causing `RAYvsOBB` raycasts to miss box-shaped colliders (doors, crates, buttons) in `v1.0.0` Release while sphere/capsule NPC raycasts kept working.
- **L0 Regression Coverage (`math_fbox_pick`):** Added `tests/math/math_fbox_pick_test.cpp` using `[[gnu::noinline]]` wrappers covering 6-axis + diagonal `Fbox3::Pick2` / `Fbox2::Pick2` hits, misses, origin-inside, and bitwise float checks under `-O3`.

### Verification (`v1.0.1`)
- **Linux (`hal9000`):** `linux-headless-debug` (`25/25`), `linux-asan-ubsan` (`25/25`), and `linux-release` (`-O3`, `25/25` direct CTest, `0.26s`).
- **macOS arm64 (`air13`, Apple M1, `75b31bd69`):** `macos-arm64-release` (`-O3 -DNDEBUG`) `25/25` CTest PASS (`9.69s`); standalone `OpenXRay-1.0.1-macOS-arm64.dmg` (`sha256: f996e08cbddd08015ec42305f5e46012cc1e1a31acd5c68aa1904daeaed220c2`) and `OpenXRay-1.0.1-macOS-arm64-app.zip` (`sha256: 49c2f2f4b3754082d414f3b314471d03824ffd0ccb3f581e940a86fadd19add3`) verified with `codesign --verify --deep --strict` and `otool -L` closure PASS.
- **Live Skadovsk Door Repro (`quicksave.scop`):** Confirmed `level.get_target_obj()` hits `zat_a2_physic_door` (`dist=2.460` at saved position, `dist=1.190` close-up), visually verified HUD open-door prompt, and exited cleanly (`KERNEL:QUIT`).
- **`5/5` Golden Regression (`v1.0.1` `.app`):** `0` fatal/Lua/GL errors and `5/5` clean quits (`2901–3426ms`); FPS (`27.96–32.96`) and `golden_04` SSIM (`0.8193`; other 4 scenes `0.8653–0.9689`) were recorded while `OpenMagicka.Tests` consumed `669% CPU` on battery power (`Owner approved` shipping `v1.0.1` immediately without re-running on idle AC power).

## [1.0.0] - 2026-12-24

### M4 — Layer 4 (`game/cop`) Boundary Lock, Packaging & v1.0 Release
- **M4.1 (`#50`, PR #55, `691a775c4`):** Locked `L4: game/cop` (`xrGame`, `xrServerEntities`, `xrAICore`) outer boundary onto `xray::engine::EngineContext` and public L0–L3 headers, reduced `root_src_include_targets` to `0`, permanently deleted `src/Layers/xrAPI/`, `src/Include/xrAPI/xrAPI.h`, and legacy `GEnv`, and fixed bloodsucker water footstep splashes.
- **M4.2 (`#51`, PR #56, `d478a6570`):** Switched OpenAL Soft `ALC_HRTF_SOFT` default to `ALC_DONT_CARE_SOFT` + `snd_hrtf` cvar, fixed 2D sound `priority()` (`b2D` sources no longer attenuate to `(0,0,0)`), tuned `snd_targets` default (`64`) and priority hysteresis (`1.15x`), truncated `NSAlert` (`show_message`) stack traces cleanly, unbound `Esc`/`Enter` from `abort`, and used `_exit(1)` without an attached debugger instead of `DEBUG_BREAK` (verified live by Owner on `air13` / `gate:air15`).
- **M4 (`#41`, PR #58, `d9d308f7c`):** Normalized `CP1251` <-> `UTF-8` filenames across POSIX/APFS VFS paths (`vfs_encoding` test) so Russian save and screenshot filenames work reliably.
- **M4.3 (`#52`, PR #57, `eeb91f6bd`; `#59`, PR #59, `26ef8aadd`):** Ported and modernized compact `Makefile`, `scripts/mac/package_app.sh`, `scripts/mac/package_all_in_one.sh`, `scripts/mac/install-cop-steamcmd.sh`, `scripts/mac/sample-hang.sh`, and `scripts/soak/save_load.sh`; marked Release `VERIFY`-only variable `[[maybe_unused]]` in `object_loader.h` (`#59`).
- **M4.4 (`#53`, PR #60, `267f8a49f`):** Added `.github/workflows/release.yml` (macOS arm64 Release `.app`/`.dmg` + `SHA256SUMS.txt` + GitHub Release) and extended `.github/workflows/ci.yml` with workflow YAML checks.
- **M4 (`#61`, PR #61, `62090002c`):** Enabled `SSE2NEON_PRECISE_MINMAX 1` and explicitly initialized `vec_t::pad` / `box.*.pad` plus `std::bit_cast<u32>` in `xrCDB_ray.cpp` and `ISpatial_q_ray.cpp`, resolving an ARM64 AppleClang `-O3 -DNDEBUG` failure in `cdb_raycast` (`19/35` -> `24/24` CTest PASS) and adding grazing-ray / multi-depth AABB regression coverage.
- **M4 (`#63`, PR #63, `1dce33361`):** Restored no-op Lua compatibility shims (`NullLoginMngr`, `NullAccountMngr`, `NullProfileStore`, `NullPatchProgress` with `GetFlieName`, plus `CancelDownload`) in `CMainMenu::script_register` (`src/xrGame/ui_export_script.cpp`) so unmodified vanilla CoP `ui_main_menu.script` and `ui_mm_opt_main.script` boot Main Menu and Options cleanly without GameSpy networking or patching user game files.

### M4.5 — v1.0 Acceptance (`main @ 1dce33361`)
- **Linux (`hal9000`):** `xr-dev hal test` (`linux-headless-debug` `24/24`, `linux-asan-ubsan` `24/24` logged in `.xr-dev-logs/`) plus `linux-release` CMake build (`xr-dev hal build --preset linux-release`) and direct `ctest --test-dir ~/build/openxray-linux-release` (`24/24` PASS, `0.27s`), verified on `77d955e26` (merged as `1dce33361`).
- **macOS arm64 (`air13`, Apple M1 `8 GB`, `1dce33361`):** `macos-arm64-release` (`-O3 -DNDEBUG`) `24/24` CTest PASS; standalone `dist/OpenXRay.app` + `dist/OpenXRay-1.0.0-macOS-arm64.dmg` (`sha256: 6096a213a216da6edb95356c92c5cdd5a7dc82759e5d9e94929ccba9b7234ee5`) + `OpenXRay-1.0.0-macOS-arm64-app.zip` (`sha256: cc569b6cb57a62d8e260d8b44d8090cca7b06b7f52ac4fd0fb938b8f0db8ea50`) repackaged, installed cleanly to `/tmp/openxray-v1-install/OpenXRay.app`, and verified with `codesign --verify --deep --strict` and `otool -L` closure PASS.
- **Vanilla CoP Main Menu Gate (`1dce33361`):** Launched `/tmp/openxray-v1-install/OpenXRay.app/Contents/MacOS/OpenXRay` with `OPENXRAY_FSGAME_LTX=~/Games/STALKER-CoP/fsgame.ltx` without `-start server(...)`, loaded `ui_main_menu.script` + `xr_s.script` into Main Menu with `0` `FATAL ERROR` / `LUA error` / `SCRIPT ERROR`, and exited cleanly (`EXIT_CODE=0`, `NO_XR3DA`) on AppleEvent Quit.
- **`.dmg`-installed Release `OpenXRay.app` Golden Verification (`1dce33361`, `5/5`, `min_fps=30.0`, `min_ssim=0.85`):** `golden_01_zaton_day` `35.09 FPS` (`p95=31.33ms`, `ssim=0.9079`, `quit=2714ms`), `golden_02_storm_rain` `33.73 FPS` (`32.982ms`, `0.9069`, `2814ms`), `golden_03_night_light` `40.39 FPS` (`27.96ms`, `0.9492`, `2603ms`), `golden_04_combat_efx` `33.09 FPS` (`33.509ms`, `0.8658`, `2609ms`), `golden_05_ui_pda` `34.96 FPS` (`31.245ms`, `0.9687`, `1351ms`); `0` fatal/Lua/GL errors (even alongside `99%` background `dotnet` load).
- **Clean Quit, Save/Load Soak & `macos-arm64-tracy` Verification (`62090002c`, immediately preceding single-file Lua shim fix `#63`):** `10/10` consecutive clean quits (`exit_code=0`, `1431–1641ms`, `0` fatal/GL errors); `30/30` in-process save/load soak (`save soak_tmp` + `load soak_tmp`, `148.0s`, `exit_code=0`, RSS `797.3 MiB` cycle 1 -> `1325.8 MiB` peak -> `1037.8 MiB` cycle 30; `0` `R_ASSERT`, `! ALife save format`, `0x502`, `FATAL`, `crash`, `segmentation fault` — because `scripts/soak/save_load.sh` AppleScript key-send hit macOS TCC Accessibility error `1002` over SSH, automated 30-cycle validation drove the unmodified `.dmg`-installed `OpenXRay.app` via a temporary out-of-tree `-fsltx` scratch `xr_golden.script` soak driver, while `scripts/soak/save_load.sh` remains ready for GUI Terminal run under Accessibility permission); `macos-arm64-tracy` `5/5` golden verification (`golden_01` `37.04 FPS`, `p95=29.337ms`, `ssim=0.8979`; `golden_02` `38.66 FPS`, `26.725ms`, `0.8957`; `golden_03` `42.67 FPS`, `29.223ms`, `0.9509`; `golden_04` `36.98 FPS`, `30.042ms`, `0.9228`; `golden_05` `38.52 FPS`, `26.330ms`, `0.9689`; `0` errors; note: `macos-arm64-tracy` builds into `bin/arm64/Debug/xr_3da`, so `autotest.json` logs `"preset": "macos-arm64-debug"` because `xr-dev` stamps the `Debug` output path constant).
- **Explicit Compromise Record (Owner-approved Path 2):** GitHub Actions live workflow runs (`ci.yml` / `release.yml`) were skipped because GitHub Actions is disabled at account/repository level (`HTTP 422: Actions has been disabled for this repository`). Standalone `macos-arm64-release` `.app` + `.dmg` packaging and full verification were executed directly on `air13` using the exact `release.yml` bundle/DMG checks. Hardware scope: verified on `air13` (Apple M1 `8 GB`); `air15` (Apple M4) lid-sleep check was not run because `air15` was offline.

### M4 Architecture Ratchet Delta (`M3 -> M4`)
- `root_src_include_targets`: `2 -> 0` (`-100%`; every ratchet metric now `0` across L0–L4)
- `forbidden_layer_includes`: `0 -> 0`
- `global_singleton_refs_l0_l3`: `0 -> 0`
- `legacy_platform_macros`: `0 -> 0`
- `cycles`: `0`, `targets`: `25`

### M4 Retrospective
- **What accelerated us:** Locking `L4: game/cop` behind `EngineContext`, running full `debug` / `asan-ubsan` / `release` CTest sweeps on `hal9000`, and running automated `.dmg` golden, quit, Tracy, and out-of-tree `-fsltx` save/load soak verification on `air13`.
- **What slowed us:** AppleClang `-O3 -DNDEBUG` exposing uninitialized SIMD lane-3 padding under `sse2neon` in `cdb_raycast`, Release `-Werror` catching a `VERIFY`-only unused local (`#59`), macOS TCC Accessibility blocking SSH AppleScript keystrokes (`1002`), and disabled GitHub Actions requiring local `air13` release verification.
- **WORKFLOW.md / Process Tweak:** Require `macos-arm64-release` (`-O3 -DNDEBUG`) CTest alongside `linux-asan-ubsan` and `linux-release` before release tagging, and note that `scripts/soak/save_load.sh` requires GUI Terminal Accessibility approval (`System Events` TCC) on headless SSH sessions (or testing an out-of-tree `-fsltx` driver / pre-authorized Terminal).

## [0.3.0-m3] - 2026-12-23

### M3 — Layer 2 Services & Layer 3 `engine`
- **M3.1 (`#33`, PR #42, `c9e7902fa`):** Introduced `xray::engine::EngineContext` (`src/xrEngine/EngineContext.hpp`) as the non-owning L3 service table bridging engine, renderer, sound, input, console, and game level pointers across initialization and teardown (`docs/modules/engine.md`).
- **M3.2 (`#34`, PR #43, `ab916397f`):** Isolated L2 `audio` (`src/audio/`, `docs/modules/audio.md`) behind `IAudio` with OpenAL Soft (`EFX` + `HRTF`) and headless `audio/null`, deleted legacy `xr_cda`/`xr_streamsnd`/`MusicStream`/`EAX` dead code, and added `tests/audio/audio_null_test.cpp`.
- **M3.3 (`#35`, PR #44, `97ce06608`):** Split L2 `render` (`src/render/`, `docs/modules/render.md`) into `xrRenderFrontend` (`IRenderFrontend`), `IRenderBackend`, `xrRenderNull`, `xrRender_GL`, and L0-only `xrParticles`; deleted `src/Layers/xrRender_R2/` and absorbed `src/Layers/xrRender/R_light.h` into `src/render/frontend/include/render/frontend/R_light.h`; added `tests/render/render_null_test.cpp`.
- **M3.4 (`#36`, PR #45, `fecc862b2`):** Isolated `xrRender_GL` (`backend_opengl`) behind `IRenderEngineHost` with zero L3/L4/peer-L2 or root `src/` includes; ported Apple GL 4.1 fixes (persistent `m_defaultVAO`, CPU RGBA8 decoding for compressed 3D textures, explicit `*_QUALITY` macros, post-process color grading, wake context validation, raycast rain cover rejection, and texel-snapped near sun map); added `tests/render/render_color_grading_test.cpp`.
- **M3.5 (`#37`, PR #46, `77d2e3743`):** Isolated L2 `physics` (`src/physics/`, `IPhysics`), `scripting` (`src/scripting/`, `IScriptEngine`, disabled ASan/UBSan on vendored `xrLuaJIT`), and `ui_core` (`src/ui_core/`, `IUICore` + `UIContext`, Retina HiDPI `ui_scale`, and `PhysicsScriptExport` static-link anchor); added `docs/modules/{physics,scripting,ui_core}.md` and `tests/{physics,scripting,ui_core}/`.
- **M3.6 (`#38`, PR #47, `c71cf459a`):** Isolated L2 `devtools` (`src/devtools/`, `IDevTools`/`IDevToolsHost`, `RendererPlayground`, `WeatherGatePanel`, `ALifeInspector`, `GLErrorRing`, `DBG_TRACE`, `BuildInfo` `XRAY_FORK_VERSION`), split ImGui into `xrImGui` core + `xrImGuiGL`, and ported `xrCompress`/`xrUnpack` (`xrDevToolsArchive`) without `CLocatorAPI`; added `docs/modules/devtools.md` and `tests/devtools/devtools_test.cpp`.
- **M3.7 (`#39`, PR #48, `8bc683c16`):** Completed L3 `engine` (`src/engine/`, moving `xrEngine` and `xrNetServer` loopback to C++20 `-Wall -Wextra -Werror` with zero root `src/` includes), removed `src/Layers/xrAPI/` and all L0–L3 global singletons (`EngineRuntime`, L4 mirror in `xrServerEntities/legacy/EngineGlobals.hpp` + `xrGame/legacy_globals.cpp`), and added 3-layer deterministic shutdown plus the POSIX `SIGUSR1` main-thread hang watchdog.
- **M3.8 (`#40`, PR #49):** Forced `MEMORY_ALLOCATOR=standard` whenever `XRAY_USE_ASAN=ON` (`cmake/XRay.Compiler.GNULike.cmake` and `linux-asan-ubsan` preset) to prevent mimalloc + ASan/LSan conflicts, fixed `USE_PURE_ALLOC` over-aligned allocations via `posix_memalign` (`src/core/src/xrMemory.cpp`) and headless `CInput` SDL guards (`src/engine/src/x_ray.cpp`, `src/engine/src/xr_input.cpp`), configured `.github/workflows/ci.yml` to run `Fast Checks (xr-dev + Rust)` on `push`/`pull_request` to `main` and `Linux C++ Build & Tests (Debug + ASan/UBSan)` on nightly `schedule` (`cron: '0 0 * * *'`) + `workflow_dispatch`, added `tests/engine/engine_smoke_test.cpp`, and locked `tools/ratchet_baseline.json`.

### M3 Architecture Ratchet Delta (`M2 -> M3`)
- `root_src_include_targets`: `12 -> 2` (`-10`; L4 `xrGame` and `xrAICore` only)
- `forbidden_layer_includes`: `207 -> 0` (`-100%`)
- `global_singleton_refs_l0_l3`: `1363 -> 0` (`-100%`)
- `legacy_platform_macros`: `0 -> 0`

### M3 Retrospective
- **What accelerated us:** Strict per-module L2/L3 passports (`docs/modules/`), isolated `xrDevTools`/`xrRenderNull`/`audio/null` headless backends for CTest, and `hal9000` + `air13` parallel verification catching macOS `ld64` dead-stripping and ASan/UBSan defects immediately.
- **What slowed us:** Static-library dead-stripping on Apple `ld64` (`PhysicsScriptExport`), vendored `xrLuaJIT` + `mimalloc` sanitizer incompatibilities under `linux-asan-ubsan`, and cross-layer header leakage through `xrAPI` / `Engine.h` before `EngineRuntime` drained L0–L3 singletons.
- **WORKFLOW.md / Process Tweak:** Require every L2/L3 isolation PR to verify both `linux-headless-debug` and `linux-asan-ubsan` CTest runs on `hal9000` (backed by nightly/manual CI runs with `--no-tests=error`) and keep L4 static script-export objects explicitly anchored in `xrGameModule::initialize()`.

## [0.2.0-m2] - 2026-12-23

### M2 — Layer 0 & Layer 1 (`platform` + SDL3)
- **M2.1 (`#23`, PR #28, `e6334911a`):** Isolated L0 `math`, `cdb`, and `materials` into static C++20 `-Wall -Wextra -Werror` libraries with strict public include boundaries, zero root `src/` includes, and module passports (`docs/modules/{math,cdb,materials}.md`).
- **M2.2 (`#24`, PR #29, `98971ba0e`):** Split L0 `core` + `vfs` via `core::VfsHooks` (`docs/modules/{core,vfs}.md`), enabled global `-fstack-protector-strong`, and hardened `_CopyVal`/`_GetItem`, log rotation (`<=5`), `GameDataResolver` + `-overlaypath` rebasing, `cfg_save` atomic writes, C++20 UTF-8 conversion, `FixedMap.h`, and `Bone.hpp`.
- **M2.3 (`#25`, PR #30, `5f9086e1c`):** Enabled CTest (`tests/{core,vfs,cdb}/`), ported 7 core text/buffer tests plus `core_hardening`, `vfs_hardening`, and `cdb_raycast`, and fixed a 148-byte shutdown leak (`CloseLog()` ordering), POSIX `0666` file permissions, and overlay separator restoration under `linux-asan-ubsan` on `hal9000`.
- **M2.4 (`#26`, PR #31, `9d1f198a9`):** Created L1 `platform` (`macos`, `linux`, `null`, `sdl`) implementing `IPlatform`/`IWindow`, removed SDL from L0, migrated SDL2 to pinned SDL3 (`3.4.22` fallback / system `>=3.2`), wired headless `-platform null` clean exit, and added `docs/modules/platform.md`.
- **M2.5 (`#27`, PR #32, `62f84b203`):** Resolved macOS/SDL3 windowing, Retina 2x high-DPI scaling, native Cocoa Spaces (`SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES`, Desktop Space fullscreen without exclusive `CGDisplayMode` freeze, `ENTER`/`LEAVE_FULLSCREEN` state sync), usable-bounds clamping, `glBlitFramebuffer` scissor reset, focus/mouse grab, trackpad scroll accumulation, `MOUSE_4`/`MOUSE_5`, and Cyrillic/Backspace/clipboard input, plus `tests/platform/` and integer Retina-scale SSIM comparison in `xr-dev mac verify`.

### M2 Architecture Ratchet Delta (`M1 -> M2`)
- `root_src_include_targets`: `16 -> 12` (`-4`)
- `forbidden_layer_includes`: `224 -> 207` (`-17`)
- `global_singleton_refs_l0_l3`: `1379 -> 1363` (`-16`)
- `legacy_platform_macros`: `0 -> 0`

### M2 Retrospective
- **What accelerated us:** Remote parallel builds/tests on `hal9000` (`linux-headless-debug` + `linux-asan-ubsan`) and `air13` (`macos-arm64-debug` + 5-scene `xr-dev mac verify`), reference parity checks against `ragnar/xray-16-legacy-gl`, and scale-invariant Retina `luma_grid` SSIM in `xr-dev`.
- **What slowed us:** 1x vs 2x Retina drawable mismatch against M0.5 frozen `1280x720` references, dynamic explosion phase variance on `golden_04_combat_efx`, and rebuilding `xrGame` on 2-vCPU `forge` whenever `device.h` changed.
- **WORKFLOW.md / Process Tweak:** Keep multi-TU `xrGame` rebuilds off `forge` (route `device.h` / core header builds directly to `hal9000` + `air13`) and keep golden scene captures/thresholds explicitly aligned with Retina high-DPI rendering.

## [0.1.0-m1] - 2026-12-22

### M1 — The Great Pruning & Single-Binary Conversion
- **M1.1 (`#5`, PR #17, `28840110e`):** Removed dead platforms (`Win32`, `Android`, `WebGL2`, `FreeBSD`, `Haiku`, `RISC-V`), DirectX renderers (`xrRenderDX11`, `xrRenderPC_R4`), legacy `editors`/`Include/editor`/`dummy`, unused externals (`AGS_SDK`, `DiscordGameSDK`, `sse2rvv`), and IDE/distro manifests (`*.sln`, `*.vcxproj*`, `ArchLinux/`, `debian/`, `appveyor.yml`). Preserved `src/Layers/xrRender_R2/` until M3.3.
- **M1.2 (`#6`, PR #18, `0987084ab`):** Removed external multiplayer subsystems (`src/xrGameSpy/`, `Externals/GameSpy/`, temporary M0 `Externals/GameSpy_apple_thread.c`, `src/xrGame/gamespy/`, `src/utils/mp_*`), `dedicated`/`CheckAvailableServices` stalls, MP game modes, and `src/utils/xrLC_Light/` after relocating `R_light.h` to `src/Layers/xrRender/R_light.h`.
- **M1.3 (`#7`, PR #19, `3bb7ca84f`):** Compacted `xrNetServer` into a thin in-memory loopback (`empty/`), eliminating the 7-second `CLevel::remove_objects()` 100-pump shutdown stall (`#56`) while preserving `CSE_Abstract` serialization layout.
- **M1.4 (`#8`, PR #20, `7e1cc179f`):** Pruned scattered `ShadowOfChernobylMode` / `ClearSkyMode` / `CallOfPripyatMode` / `USE_SHOC_RESOURCES` branches across 47 files in `xrGame`, `xrEngine`, and `xrUICore`, retaining VFS `.db`/`.xdb` versioned archive readers.
- **M1.5 (`#9`, PR #21, `af89bb882`):** Enforced static single-binary builds (`BUILD_SHARED_LIBS=OFF FORCE`), deleted dynamic plugin loader (`src/xrCore/ModuleLookup.{hpp,cpp}` and `-ldl`), and stripped 370+ `*_API` / `*_EXPORTS` macros across 377 files (preserving `XRGAME_EXPORTS` on `xrGame`/`xrServerEntities` until M4). Verified zero `xr*.so`/`xr*.dylib` engine dependencies in `xr_3da` on Linux and macOS, plus 5/5 golden scenes PASS on `air13`.

### M1 Architecture Ratchet Delta (`M0 -> M1`)
- `root_src_include_targets`: `18 -> 16` (`-2`)
- `forbidden_layer_includes`: `244 -> 224` (`-20`)
- `global_singleton_refs_l0_l3`: `1585 -> 1379` (`-206`)
- `legacy_platform_macros`: `957 -> 0` (`-100%`)

### M1 Retrospective
- **What accelerated us:** Isolated git worktrees for disjoint slices (`#7` + `#8` in parallel), `--jobs 2` + shared `CCACHE_DIR` on `forge`, and `xr-dev mac` 5-scene automated golden verification (`autotest.json` + SSIM + `gl_errors_count`).
- **What slowed us:** Apple `ld64` stricter symbol visibility after pruning (`xrServer.cpp` missing cvars, static `ScriptExporter` linkage) compared to Linux ELF, plus legacy `.xr-dev` / local `.so`/`.dylib` artifacts accumulating across shared/incremental builds.
- **WORKFLOW.md / Process Tweak:** Run an explicit `ld`/`otool` + stale shared-library cleanup pass (`xr*.so` / `xr*.dylib`) and validate `air13` build-dir footprint at every single-binary or linker-boundary milestone closeout.

### M0 — Repository Setup, Baseline & Quality Harness
- Forked `OpenXRay/xray-16:dev` (`2a8e51405`) into `blackden/xray-16` (`main` default branch) while preserving full OpenXRay/GSC git history.
- Added `CMakePresets.json` (`linux-headless-debug`, `linux-asan-ubsan`, `linux-release`, `macos-arm64-debug`, `macos-arm64-release`, `macos-arm64-tracy`) and macOS `Brewfile`.
- Added `tools-rs/crates/xr-dev` CLI for bounded builds, testing, architecture ratchet verification, dependency graphing, and `air15` macOS testing.
- Established Day-1 engineering harness: `.clang-format`, `.git-blame-ignore-revs`, `AGENTS.md`, `.agents/skills/xray-dev/SKILL.md`, ADRs `0001`–`0004`, module passport scaffold (`docs/modules/`), GitHub Issue/PR templates, and dual CI (`ubuntu-latest` + `macos-latest`).
