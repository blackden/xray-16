#ifndef LensFlareRender_included
#define LensFlareRender_included
#pragma once

class IFlareRender
{
public:
    virtual ~IFlareRender() { ; }
    virtual void Copy(IFlareRender& _in) = 0;

    virtual void CreateShader(LPCSTR sh_name, LPCSTR tex_name) = 0;
    virtual void DestroyShader() = 0;
};

// One lens-flare sprite in world space (M3.4 #36: L3 `CLensFlare` builds them, the backend draws).
struct LensFlareQuad
{
    // uv (0,0) (0,1) (1,0) (1,1)
    Fvector corners[4];
    u32 color;
    IFlareRender* flare; // shader holder of the sprite
};

class ILensFlareRender
{
public:
    virtual ~ILensFlareRender() { ; }
    virtual void Copy(ILensFlareRender& _in) = 0;

    virtual void Render(const LensFlareQuad* quads, u32 count) = 0;

    virtual void OnDeviceCreate() = 0;
    virtual void OnDeviceDestroy() = 0;
};

#endif //	LensFlareRender_included
