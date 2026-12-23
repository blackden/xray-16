#pragma once

// L4 legacy table of engine services (moved from L3 `src/Include/xrAPI/` in M3.7 #39).
//
// Only the game (xrGame, xrAICore, xrServerEntities) has `GEnv`; it is defined in
// `xrGame/legacy_globals.cpp` and mirrored from the engine's EngineContext (see
// `legacy/EngineGlobals.hpp`). The game writes `ScriptEngine`, `UI` and `AISpace` itself and
// publishes the first two back into the context. Engine code (L0–L3) reads EngineContext.

class IRender;
class IRenderFactory;
class IDebugRender;
class CDUInterface;
struct xr_token;
class IUIRender;
class CGameMtlLibrary;
class CRender;
class CScriptEngine;
class AISpaceBase;
class ISoundManager;
class UICore;

class EngineGlobalEnvironment
{
public:
    IRender* Render;
    IDebugRender* DRender;
    CDUInterface* DU;
    IUIRender* UIRender;
    IRenderFactory* RenderFactory;
    CScriptEngine* ScriptEngine;
    AISpaceBase* AISpace;
    ISoundManager* Sound;
    UICore* UI;
};

extern EngineGlobalEnvironment GEnv;
