// OpenGL implementation of xray::render::IRenderBackend (M3.3 #35).
//
// Transitional adapter over the legacy renderer (`RImplementation`): L3 still drives device
// creation, frames and present through IRender (GEnv.Render) until #36/#39 move those calls to
// IRenderBackend. What L3 uses today is the per-frame tick: CEngineAPI::SelectRenderer() binds
// this backend (RendererModule::GetRenderBackend()) into CEngine's IRenderFrontend, and
// CEngine::OnFrame() calls IRenderFrontend::TickFrame() -> OnFrame() every frame while
// IsCreated(), which runs CRender::OnFrame() (Models->DeleteQueue()).
// IsCreated() mirrors the legacy renderer's create()/destroy() window, whichever path created
// the device. Resource entry points create plain GL objects on the current context.
#include "stdafx.h"

#include "render/ContextValidation.hpp"
#include "render/IRenderBackend.hpp"
#include "shared/dxImGuiRender.h"

#include <unordered_map>

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
struct GLImage
{
    GLuint texture{};
    GLuint framebuffer{}; // render targets only
};

GLenum ToGLTarget(RenderBufferKind kind)
{
    switch (kind)
    {
    case RenderBufferKind::Index:
        return GL_ELEMENT_ARRAY_BUFFER;
    case RenderBufferKind::Constant:
        return GL_UNIFORM_BUFFER;
    case RenderBufferKind::Vertex:
    default:
        return GL_ARRAY_BUFFER;
    }
}

void ToGLFormat(RenderFormat format, GLint& internal_format, GLenum& data_format, GLenum& type)
{
    switch (format)
    {
    case RenderFormat::RGBA16F:
        internal_format = GL_RGBA16F;
        data_format = GL_RGBA;
        type = GL_HALF_FLOAT;
        break;
    case RenderFormat::R32F:
        internal_format = GL_R32F;
        data_format = GL_RED;
        type = GL_FLOAT;
        break;
    case RenderFormat::Depth24Stencil8:
        internal_format = GL_DEPTH24_STENCIL8;
        data_format = GL_DEPTH_STENCIL;
        type = GL_UNSIGNED_INT_24_8;
        break;
    case RenderFormat::RGBA8:
    default:
        internal_format = GL_RGBA8;
        data_format = GL_RGBA;
        type = GL_UNSIGNED_BYTE;
        break;
    }
}
} // namespace

class RenderBackendGL final : public IRenderBackend
{
public:
    RenderBackendKind GetKind() const noexcept override { return RenderBackendKind::OpenGL; }
    const char* GetName() const noexcept override { return "renderer_r3"; }

    bool Create(const RenderInitDesc& desc) override
    {
        if (RImplementation.IsRendererCreated() || !desc.native_window)
            return false;
        m_window = static_cast<SDL_Window*>(desc.native_window);
        u32 width = desc.width, height = desc.height;
        float half_w, half_h;
        RImplementation.Create(m_window, width, height, half_w, half_h);
        return true;
    }

    void Destroy() override
    {
        ReleaseResources();
        RImplementation.Destroy();
        m_window = nullptr;
    }

    bool Reset(uint32_t width, uint32_t height) override
    {
        if (!m_window)
            return false; // device owned by the legacy L3 path; it resets through IRender
        u32 w = width, h = height;
        float half_w, half_h;
        RImplementation.Reset(m_window, w, h, half_w, half_h);
        return true;
    }

    bool IsCreated() const noexcept override { return RImplementation.IsRendererCreated(); }
    DeviceState GetDeviceState() const override { return RImplementation.GetDeviceState(); }
    bool ValidateContextAfterWake() override
    {
        if (!IsCreated())
            return false; // no device: it has to be created, as on the null backend
        const ContextWakeProbe probe = HW.ProbeContextAfterWake();
        const bool usable = IsContextUsableAfterWake(probe) && GetDeviceState() == DeviceState::Normal;
        if (!usable)
        {
            Msg("! OpenGL: context after wake: present=%d current=%d reset=%d framebuffer=%d objects=%d",
                probe.context_present, probe.context_current, probe.reset_reported, probe.framebuffer_ok,
                probe.objects_alive);
        }
        return usable;
    }

    void OnAppActivate() override { HW.OnAppActivate(); }
    void OnAppDeactivate() override { HW.OnAppDeactivate(); }

    bool BeginFrame() override
    {
        RImplementation.Begin();
        return true;
    }
    void EndFrame() override { RImplementation.End(); } // GL presents (swaps) in End()
    void Present(uint32_t, uint32_t) override {}
    void Clear(const RenderClearDesc&) override { RImplementation.Clear(); }
    void OnFrame() override
    {
        ::xray::render::GetGLErrorRing().AdvanceFrame();
        RImplementation.TickFrame();
    }

    void SetColorGrading(float gamma, float brightness, float contrast, const Fcolor& balance) override
    {
        // Post-process pass in combine_2 (#214), not the OS gamma ramp.
        CGammaControl& control = RImplementation.GetGammaControl();
        control.Gamma(gamma);
        control.Brightness(brightness);
        control.Contrast(contrast);
        control.Balance(balance);
        control.Update();
    }
    // One source of truth with the legacy IRender::setGamma()/updateGamma() console path.
    ColorGrading GetColorGrading() const override { return RImplementation.GetGammaControl().Settings(); }

    RenderHandle CreateBuffer(RenderBufferKind kind, uint32_t size_bytes, const void* initial_data) override
    {
        if (size_bytes == 0)
            return INVALID_RENDER_HANDLE;
        GLuint id = 0;
        glGenBuffers(1, &id);
        if (!id)
            return INVALID_RENDER_HANDLE;
        const GLenum target = ToGLTarget(kind);
        glBindBuffer(target, id);
        glBufferData(target, size_bytes, initial_data, GL_DYNAMIC_DRAW);
        glBindBuffer(target, 0);
        m_buffers.emplace(id, BufferRecord{target, size_bytes});
        return id;
    }

