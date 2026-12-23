#pragma once

// Scene-graph entry contract (L2 `render`; was xrEngine/IRenderable.h until M3.4 #36).
// L3 `RenderableBase` (xrEngine/IRenderable.h) is the stock implementation.

#include "xrCore/xrCore.h"

class IRenderVisual;
class IRender_ObjectSpecific;

//////////////////////////////////////////////////////////////////////////
// definition ("Renderable")

class RenderData
{
public:
    Fmatrix xform;
    IRenderVisual* visual;
    IRender_ObjectSpecific* pROS;
    bool pROS_Allowed;
    bool invisible; // object should be invisible on the scene graph
    bool hud;       // At the current moment, object is being rendered on HUD
};

class XR_NOVTABLE IRenderable
{
public:
    virtual ~IRenderable() = 0;
    virtual RenderData& GetRenderData() = 0;
    virtual void renderable_Render(u32 context_id, IRenderable* root) = 0;
    virtual IRender_ObjectSpecific* renderable_ROS() = 0;
    virtual bool renderable_ShadowGenerate() = 0;
    virtual bool renderable_ShadowReceive() = 0;
    virtual bool renderable_Invisible() = 0;
    virtual void renderable_Invisible(bool value) = 0;
    virtual bool renderable_HUD() = 0;
    virtual void renderable_HUD(bool value) = 0;
};

inline IRenderable::~IRenderable() = default;
