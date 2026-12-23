#pragma once

// L3 `engine`: the game module contract (M3.7 #39).
//
// The engine drives the game (L4) through this interface only. The executable asks the
// game for its module through xray_get_game_module(), so L3 (`xr_3da/entry_point.cpp`)
// never includes an L4 header. The module receives the engine's EngineContext in
// initialize() and must stop using it after finalize().

#include "Common/Common.hpp" // XR_NOVTABLE, __cdecl
#include "xrCore/clsid.h"

class IFactoryObject;
class IGame_Persistent;

namespace xray::engine
{
struct EngineContext;
} // namespace xray::engine

// Class creation/destroying interface
extern "C"
{
    using Factory_Create = IFactoryObject* __cdecl(CLASS_ID CLS_ID);
    using Factory_Destroy = void __cdecl(IFactoryObject* O);
}

class XR_NOVTABLE GameModule
{
public:
    virtual ~GameModule() = default;
    // `context` is owned by CApplication and outlives the module (until finalize()).
    virtual void initialize(xray::engine::EngineContext& context, Factory_Create*& pCreate,
                            Factory_Destroy*& pDestroy) = 0;
    virtual void finalize() = 0;
    virtual IGame_Persistent* create_persistent() = 0;
    virtual void destroy_persistent(IGame_Persistent*& persistent) = 0;
};

// Defined by the game module (L4 `src/xrGame/xrGame.cpp`).
GameModule* xray_get_game_module();
