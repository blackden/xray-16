#pragma once
#ifndef pure_relcaseH
#define pure_relcaseH
#include "xrCore/xrDebug_macros.h"
#include "IGame_Level.h"
#include "EngineRuntime.hpp"

class IGameObject;

class pure_relcase
{
private:
    int m_ID{};

public:
    template <typename class_type> pure_relcase(void (class_type::*function_to_bind)(IGameObject*))
    {
        R_ASSERT(xray::engine::GetGameLevel());
        class_type* self = static_cast<class_type*>(this);
        xray::engine::GetGameLevel()->Objects.relcase_register(CObjectList::RELCASE_CALLBACK(self, function_to_bind),
                                                               &m_ID);
    }
    virtual ~pure_relcase();
};

#endif // pure_relcaseH
