#ifndef FontRender_included
#define FontRender_included
#pragma once

// Glyph-quad renderer behind L3 `CGameFont` (M3.4 #36: the font lays out its text itself and
// hands finished quads here, so the backend no longer reads the L3 font object).

// One corner of a glyph quad in screen pixels (pre-transformed, like FVF::TL).
struct FontVertex
{
    float x, y;
    u32 color;
    float u, v;
};

class IFontRender
{
public:
    virtual ~IFontRender() {}
    virtual void Initialize(cpcstr cShader, cpcstr cTexture) = 0;
    // Optional dynamic R8 coverage atlas for TrueType vector fonts.
    virtual bool InitializeDynamicAtlas(cpcstr cShader, cpcstr debugName, u32 width, u32 height) { return false; }
    virtual void UploadDynamicAtlas(u32 width, u32 height, const u8* r8_coverage) {}
    // Bind the font shader for the following DrawQuads() calls.
    virtual void SetShader() = 0;
    // Size of the bound font texture in pixels (call after SetShader()).
    virtual Ivector2 GetTextureSize() = 0;
    // `count` vertices, 4 per glyph: (x0,y1) (x0,y0) (x1,y1) (x1,y0).
    virtual void DrawQuads(const FontVertex* vertices, u32 count) = 0;
};

#endif //	FontRender_included
