#pragma once

// L3 `engine`: EngineContext — the service table of a running engine (M3.1 #33, ROADMAP §3.3
// `Bridge → Drain → Delete`, step 1 `Bridge`).
//
// Every pointer is non-owning. Owners stay where they are today: CApplication (platform),
// CRenderDevice (main window), the renderer module (render services), CEngine::Sound (the L2
// `audio` service and its sound manager), the game module (script engine, UI core), CEngine
// (events, render frontend).
//
// Transition rule: the legacy `EngineGlobalEnvironment` (xrAPI.h) is still written by its
// legacy owners. Each Sync*FromLegacy() helper reads only the fields its writer has finished
// with, on the main thread:
//   SyncRenderFromLegacy() — CEngineAPI::SelectRenderer(), after renderer SetupEnv();
//   SyncGameFromLegacy()   — CApplication, after IGame_Persistent::OnAppStart().
// Sound is drained (M3.2 #34): `audio`/`sound` come from CEngine::Sound and
// PublishSoundToLegacy() mirrors `sound` into `GEnv.Sound` for L3/L4 readers — on the main
// thread, after Wait(createSoundDevicesList).
// On shutdown the matching Clear*() runs before the owner dies. New L3 code reads EngineContext;
// the Drain step (M3.7 #39) moves owners to write here until the Delete step drops xrAPI.
//
// Forward declarations only: no SDL/GL/L2 implementation headers and no L4 types here.

class ISoundManager;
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

namespace xray::audio
{
class IAudio;
} // namespace xray::audio

namespace xray::render
{
class IRenderFrontend; // L2 `render` orchestration interface (M3.3 #35)
} // namespace xray::render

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
    audio::IAudio* audio{}; // L2 `audio` service (owned by CEngine::Sound)
    ISoundManager* sound{}; // its sound manager; mirrored into GEnv.Sound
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
    // Engine-owned render frontend (CEngine::m_renderFrontend). The selected renderer's backend
    // is bound into it by CEngineAPI::SelectRenderer() and unbound by CEngineAPI::Destroy();
    // CEngine::OnFrame() ticks it. Survives ClearRender(); dropped by ClearServices().
    render::IRenderFrontend* render_frontend{};
    CEventAPI* events{};
    CConsole* console{};

    // Scoped reads of the process-wide legacy table; each touches only the fields named.
    // Platform, physics, devtools and L3 pointers have no legacy mirror.
    // Render, RenderFactory, DRender, DU, UIRender.
    void SyncRenderFromLegacy() noexcept;
    // Mirror `sound` into GEnv.Sound. Main thread, after the device list task has been waited for.
    void PublishSoundToLegacy() noexcept;
    // ScriptEngine, UI.
    void SyncGameFromLegacy() noexcept;

    // Drop render service pointers (renderer deselected).
    void ClearRender() noexcept;
    // Drop game module pointers (script engine, UI core).
    void ClearGame() noexcept;
    // Drop sound pointers (audio service, sound manager) and clear GEnv.Sound.
    void ClearSound() noexcept;
    // Drop every L2 and L3 pointer; L1 (platform, window, input) stays.
    void ClearServices() noexcept;
    // Drop every pointer.
    void Clear() noexcept { *this = EngineContext{}; }
};
} // namespace xray::engine
