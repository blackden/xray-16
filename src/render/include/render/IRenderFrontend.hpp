#pragma once

// L2 `render` (M3.3 #35, ADR-0003): API-independent render orchestration. L3 (`engine`) owns one
// frontend, binds the backend of the selected renderer module and feeds it per-frame data through
// the narrow structs in RenderTypes.hpp. The frontend never includes `xrEngine/*`.

#include "render/IRenderBackend.hpp"

#include <memory>

namespace xray::render
{
class XR_NOVTABLE IRenderFrontend
{
public:
    virtual ~IRenderFrontend() = default;

    // Non-owning; nullptr unbinds. The backend must outlive the binding.
    virtual void BindBackend(IRenderBackend* backend) noexcept = 0;
    [[nodiscard]] virtual IRenderBackend* GetBackend() const noexcept = 0;

    // Called by L3 exactly once per frame: CEngine::OnFrame(), the top regular Device.seqFrame
    // slot (the one the old renderer `pureFrame` registration had). Forwards to
    // IRenderBackend::OnFrame() while the bound backend is created.
    virtual void TickFrame() = 0;
    [[nodiscard]] virtual uint64_t GetTickedFrames() const noexcept = 0;

    virtual void SetSceneView(const RenderSceneView& view) = 0;
    [[nodiscard]] virtual const RenderSceneView& GetSceneView() const noexcept = 0;
    virtual void SetEnvFrame(const RenderEnvFrame& env) = 0;
    [[nodiscard]] virtual const RenderEnvFrame& GetEnvFrame() const noexcept = 0;

    // Non-owning L3 services; nullptr clears.
    virtual void SetConsoleSink(IRenderConsoleSink* sink) noexcept = 0;
    [[nodiscard]] virtual IRenderConsoleSink* GetConsoleSink() const noexcept = 0;
    virtual void SetShaderScriptRegistrar(IShaderScriptRegistrar* registrar) noexcept = 0;
    [[nodiscard]] virtual IShaderScriptRegistrar* GetShaderScriptRegistrar() const noexcept = 0;
};

[[nodiscard]] std::unique_ptr<IRenderFrontend> CreateRenderFrontend();
} // namespace xray::render
