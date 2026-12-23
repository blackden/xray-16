#pragma once

// L2 `ui_core` (M3.5 #37): 2D render contract of the UI. The engine implements it over the
// active renderer (L3 `xrEngine/UIHost.cpp`: `IUIRender` + `FactoryPtr<IUIShader>`); tests use a
// mock. No render header here: shaders are opaque `IUIShaderResource` objects behind the value
// handle `ShaderHandle` (legacy name `ui_shader`, see xrUICore/ui_defs.h).

#include "xrCore/xr_types.h"
#include "xrCore/_vector2.h"
#include "xrCore/_rect.h"

#include <memory>

struct Fmatrix;

namespace xray::ui
{
// ImGui view of a shader's base texture, without `<imgui.h>` in L2: `texture` carries the bits
// of `ImTextureID` (an `ImU64` in Externals/imgui), the caller casts it back at the ImGui call.
struct UIImGuiTexture
{
    u64 texture{};
    Fvector2 size{};
};

// One UI shader + texture pair of the backend.
class IUIShaderResource
{
public:
    virtual ~IUIShaderResource() = default;

    virtual void Copy(const IUIShaderResource& from) = 0;
    virtual void create(pcstr shader, pcstr texture = nullptr) = 0;
    [[nodiscard]] virtual bool inited() const = 0;
    virtual void destroy() = 0;
    [[nodiscard]] virtual bool Equals(const IUIShaderResource& other) const = 0;
    virtual bool GetBaseTextureResolution(Fvector2& res) const = 0;
    // Empty for backends without ImGui (tests, headless mocks).
    [[nodiscard]] virtual UIImGuiTexture GetImGuiTextureId() const { return {}; }
};

class IUIRenderBackend
{
public:
    // Values match the legacy IUIRender enums (the L3 adapter casts them through).
    enum ePrimitiveType
    {
        ptNone = -1,
        ptTriList,
        ptTriStrip,
        ptLineStrip,
        ptLineList
    };

    enum ePointType
    {
        pttNone = -1,
        pttTL,
        pttLIT
    };

    enum CullMode
    {
        cmNONE = 0,
        cmCW,
        cmCCW,
    };

    virtual ~IUIRenderBackend() = default;

    [[nodiscard]] virtual std::unique_ptr<IUIShaderResource> CreateShader() = 0;

    virtual void SetShader(const IUIShaderResource& shader) = 0;
    virtual void SetAlphaRef(int aref) = 0;
    // nullptr: scissor off.
    virtual void SetScissor(const Irect* rect) = 0;
    virtual void PushPoint(float x, float y, float z, u32 color, float u, float v) = 0;
    virtual void StartPrimitive(u32 max_verts, ePrimitiveType prim_type, ePointType point_type) = 0;
    virtual void FlushPrimitive() = 0;
    virtual pcstr UpdateShaderName(pcstr tex_name, pcstr sh_name) = 0;
    virtual void CacheSetXformWorld(const Fmatrix& m) = 0;
    virtual void CacheSetCullMode(CullMode mode) = 0;
};

// Installed render backend (xray::ui::Context().render); VERIFY when missing.
[[nodiscard]] IUIRenderBackend& RenderBackend() noexcept;

// Value handle of one backend shader, created on first use from the installed backend (so
// handles may be constructed before the engine installs the UI context). Copy = deep copy,
// like the legacy `FactoryPtr<IUIShader>`.
class ShaderHandle
{
public:
    ShaderHandle() = default;
    ShaderHandle(const ShaderHandle& other);
    ShaderHandle& operator=(const ShaderHandle& other);
    ShaderHandle(ShaderHandle&&) noexcept = default;
    ShaderHandle& operator=(ShaderHandle&&) noexcept = default;
    ~ShaderHandle() = default;

    IUIShaderResource* operator->() { return &get(); }
    const IUIShaderResource* operator->() const { return &get(); }
    IUIShaderResource& operator*() { return get(); }
    const IUIShaderResource& operator*() const { return get(); }

    bool operator==(const ShaderHandle& other) const;

    // Like the always-allocated FactoryPtr: true (allocates the backend object on first use).
    explicit operator bool() const
    {
        get();
        return true;
    }
    bool operator!() const { return !static_cast<bool>(*this); }

    // True once a backend object exists (no lazy creation).
    [[nodiscard]] bool allocated() const noexcept { return m_object != nullptr; }

private:
    IUIShaderResource& get() const;

    mutable std::unique_ptr<IUIShaderResource> m_object;
};
} // namespace xray::ui
