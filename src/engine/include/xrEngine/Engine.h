#pragma once

#include "pure.h"
#include "EngineContext.hpp"
#include "EngineAPI.h"
#include "EventAPI.h"
#include "xrSheduler.h"
#include "audio/IAudio.hpp" // also brings the legacy `xrSound/Sound.h` (ref_sound) to L3/L4

#include <memory>
#include <span>

// R__NUM_* render context budget moved to render/RenderTypes.hpp (M3.3 #35).

namespace xray::render
{
class IRenderFrontend;
} // namespace xray::render

// L3 owner of the L2 `audio` service (M3.2 #34). Keeps `Engine.Sound.IsSoundEnabled()` for L4.
class CEngineSound
{
    std::unique_ptr<xray::audio::IAudio> m_audio;

public:
    // Main thread, before CreateDevicesList(): pick and construct the backend.
    void Select(xray::audio::AudioBackend backend);
    // Phase 1 (may run on a worker task): enumerate devices, register the default manager.
    void CreateDevicesList();
    // Phase 2 (main thread): open the device; prints the `# AUDIO:` banner when degraded.
    void Create();
    void Destroy();

    [[nodiscard]] bool IsSoundEnabled() const;
    [[nodiscard]] xray::audio::IAudio* GetAudio() const noexcept { return m_audio.get(); }
    [[nodiscard]] const xr_vector<xr_token>& GetDevicesList() const;
};

class CEngine final : public pureFrame, public IEventReceiver
{
    EVENT eQuit{};
    // Service table owned by CApplication (M3.7 #39); outlives the engine.
    xray::engine::EngineContext& m_context;
    // L2 render orchestration (M3.3 #35): created in Initialize(), published as
    // m_context.render_frontend, ticked first thing in OnFrame(), released in Destroy().
    std::unique_ptr<xray::render::IRenderFrontend> m_renderFrontend;

public:
    // DLL api stuff
    CEngineAPI External;
    CEventAPI Event;
    CSheduler Sheduler;
    CEngineSound Sound;

    void Initialize(GameModule* game, std::span<RendererModule* const> modules);
    void Destroy();

    [[nodiscard]] xray::engine::EngineContext& GetContext() noexcept { return m_context; }
    [[nodiscard]] const xray::engine::EngineContext& GetContext() const noexcept { return m_context; }

    void OnEvent(EVENT E, u64 P1, u64 P2) override;
    void OnFrame() override;

    explicit CEngine(xray::engine::EngineContext& context);
    ~CEngine();

    CEngine(const CEngine&) = delete;
    CEngine& operator=(const CEngine&) = delete;
};
