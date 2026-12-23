// EngineAPI.h: interface for the CEngineAPI class.
//
//****************************************************************************
// Support for extension DLLs
//****************************************************************************
#pragma once

#include <array>

#include "xrCore/clsid.h"
#include "xrEngine/Engine.h"
#include "render/RendererModule.hpp" // RendererModule (L2 render contract, M3.3 #35)
#include "GameModule.hpp"            // GameModule, Factory_Create/Destroy (M3.7 #39)

class IGame_Persistent;

namespace xray::engine
{
struct EngineContext;
} // namespace xray::engine

class XR_NOVTABLE IFactoryObject
{
public:
    virtual ~IFactoryObject() = 0;
    virtual CLASS_ID& GetClassId() = 0;
    virtual IFactoryObject* _construct() = 0;
};

inline IFactoryObject::~IFactoryObject() = default;
inline IFactoryObject* IFactoryObject::_construct()
{
    return this;
}

class XR_NOVTABLE FactoryObjectBase : public virtual IFactoryObject
{
public:
    CLASS_ID CLS_ID;

    FactoryObjectBase(void* params) { CLS_ID = 0; }
    FactoryObjectBase() { CLS_ID = 0; }
    virtual CLASS_ID& GetClassId() override { return CLS_ID; }
    virtual IFactoryObject* _construct() override { return IFactoryObject::_construct(); }
};

class CEngineAPI
{
    xr_map<cpcstr, RendererModule*> renderModes;
    // Modules given the engine host in CreateRendererList(); Destroy() unbinds them, so static
    // destructors in a renderer never reach the (function-local static) host after shutdown.
    xr_vector<RendererModule*> m_hostBoundModules;

    GameModule* gameModule{};
    RendererModule* selectedRenderer{};
    xray::engine::EngineContext* m_context{}; // owned by CEngine

    void SelectRenderer();

public:
    Factory_Create* pCreate;
    Factory_Destroy* pDestroy;

public:
    CEngineAPI();
    ~CEngineAPI();

    // CEngine binds its context before Initialize(); Initialize/Destroy keep it in sync.
    void BindContext(xray::engine::EngineContext* context) { m_context = context; }

    // Call it in the main thread
    void CreateRendererList(const std::array<RendererModule*, 1>& modules);
    void Initialize(GameModule* game);
    void Destroy();
};

bool is_enough_address_space_available();

namespace xray::engine
{
// The game module's object factory (was NEW_INSTANCE / DEL_INSTANCE, now L4-only shims).
[[nodiscard]] IFactoryObject* CreateGameObjectInstance(CLASS_ID clsid);
void DestroyGameObjectInstance(IFactoryObject*& object);
} // namespace xray::engine
