#include "render/IRenderFrontend.hpp"

namespace xray::render
{
namespace
{
class RenderFrontend final : public IRenderFrontend
{
public:
    void BindBackend(IRenderBackend* backend) noexcept override { m_backend = backend; }
    IRenderBackend* GetBackend() const noexcept override { return m_backend; }

    void TickFrame() override
    {
        ++m_ticked_frames;
        if (m_backend && m_backend->IsCreated())
            m_backend->OnFrame();
    }
    uint64_t GetTickedFrames() const noexcept override { return m_ticked_frames; }

    void SetSceneView(const RenderSceneView& view) override { m_view = view; }
    const RenderSceneView& GetSceneView() const noexcept override { return m_view; }
    void SetEnvFrame(const RenderEnvFrame& env) override { m_env = env; }
    const RenderEnvFrame& GetEnvFrame() const noexcept override { return m_env; }

    void SetConsoleSink(IRenderConsoleSink* sink) noexcept override { m_console = sink; }
    IRenderConsoleSink* GetConsoleSink() const noexcept override { return m_console; }
    void SetShaderScriptRegistrar(IShaderScriptRegistrar* registrar) noexcept override { m_scripts = registrar; }
    IShaderScriptRegistrar* GetShaderScriptRegistrar() const noexcept override { return m_scripts; }

private:
    IRenderBackend* m_backend{};
    IRenderConsoleSink* m_console{};
    IShaderScriptRegistrar* m_scripts{};
    RenderSceneView m_view{};
    RenderEnvFrame m_env{};
    uint64_t m_ticked_frames{};
};
} // namespace

std::unique_ptr<IRenderFrontend> CreateRenderFrontend()
{
    return std::make_unique<RenderFrontend>();
}
} // namespace xray::render
