#pragma once

#include "pure.h"
#include "EngineContext.hpp"
#include "EngineAPI.h"
#include "EventAPI.h"
#include "xrSheduler.h"
#include "xrSound/Sound.h"

// TODO: this should be in render configuration
#define R__NUM_SUN_CASCADES (3u) // csm/s.ligts
#define R__NUM_AUX_CONTEXTS (1u) // rain/s.lights
#define R__NUM_PARALLEL_CONTEXTS (R__NUM_SUN_CASCADES + R__NUM_AUX_CONTEXTS)
#define R__NUM_CONTEXTS (R__NUM_PARALLEL_CONTEXTS + 1 /* imm */)

class CEngine final : public pureFrame, public IEventReceiver
{
    EVENT eQuit;
    xray::engine::EngineContext m_context; // non-owning service table (M3.1 #33)

public:
    // DLL api stuff
    CEngineAPI External;
    CEventAPI Event;
    CSheduler Sheduler;
    CSoundManager Sound;

    void Initialize(GameModule* game, const std::array<RendererModule*, 1>& modules);
    void Destroy();

    [[nodiscard]] xray::engine::EngineContext& GetContext() noexcept { return m_context; }
    [[nodiscard]] const xray::engine::EngineContext& GetContext() const noexcept { return m_context; }

    void OnEvent(EVENT E, u64 P1, u64 P2) override;
    void OnFrame() override;

    CEngine();
    ~CEngine();
};

extern CEngine Engine;
