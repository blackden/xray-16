#pragma once

#include "xrCore/clsid.h"
#include "xrEngine/EngineAPI.h"

extern "C"
{
    IFactoryObject* __cdecl xrFactory_Create(CLASS_ID clsid);
    void __cdecl xrFactory_Destroy(IFactoryObject* O);
}

class xrGameModule final : public GameModule
{
public:
    void initialize(xray::engine::EngineContext& context, Factory_Create*& pCreate,
                    Factory_Destroy*& pDestroy) override;
    void finalize() override;
    IGame_Persistent* create_persistent() override;
    void destroy_persistent(IGame_Persistent*& persistent) override;
};

extern xrGameModule xrGame;
