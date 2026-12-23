#include "stdafx.h"

#include "IRenderable.h"
#include "Render.h"

#include "cdb/ISpatial.h"

RenderableBase::RenderableBase()
{
    renderable.xform.identity();
    renderable.visual = NULL;
    renderable.pROS = NULL;
    renderable.pROS_Allowed = true;
    renderable.invisible = false;
    renderable.hud = false;
    ISpatial* self = dynamic_cast<ISpatial*>(this);
    if (self)
        self->GetSpatialData().type |= STYPE_RENDERABLE;
}

extern bool g_bRendering;
RenderableBase::~RenderableBase()
{
    VERIFY(!g_bRendering);
    xray::engine::Runtime().render->model_Delete(renderable.visual);
    if (renderable.pROS)
        xray::engine::Runtime().render->ros_destroy(renderable.pROS);
    renderable.visual = NULL;
    renderable.pROS = NULL;
}

IRender_ObjectSpecific* RenderableBase::renderable_ROS()
{
    if (0 == renderable.pROS && renderable.pROS_Allowed)
        renderable.pROS = xray::engine::Runtime().render->ros_create(this);
    return renderable.pROS;
}
