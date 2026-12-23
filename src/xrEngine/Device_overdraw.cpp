#include "stdafx.h"
#include "Render.h"

void CRenderDevice::overdrawBegin()
{
    VERIFY(0);
    xray::engine::Runtime().render->overdrawBegin();
}

void CRenderDevice::overdrawEnd()
{
    VERIFY(0);
    xray::engine::Runtime().render->overdrawEnd();
}
