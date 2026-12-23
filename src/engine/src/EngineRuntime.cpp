#include "stdafx.h"

#include "EngineRuntime.hpp"

namespace xray::engine
{
namespace
{
EngineContext* s_bound{};

EngineContext& Unbound() noexcept
{
    static EngineContext empty;
    return empty;
}
} // namespace

void BindRuntime(EngineContext* context) noexcept
{
    s_bound = context;
}

EngineContext* TryRuntime() noexcept
{
    return s_bound;
}

EngineContext& Runtime() noexcept
{
    return s_bound ? *s_bound : Unbound();
}

CEngine& GetEngine() noexcept
{
    VERIFY2(s_bound && s_bound->engine, "engine runtime is not bound");
    return *s_bound->engine;
}

CRenderDevice& GetDevice() noexcept
{
    VERIFY2(s_bound && s_bound->device, "engine runtime is not bound");
    return *s_bound->device;
}

CConsole* GetConsole() noexcept
{
    return s_bound ? s_bound->console : nullptr;
}

CInput* GetInput() noexcept
{
    return s_bound ? s_bound->engine_input : nullptr;
}

IGame_Level* GetGameLevel() noexcept
{
    return s_bound ? s_bound->game_level : nullptr;
}

void SetGameLevel(IGame_Level* level) noexcept
{
    if (!s_bound || s_bound->game_level == level)
        return;
    s_bound->game_level = level;
    s_bound->NotifyChanged();
}
} // namespace xray::engine
