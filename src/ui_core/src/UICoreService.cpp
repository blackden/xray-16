// L2 `ui_core` (M3.5 #37): installed engine services, the live core, reset listeners, shader
// handles and the layout / HiDPI math (#101).

#include "pch.hpp"

#include "ui_core/IUICore.hpp"
#include "UICoreInternal.hpp"

#include <algorithm>
#include <cmath>

namespace xray::ui
{
namespace
{
UIContext s_context;
bool s_has_context{};
IUICore* s_core{};

// Ordered listener registry that tolerates add/remove while a broadcast runs.
template <typename Listener> class Registry
{
public:
    void Add(Listener* l) { m_items.push_back(l); }

    void Remove(Listener* l)
    {
        const auto it = std::find(m_items.begin(), m_items.end(), l);
        if (it == m_items.end())
            return;
        if (m_depth > 0)
            *it = nullptr; // compacted after the outermost broadcast
        else
            m_items.erase(it);
    }

    template <typename Fn> void Broadcast(Fn&& fn)
    {
        ++m_depth;
        const size_t count = m_items.size(); // listeners added meanwhile are not called
        for (size_t i = 0; i < count; ++i)
        {
            if (Listener* l = m_items[i])
                fn(*l);
        }
        if (--m_depth == 0)
            m_items.erase(std::remove(m_items.begin(), m_items.end(), nullptr), m_items.end());
    }

private:
    xr_vector<Listener*> m_items;
    int m_depth{};
};

Registry<DeviceResetListener>& DeviceListeners()
{
    static Registry<DeviceResetListener> registry;
    return registry;
}

Registry<UIResetListener>& UIListeners()
{
    static Registry<UIResetListener> registry;
    return registry;
}
} // namespace

// Context

void InstallContext(const UIContext& ctx) noexcept
{
    // R_ASSERT: the service accessors (UIServices.hpp) dereference every mandatory service.
    R_ASSERT2(ctx.complete(), "ui_core: incomplete UIContext");
    s_context = ctx;
    s_has_context = true;
}

void RemoveContext() noexcept
{
    s_context = {};
    s_has_context = false;
}

bool HasContext() noexcept
{
    return s_has_context;
}

const UIContext& Context() noexcept
{
    R_ASSERT2(s_has_context, "ui_core: no UIContext installed");
    return s_context;
}

void SetDisplayScale(float display_scale) noexcept
{
    s_context.display_scale_auto = false;
    s_context.display_scale = ResolveDisplayScale(display_scale, 0, 0, 0, 0);
}

bool UpdateDisplayScale(float configured, int pixel_width, int pixel_height, int logical_width,
                        int logical_height) noexcept
{
    if (!s_has_context)
        return false;
    const bool is_auto = configured <= 0.0f;
    const float scale = ResolveDisplayScale(configured, pixel_width, pixel_height, logical_width, logical_height);
    if (scale == s_context.display_scale && is_auto == s_context.display_scale_auto)
        return false;
    s_context.display_scale = scale;
    s_context.display_scale_auto = is_auto;
    return true;
}

IUICore* CurrentCore() noexcept
{
    return s_core;
}

void detail::SetCurrentCore(IUICore* core) noexcept
{
    s_core = core;
}

IUIRenderBackend& RenderBackend() noexcept
{
    R_ASSERT2(s_has_context && s_context.render, "ui_core: no render backend installed");
    return *s_context.render;
}

// Reset listeners

DeviceResetListener::DeviceResetListener()
{
    DeviceListeners().Add(this);
}
DeviceResetListener::DeviceResetListener(const DeviceResetListener&)
{
    DeviceListeners().Add(this);
}
DeviceResetListener::~DeviceResetListener()
{
    DeviceListeners().Remove(this);
}

UIResetListener::UIResetListener()
{
    UIListeners().Add(this);
}
UIResetListener::UIResetListener(const UIResetListener&)
{
    UIListeners().Add(this);
}
UIResetListener::~UIResetListener()
{
    UIListeners().Remove(this);
}

void BroadcastDeviceReset()
{
    DeviceListeners().Broadcast([](DeviceResetListener& l) { l.OnDeviceReset(); });
}

void BroadcastUIReset()
{
    UIListeners().Broadcast([](UIResetListener& l) { l.OnUIReset(); });
}

// Shader handle

ShaderHandle::ShaderHandle(const ShaderHandle& other)
{
    if (other.m_object)
        get().Copy(*other.m_object);
}

ShaderHandle& ShaderHandle::operator=(const ShaderHandle& other)
{
    if (this != &other && other.m_object)
        get().Copy(*other.m_object);
    else if (this != &other)
        m_object.reset();
    return *this;
}

bool ShaderHandle::operator==(const ShaderHandle& other) const
{
    if (m_object == nullptr || other.m_object == nullptr)
        return m_object == other.m_object;
    return m_object->Equals(*other.m_object);
}

IUIShaderResource& ShaderHandle::get() const
{
    if (!m_object)
    {
        m_object = RenderBackend().CreateShader();
        R_ASSERT2(m_object, "ui_core: render backend returned no shader");
    }
    return *m_object;
}

// Layout / HiDPI math

float ResolveDisplayScale(float configured, int pixel_width, int pixel_height, int logical_width,
                          int logical_height) noexcept
{
    float scale = 1.0f;
    if (configured > 0.0f)
        scale = configured;
    else if (pixel_height > 0 && logical_height > 0)
        scale = float(pixel_height) / float(logical_height);
    else if (pixel_width > 0 && logical_width > 0)
        scale = float(pixel_width) / float(logical_width);

    if (!std::isfinite(scale))
        return 1.0f;
    return std::clamp(scale, MIN_DISPLAY_SCALE, MAX_DISPLAY_SCALE);
}

UILayout ComputeLayout(u32 pixel_width, u32 pixel_height) noexcept
{
    const float w = float(pixel_width > 0 ? pixel_width : 1);
    const float h = float(pixel_height > 0 ? pixel_height : 1);

    UILayout layout;
    layout.scale_x = w / UI_BASE_WIDTH;
    layout.scale_y = h / UI_BASE_HEIGHT;
    layout.widescreen = w / h > (UI_BASE_WIDTH / UI_BASE_HEIGHT + 0.01f);
    layout.kx = (h / w) / (UI_BASE_HEIGHT / UI_BASE_WIDTH);
    return layout;
}

float EffectiveFontScale(float display_scale, bool display_scale_auto) noexcept
{
    if (display_scale_auto)
        return 1.0f;
    return ResolveDisplayScale(display_scale, 0, 0, 0, 0);
}

float ScaleFontPixels(float size, float display_scale) noexcept
{
    return size * ResolveDisplayScale(display_scale, 0, 0, 0, 0);
}

float FontScale(bool device_independent, float authored_pixels, float texture_pixels, float display_scale) noexcept
{
    if (device_independent)
        return 1.0f;
    float size_ratio = 1.0f;
    if (authored_pixels > 0.0f && texture_pixels > 0.0f && std::isfinite(authored_pixels / texture_pixels))
        size_ratio = authored_pixels / texture_pixels;
    return ScaleFontPixels(size_ratio, display_scale);
}
} // namespace xray::ui
