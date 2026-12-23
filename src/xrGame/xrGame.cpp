////////////////////////////////////////////////////////////////////////////
//	Module 		: xrGame.cpp
//	Created 	: 07.01.2001
//  Modified 	: 27.05.2004
//	Author		: Aleksandr Maksimchuk and Oles' Shyshkovtsov
//	Description : Defines the entry point for the DLL application.
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "xrGame.h"

#include "GamePersistent.h"
#include "object_factory.h"

#include "xrEngine/xr_level_controller.h"
#include "xrEngine/profiler.h"

#include "xrUICore/XML/xrUIXmlParser.h"
#include "xrUICore/ui_styles.h"

xrGameModule xrGame;

GameModule* xray_get_game_module()
{
    return &xrGame;
}

void CCC_RegisterCommands();

namespace xray::physics_script
{
void LinkScriptExports(); // PhysicsScriptExport.cpp: keeps its export nodes in the static link
}

extern float g_fTimeFactor;

extern "C"
{
    IFactoryObject* __cdecl xrFactory_Create(CLASS_ID clsid)
    {
        IFactoryObject* object = object_factory().client_object(clsid);
#ifdef DEBUG
        if (!object)
            return (0);
#endif
        // XXX nitrocaster XRFACTORY: set clsid during factory initialization
        object->GetClassId() = clsid;
        return (object);
    }

    void __cdecl xrFactory_Destroy(IFactoryObject* O)
    {
        xr_delete(O);
    }
}

void xrGameModule::initialize(xray::engine::EngineContext& context, Factory_Create*& pCreate,
                              Factory_Destroy*& pDestroy)
{
    ZoneScoped;

    // Legacy names for the engine's objects (GEnv, Device, Engine, Console, pInput,
    // g_pGameLevel), first thing: everything below uses them (M3.7 #39).
    xray::game::legacy::Bind(context);

    pCreate = &xrFactory_Create;
    pDestroy = &xrFactory_Destroy;

    g_fTimeFactor = pSettings->r_float("alife", "time_factor"); // XXX: find a better place

    // Fill ui style token
    UIStyles = xr_new<UIStyleManager>();
    // register console commands
    CCC_RegisterCommands();
    // anchor Lua export nodes of L2 physics (otherwise dropped from libxrGame.a on macOS)
    xray::physics_script::LinkScriptExports();
    // register localization
    StringTable().Init();
    // keyboard binding
    CCC_RegisterInput(); // XXX: Move to xrEngine
#ifdef DEBUG
    g_profiler = xr_new<CProfiler>();
#endif
    // ImGui context and allocator: owned by the engine dev tools host (DevToolsHost::Initialize,
    // M3.6 #38), which runs after this module is initialised. Static single binary
    // (BUILD_SHARED_LIBS OFF): one ImGui global state, nothing to re-bind per module.
}

void xrGameModule::finalize()
{
    xr_delete(UIStyles);
    StringTable().Destroy();
    CCC_DeregisterInput(); // XXX: Remove if possible

#ifdef DEBUG
    xr_delete(g_profiler);
#endif

    xray::game::legacy::Unbind(); // last: the engine destroys its objects after this
}

IGame_Persistent* xrGameModule::create_persistent()
{
    ZoneScoped;
    object_factory(); // XXX: remove this call
    return xr_new<CGamePersistent>();
}

void xrGameModule::destroy_persistent(IGame_Persistent*& persistent)
{
    xr_delete(persistent);
}
