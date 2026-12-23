// L4 legacy engine globals (M3.7 #39): see xrServerEntities/legacy/EngineGlobals.hpp.
#include "StdAfx.h"

#include "xrEngine/EngineContext.hpp"

EngineGlobalEnvironment GEnv = {};
CInput* pInput = nullptr;
CConsole* Console = nullptr;
IGame_Level* g_pGameLevel = nullptr;

namespace xray::game::legacy
{
CRenderDevice* device_ptr = nullptr;
CEngine* engine_ptr = nullptr;

namespace
{
xray::engine::EngineContext* s_context = nullptr;

// Engine-owned pointers only; ScriptEngine, UI and AISpace are written by the game itself.
void Sync(const xray::engine::EngineContext& context)
{
    device_ptr = context.device;
    engine_ptr = context.engine;
    pInput = context.engine_input;
    Console = context.console;
    g_pGameLevel = context.game_level;

    GEnv.Render = context.render;
    GEnv.RenderFactory = context.render_factory;
    GEnv.DRender = context.debug_render;
    GEnv.DU = context.draw_utils;
    GEnv.UIRender = context.ui_render;
    GEnv.Sound = context.sound;
}
} // namespace

void Bind(xray::engine::EngineContext& context)
{
    s_context = &context;
    context.on_changed = &Sync;
    Sync(context);
    // The game may already own its services (re-initialisation): publish them back.
    context.script_engine = GEnv.ScriptEngine;
    context.ui = GEnv.UI;
}

void Unbind()
{
    if (s_context)
    {
        if (s_context->on_changed == &Sync)
            s_context->on_changed = nullptr;
        s_context = nullptr;
    }
    Sync(xray::engine::EngineContext{});
}

void PublishScriptEngine(CScriptEngine* engine)
{
    GEnv.ScriptEngine = engine;
    if (s_context)
        s_context->script_engine = engine;
}

void PublishUI(UICore* ui)
{
    GEnv.UI = ui;
    if (s_context)
        s_context->ui = ui;
}
} // namespace xray::game::legacy
