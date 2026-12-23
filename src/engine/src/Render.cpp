#include "stdafx.h"
#include "Render.h"

// resources
IRender_Light::~IRender_Light()
{
    if (xray::engine::Runtime().render)
        xray::engine::Runtime().render->light_destroy(this);
}
IRender_Glow::~IRender_Glow()
{
    if (xray::engine::Runtime().render)
        xray::engine::Runtime().render->glow_destroy(this);
}

IRender::ScopedContext::ScopedContext(RenderContext context)
{
    if (IRender* r = xray::engine::Runtime().render)
    {
        previousContext = r->GetCurrentContext();
        r->MakeContextCurrent(context);
    }
    else
    {
        previousContext = NoContext;
    }
}

IRender::ScopedContext::~ScopedContext()
{
    if (IRender* r = xray::engine::Runtime().render)
        r->MakeContextCurrent(previousContext);
}
