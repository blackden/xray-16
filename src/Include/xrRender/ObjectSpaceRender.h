#pragma once
#ifndef ObjectSpaceRender_included
#define ObjectSpaceRender_included

#ifdef DEBUG
#include "cdb/xr_area.h" // IObjectSpaceDebugRender (L0 sink this renderer object implements)

class IObjectSpaceRender : public IObjectSpaceDebugRender
{
public:
    virtual ~IObjectSpaceRender() { ; }
    virtual void Copy(IObjectSpaceRender& _in) = 0;

    virtual void SetShader() = 0;
};
#endif // DEBUG

#endif //	ObjectSpaceRender_included
