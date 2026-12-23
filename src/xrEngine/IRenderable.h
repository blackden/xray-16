#pragma once

#include "Include/xrRender/IRenderable.h" // IRenderable, RenderData (L2 render contract, M3.4 #36)

// XXX: can't be NOVTABLE because of dynamic_cast in the constructor.. Fix some day
class /*XR_NOVTABLE*/ RenderableBase : public virtual IRenderable
{
public:
    RenderData renderable;

public:
    RenderableBase();
    virtual ~RenderableBase();
    virtual RenderData& GetRenderData() override final { return renderable; }
    virtual IRender_ObjectSpecific* renderable_ROS() override final;
    virtual bool renderable_ShadowGenerate() override { return false; }
    virtual bool renderable_ShadowReceive() override { return false; }
    bool renderable_Invisible() override { return renderable.invisible; }
    void renderable_Invisible(bool value) override { renderable.invisible = value; }
    bool renderable_HUD() override { return renderable.hud; }
    void renderable_HUD(bool value) override { renderable.hud = value; }
};
