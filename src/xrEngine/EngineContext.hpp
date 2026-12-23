#pragma once

// L3 `engine`: EngineContext — the service table of a running engine (M3.1 #33, ROADMAP §3.3
// `Bridge → Drain → Delete`, step 1 `Bridge`).
//
// Every pointer is non-owning. Owners stay where they are today: CApplication (platform),
// CRenderDevice (main window), the renderer module (render services), CSoundManager (sound
// core), the game module (script engine, UI core), CEngine (events, sound facade).
//
// Transition rule: the legacy `EngineGlobalEnvironment` (xrAPI.h) is still written by its
// legacy owners. Each Sync*FromLegacy() helper reads only the fields its writer has finished
// with, on the main thread:
//   SyncRenderFromLegacy() — CEngineAPI::SelectRenderer(), after renderer SetupEnv();
//   SyncSoundFromLegacy()  — CApplication, after Wait(createSoundDevicesList) (the task writes
//                            `GEnv.Sound` on a worker thread, so no earlier read is allowed);
//   SyncGameFromLegacy()   — CApplication, after IGame_Persistent::OnAppStart().
// On shutdown the matching Clear*() runs before the owner dies. New L3 code reads EngineContext;
// the Drain step (M3.7 #39) moves owners to write here until the Delete step drops xrAPI.
//
// Forward declarations only: no SDL/GL/L2 implementation headers and no L4 types here.

class ISoundManager;
class CSoundManager;
class IRender;
class IRenderFactory;
class IDebugRender;
class CDUInterface;
class IUIRender;
class CScriptEngine;
class UICore;
class CEventAPI;
class CConsole;

namespace xray::platform
{
class IPlatform;
class IWindow;
class IInput;
} // namespace xray::platform

namespace xray::physics
{
class IPhysics; // L2 `physics` service interface, lands in M3.5
} // namespace xray::physics

namespace xray::devtools
{
class IDevTools; // L2 `devtools` service interface, lands in M3.6
} // namespace xray::devtools

namespace xray::engine
{
struct EngineContext
{
    // L1 `platform`
    platform::IPlatform* platform{};
    platform::IWindow* main_window{};
    platform::IInput* input{};

    // L2 services (legacy interfaces during the transition)
    ISoundManager* sound{}; // sound core (mirrors the legacy table)
    IRender* render{};
    IRenderFactory* render_factory{};
    IDebugRender* debug_render{};
    CDUInterface* draw_utils{};
    IUIRender* ui_render{};
    physics::IPhysics* physics{};
    CScriptEngine* script_engine{};
    UICore* ui{};
    devtools::IDevTools* devtools{};

    // L3 core services
    CSoundManager* sound_manager{}; // engine-owned sound facade (CEngine::Sound)
    CEventAPI* events{};
    CConsole* console{};

    // Scoped reads of the process-wide legacy table; each touches only the fields named.
    // Platform, physics, devtools and L3 pointers have no legacy mirror.
    // Render, RenderFactory, DRender, DU, UIRender.
    void SyncRenderFromLegacy() noexcept;
    // Sound only. Call after the sound device list task has been waited for.
    void SyncSoundFromLegacy() noexcept;
    // ScriptEngine, UI.
    void SyncGameFromLegacy() noexcept;

    // Drop render service pointers (renderer deselected).
    void ClearRender() noexcept;
    // Drop game module pointers (script engine, UI core).
    void ClearGame() noexcept;
    // Drop sound pointers (sound core and the engine sound facade).
    void ClearSound() noexcept;
    // Drop every L2 and L3 pointer; L1 (platform, window, input) stays.
    void ClearServices() noexcept;
    // Drop every pointer.
    void Clear() noexcept { *this = EngineContext{}; }
};
} // namespace xray::engine
