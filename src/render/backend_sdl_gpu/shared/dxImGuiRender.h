#pragma once

#include "Include/xrRender/ImGuiRender.h"

namespace xray::render::RENDER_NAMESPACE
{
class dxImGuiRender final : public IImGuiRender
{
    void SetState(ImDrawData* data);
    bool m_reinit_after_reset{false};
    bool m_frame_prepared{false};

public:
    void Copy(IImGuiRender& _in) override;

    void Frame() override;
    void Render(ImDrawData* data) override;

    void OnDeviceCreate(ImGuiContext* context) override;
    void OnDeviceDestroy() override;
    void OnDeviceResetBegin() override;
    void OnDeviceResetEnd() override;
};

#if defined(USE_SDL_GPU)
// Regression check: verifies dxImGuiRender device reset recreates ImGui_ImplSDLGPU3_Data so post-reset font atlas
// upload allocates a valid TexTransferBuffer instead of mapping nullptr.
[[nodiscard]] bool VerifyImGuiDeviceReset();
#endif
} // namespace xray::render::RENDER_NAMESPACE
