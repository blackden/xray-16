#ifndef ThunderboltRender_included
#define ThunderboltRender_included
#pragma once

class IThunderboltDescRender;
class IFlareRender;

// One visible bolt (M3.4 #36: filled by L3 `CEffect_Thunderbolt`, the backend reads only this).
struct ThunderboltFrame
{
    IThunderboltDescRender* model; // bolt mesh of the current description
    Fmatrix xform;                 // bolt placement
    Fvector lightning_center;
    float lightning_size;
    float lightning_phase;
    // glow sprites: top (at the bolt origin) and centre
    float gradient_opacity;
    Fvector2 top_radius;
    Fvector2 center_radius;
    IFlareRender* top_flare;
    IFlareRender* center_flare;
};

class IThunderboltRender
{
public:
    virtual ~IThunderboltRender() { ; }
    virtual void Copy(IThunderboltRender& _in) = 0;

    virtual void Render(const ThunderboltFrame& frame) = 0;
};

#endif //	ThunderboltRender_included
