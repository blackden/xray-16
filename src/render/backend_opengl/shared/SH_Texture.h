#pragma once

#include "xrCore/xr_resource.h"

class CAviPlayerCustom;
namespace xray::render
{
class IRenderVideoSource; // render/RenderTypes.hpp, decoder owned by L3
} // namespace xray::render

namespace xray::render::RENDER_NAMESPACE
{
class CTexture : public xr_resource_named
{
public:
    enum MaxTextures
    {
        //	Actually these values are 128
        mtMaxPixelShaderTextures = 16,
        mtMaxVertexShaderTextures = 4,
        mtMaxGeometryShaderTextures = 16,
        mtMaxCombinedShaderTextures = mtMaxPixelShaderTextures + mtMaxVertexShaderTextures + mtMaxGeometryShaderTextures
    };

#if defined(USE_OGL)
    //	Since OGL doesn't differentiate between stages,
    //	distance between enum values should be the max for that stage.
    enum ResourceShaderType
    {
        rstPixel = 0, //	Default texture offset
        rstVertex = rstPixel + mtMaxPixelShaderTextures,
        rstGeometry = rstVertex + mtMaxVertexShaderTextures,
    };
#else
#error No graphics API selected or enabled!
#endif

public:
    void apply_load(CBackend& cmd_list, u32 stage);
    void apply_theora(CBackend& cmd_list, u32 stage);
    void apply_avi(CBackend& cmd_list, u32 stage) const;
    void apply_seq(CBackend& cmd_list, u32 stage);
    void apply_normal(CBackend& cmd_list, u32 stage) const;

    void set_slice(int slice);

    void Preload();
    void Load();
    void PostLoad();
    void Unload();
    // void Apply(u32 dwStage);

#if defined(USE_OGL)
    void surface_set(GLenum target, GLuint surf);
    [[nodiscard]] GLuint surface_get() const;
    void size_set(u32 width, u32 height)
    {
        m_loaded_width = width;
        m_loaded_height = height;
    }
#else
#error No graphics API selected or enabled!
#endif

    [[nodiscard]] BOOL isUser() const { return flags.bUser; }

    u32 get_Width()
    {
        desc_enshure();
        return m_width;
    }

    u32 get_Height()
    {
        desc_enshure();
        return m_height;
    }

    void video_Sync(u32 _time) { m_play_time = _time; }
    void video_Play(BOOL looped, u32 _time = 0xFFFFFFFF);
    void video_Pause(BOOL state) const;
    void video_Stop() const;
    [[nodiscard]] BOOL video_IsPlaying() const;

    CTexture();
    virtual ~CTexture();

#if defined(USE_OGL)
    ImTextureID GetImTextureID()
    {
        if (!flags.bLoaded)
            Load();
        return static_cast<ImTextureID>(pSurface);
    }
#else
#error No graphics API selected or enabled!
#endif

private:
    [[nodiscard]] BOOL desc_valid() const { return pSurface == desc_cache; }

    void desc_enshure()
    {
        if (!desc_valid())
            desc_update();
    }

    void desc_update();
#if defined(USE_OGL)
    u32 m_loaded_width{}, m_loaded_height{}; // recorded at creation, WebGL cannot query texture levels
#endif

    //	Class data
public: //	Public class members (must be encapsulated further)
    struct
    {
        u32 bLoaded : 1;
        u32 bUser : 1;
        u32 seqCycles : 1;
        u32 MemoryUsage : 28;
    } flags;

    fastdelegate::FastDelegate2<CBackend&, u32> bind;

    CAviPlayerCustom* pAVI;
    xray::render::IRenderVideoSource* pTheora;
    float m_material;
    shared_str m_bumpmap;

    union
    {
        u32 m_play_time; // sync theora time
        u32 seqMSPF;     // Sequence data milliseconds per frame
    };

    int curr_slice{-1};
    int last_slice{-1};

private:
#if defined(USE_OGL)
    GLuint pSurface;
    GLuint pBuffer;
    // Sequence data
    xr_vector<GLuint> seqDATA;
    // Description
    GLint m_width;
    GLint m_height;
    GLuint desc_cache;
    GLenum desc;
#else
#error No graphics API selected or enabled!
#endif
};

struct resptrcode_texture : public resptr_base<CTexture>
{
    void create(LPCSTR _name);
    void destroy() { _set(nullptr); }
    shared_str bump_get() { return _get()->m_bumpmap; }
    bool bump_exist() { return 0 != bump_get().size(); }
};

typedef resptr_core<CTexture, resptrcode_texture> ref_texture;
} // namespace xray::render::RENDER_NAMESPACE