    bool UpdateBuffer(RenderHandle buffer, uint32_t offset, uint32_t size_bytes, const void* data) override
    {
        const auto it = m_buffers.find(buffer);
        if (it == m_buffers.end() || !data || offset > it->second.size || size_bytes > it->second.size - offset)
            return false;
        glBindBuffer(it->second.target, buffer);
        glBufferSubData(it->second.target, offset, size_bytes, data);
        glBindBuffer(it->second.target, 0);
        return true;
    }

    void DestroyBuffer(RenderHandle buffer) override
    {
        if (m_buffers.erase(buffer))
        {
            const GLuint id = buffer;
            glDeleteBuffers(1, &id);
        }
    }

    RenderHandle CreateTexture(const RenderTextureDesc& desc) override { return CreateImage(desc, false); }
    void DestroyTexture(RenderHandle texture) override { DestroyImage(texture); }
    RenderHandle CreateRenderTarget(const RenderTextureDesc& desc) override { return CreateImage(desc, true); }
    void DestroyRenderTarget(RenderHandle target) override { DestroyImage(target); }

    std::unique_ptr<IImGuiRender> CreateImGuiRender() override { return std::make_unique<dxImGuiRender>(); }

    RenderDebugSnapshot GetDebugSnapshot() const override
    {
        RenderDebugSnapshot snapshot;
        if (!IsCreated())
            return snapshot;
        const auto& stat = RCache.stat.render;
        snapshot.draw_calls = stat.calls;
        snapshot.vertices = stat.verts;
        snapshot.polygons = stat.polys;

        GLint value = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &value);
        snapshot.vao = static_cast<uint32_t>(value);
        glGetIntegerv(GL_CURRENT_PROGRAM, &value);
        snapshot.program = static_cast<uint32_t>(value);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &value);
        snapshot.draw_fbo = static_cast<uint32_t>(value);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &value);
        snapshot.read_fbo = static_cast<uint32_t>(value);
        return snapshot;
    }

    GLErrorRing* GetGLErrorRing() noexcept override { return &::xray::render::GetGLErrorRing(); }
    RenderDebugToggles* GetDebugToggles() noexcept override { return &::xray::render::GetRenderDebugToggles(); }

    void EnumerateDebugRenderTargets(std::vector<RenderTargetDebugInfo>& out) const override
    {
        out.clear();
        if (!IsCreated() || !RImplementation.Resources)
            return;
        for (const auto& [name, rt] : RImplementation.Resources->GetRenderTargets())
        {
            // ImGui::Image samples GL_TEXTURE_2D only: multisample / array targets are skipped.
            if (!rt || rt->target != GL_TEXTURE_2D)
                continue;
            RenderTargetDebugInfo info;
            info.name = name;
            info.width = rt->dwWidth;
            info.height = rt->dwHeight;
            info.color_texture = rt->pRT;
            info.depth_texture = rt->pZRT;
            info.has_color = rt->pRT != 0;
            info.has_depth = rt->pZRT != 0;
            out.push_back(std::move(info));
        }
    }

private:
    struct BufferRecord
    {
        GLenum target{};
        uint32_t size{};
    };

    RenderHandle CreateImage(const RenderTextureDesc& desc, bool render_target)
    {
        if (desc.width == 0 || desc.height == 0 || desc.mip_levels == 0)
            return INVALID_RENDER_HANDLE;
        GLint internal_format;
        GLenum data_format, type;
        ToGLFormat(desc.format, internal_format, data_format, type);

        GLImage image;
        glGenTextures(1, &image.texture);
        if (!image.texture)
            return INVALID_RENDER_HANDLE;
        glBindTexture(GL_TEXTURE_2D, image.texture);
        glTexImage2D(GL_TEXTURE_2D, 0, internal_format, GLsizei(desc.width), GLsizei(desc.height), 0, data_format, type,
                     nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, GLint(desc.mip_levels - 1));
        glBindTexture(GL_TEXTURE_2D, 0);

        if (render_target)
        {
            glGenFramebuffers(1, &image.framebuffer);
            glBindFramebuffer(GL_FRAMEBUFFER, image.framebuffer);
            const GLenum attachment =
                desc.format == RenderFormat::Depth24Stencil8 ? GL_DEPTH_STENCIL_ATTACHMENT : GL_COLOR_ATTACHMENT0;
            glFramebufferTexture2D(GL_FRAMEBUFFER, attachment, GL_TEXTURE_2D, image.texture, 0);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }
        m_images.emplace(image.texture, image);
        return image.texture;
    }

    void DestroyImage(RenderHandle handle)
    {
        const auto it = m_images.find(handle);
        if (it == m_images.end())
            return;
        if (it->second.framebuffer)
            glDeleteFramebuffers(1, &it->second.framebuffer);
        glDeleteTextures(1, &it->second.texture);
        m_images.erase(it);
    }

    void ReleaseResources()
    {
        while (!m_buffers.empty())
            DestroyBuffer(m_buffers.begin()->first);
        while (!m_images.empty())
            DestroyImage(m_images.begin()->first);
    }

    SDL_Window* m_window{};
    std::unordered_map<RenderHandle, BufferRecord> m_buffers;
    std::unordered_map<RenderHandle, GLImage> m_images;
};

IRenderBackend& GetRenderBackendGL()
{
    static RenderBackendGL s_backend;
    return s_backend;
}
} // namespace xray::render::RENDER_NAMESPACE
