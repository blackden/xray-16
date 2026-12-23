#pragma once

// L4 legacy engine globals (M3.7 #39).
//
// L0–L3 have no singletons: the engine (CApplication) owns CEngine, CRenderDevice, CConsole,
// CInput and the EngineContext. The game (xrGame, xrAICore, xrServerEntities) still spells
// them the legacy way until M4.1, so this header recreates the names for L4 only:
//   GEnv, pInput, Console, g_pGameLevel — L4 globals (xrGame/legacy_globals.cpp);
//   Device, Engine                     — macros over pointers bound to the engine's objects;
//   CDeviceResetNotifier, CUIResetNotifier, NEW_INSTANCE, DEL_INSTANCE.
// The mirror is bound from EngineContext& in GameModule::initialize() and cleared in
// finalize(); the engine calls EngineContext::NotifyChanged() when it replaces a published
// pointer (sound, console, input, game level), which re-syncs the mirror.
//
// Include order: every L0–L3 header first (they are free of these names since M3.7, but the
// macros below would still rewrite any later `Device`/`Engine` token). Included by the PCHs
// `xrGame/StdAfx.h` and `xrAICore/pch.hpp` only; never by L0–L3 or `xr_3da`.

#include "xrEngine/Engine.h"
#include "xrEngine/device.h"
#include "xrEngine/EngineRuntime.hpp"
#include "xrEngine/pure.h"

#include "Include/xrAPI/xrAPI.h" // EngineGlobalEnvironment GEnv

class CConsole;
class CInput;
class IGame_Level;

extern CInput* pInput;
extern CConsole* Console;
extern IGame_Level* g_pGameLevel;

namespace xray::game::legacy
{
extern CRenderDevice* device_ptr;
extern CEngine* engine_ptr;

// GameModule::initialize(): bind the mirror to the engine and install the change listener.
void Bind(xray::engine::EngineContext& context);
// GameModule::finalize(): remove the listener and clear the mirror.
void Unbind();

// The game created/destroyed a service the engine reads too: write GEnv and the context.
void PublishScriptEngine(CScriptEngine* engine);
void PublishUI(UICore* ui);
} // namespace xray::game::legacy

#define Device (*::xray::game::legacy::device_ptr)
#define Engine (*::xray::game::legacy::engine_ptr)

#define NEW_INSTANCE(a) Engine.External.pCreate(a)
#define DEL_INSTANCE(a)                                                                                                \
    {                                                                                                                  \
        Engine.External.pDestroy(a);                                                                                   \
        a = NULL;                                                                                                      \
    }

class CDeviceResetNotifier : public pureDeviceReset
{
public:
    CDeviceResetNotifier(const int prio = REG_PRIORITY_NORMAL) { Device.seqDeviceReset.Add(this, prio); }
    virtual ~CDeviceResetNotifier() { Device.seqDeviceReset.Remove(this); }
};

class CUIResetNotifier : public pureUIReset
{
public:
    CUIResetNotifier(const int uiResetPrio = REG_PRIORITY_NORMAL) { Device.seqUIReset.Add(this, uiResetPrio); }
    virtual ~CUIResetNotifier() { Device.seqUIReset.Remove(this); }
};
