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
    previousContext = xray::engine::Runtime().render->GetCurrentContext();
    xray::engine::Runtime().render->MakeContextCurrent(context);
}

IRender::ScopedContext::~ScopedContext()
{
    xray::engine::Runtime().render->MakeContextCurrent(previousContext);
}
