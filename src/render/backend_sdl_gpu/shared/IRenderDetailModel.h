#pragma once

#include "Include/xrRender/RenderDetailModel.h"

namespace xray::render::RENDER_NAMESPACE
{
//////////////////////////////////////////////////////////////////////////
// definition (Detail Model)
class IRender_DetailModel
{
public:
    struct fvfVertexIn
    {
        Fvector P;
        float u, v;
    };
    struct fvfVertexOut
    {
        Fvector P;
        u32 C;
        float u, v;
    };

public:
    Fsphere bv_sphere;
    Fbox bv_bb;
    flags32 m_Flags{};
    float m_fMinScale{1.f};
    float m_fMaxScale{1.f};

    ref_shader shader;
    fvfVertexIn* vertices{nullptr};
    u32 number_vertices{0};
    u16* indices{nullptr};
    u32 number_indices{0};

public:
    virtual void transfer(Fmatrix& mXform, fvfVertexOut* vDest, u32 C, u16* iDest, u32 iOffset) = 0;
    virtual void transfer(Fmatrix& mXform, fvfVertexOut* vDest, u32 C, u16* iDest, u32 iOffset, float du, float dv) = 0;
    virtual ~IRender_DetailModel() {};
};
} // namespace xray::render::RENDER_NAMESPACE
