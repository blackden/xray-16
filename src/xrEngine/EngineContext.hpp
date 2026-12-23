#pragma once

// L3 `engine`: EngineContext — the service table of a running engine (M3.1 #33, ROADMAP §3.3
// `Bridge → Drain → Delete`; Drain completed in M3.7 #39).
//
// Owned by CApplication, which also owns the L3 objects listed under "L3 engine objects" and
// binds the context as the process-wide runtime (EngineRuntime.hpp) for its whole lifetime.
// Every pointer is non-owning. Service owners: CApplication (platform, engine, device, console,
// input), CRenderDevice (main window), the renderer module (render services), CEngine::Sound
// (the L2 `audio` service and its sound manager), the game module (script engine, UI core),
// CEngine (events, render frontend), IGame_Persistent (game level).
//
// L0–L3 have no legacy globals (`GEnv`, the device/engine/console/input/level singletons): L3
// code reads this table. The game module (L4) keeps its legacy globals as a mirror: it installs
// `on_changed` in GameModule::initialize() and L3 calls NotifyChanged() after it replaces a
// published pointer. The game module writes `script_engine` / `ui` itself when it creates them.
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
class CEngine;
class CRenderDevice;
class CInput;
class IGame_Level;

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
    ISoundManager* sound{}; // its sound manager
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

    // L3 engine objects (M3.7 #39), owned by CApplication.
    CEngine* engine{};
    CRenderDevice* device{};
    CInput* engine_input{};    // keyboard/mouse dispatcher over `input`; set once its task is done
    IGame_Level* game_level{}; // current level; nullptr in the main menu

    // L4 legacy mirror (see the header comment). Main thread only.
    void (*on_changed)(const EngineContext& context){};
    void NotifyChanged() const
    {
        if (on_changed)
            on_changed(*this);
    }

    // Drop render service pointers (renderer deselected).
    void ClearRender() noexcept;
    // Drop game module pointers (script engine, UI core).
    void ClearGame() noexcept;
    // Drop sound pointers (audio service, sound manager).
    void ClearSound() noexcept;
    // Drop every L2 and L3 service pointer; L1 (platform, window, input) and the L3 engine
    // objects stay until CApplication destroys them.
    void ClearServices() noexcept;
    // Drop every pointer.
    void Clear() noexcept { *this = EngineContext{}; }
};
} // namespace xray::engine
