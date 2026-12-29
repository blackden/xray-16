#include "stdafx.h"

#include "dxImGuiRender.h"

#if defined(USE_OGL)
#include <backends/imgui_impl_opengl3.h>
#elif defined(USE_SDL_GPU)
#include <backends/imgui_impl_sdlgpu3.h>
#include <cstring>
#endif

namespace xray::render::RENDER_NAMESPACE
{
void dxImGuiRender::Copy(IImGuiRender& _in)
{
    *this = *dynamic_cast<dxImGuiRender*>(&_in);
}

void dxImGuiRender::SetState(ImDrawData* data)
{
    RCache.SetViewport({0.f, 0.f, data->DisplaySize.x, data->DisplaySize.y, 0.f, 1.f});

    // Setup shader and vertex buffers
    /*unsigned int stride = sizeof(ImDrawVert);
    unsigned int offset = 0;
    ctx->IASetInputLayout(bd->pInputLayout);
    ctx->IASetVertexBuffers(0, 1, &bd->pVB, &stride, &offset);
    ctx->IASetIndexBuffer(bd->pIB, sizeof(ImDrawIdx) == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(bd->pVertexShader, nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &bd->pVertexConstantBuffer);
    ctx->PSSetShader(bd->pPixelShader, nullptr, 0);
    ctx->PSSetSamplers(0, 1, &bd->pFontSampler);
    ctx->GSSetShader(nullptr, nullptr, 0);
    ctx->HSSetShader(nullptr, nullptr, 0); // In theory we should backup and restore this as well.. very infrequently
    used.. ctx->DSSetShader(nullptr, nullptr, 0); // In theory we should backup and restore this as well.. very
    infrequently used.. ctx->CSSetShader(nullptr, nullptr, 0); // In theory we should backup and restore this as well..
    very infrequently used..

    // Setup blend state
    const float blend_factor[4] = { 0.f, 0.f, 0.f, 0.f };
    ctx->OMSetBlendState(bd->pBlendState, blend_factor, 0xffffffff);
    ctx->OMSetDepthStencilState(bd->pDepthStencilState, 0);
    ctx->RSSetState(bd->pRasterizerState);*/
}

void dxImGuiRender::Frame()
{
#if defined(USE_OGL)
    ImGui_ImplOpenGL3_NewFrame();
#elif defined(USE_SDL_GPU)
    if (HW.IsImGuiInitialized() && HW.GetGpuDevice())
    {
        ImGui_ImplSDLGPU3_NewFrame();
        m_frame_prepared = true;
        HW.MarkImGuiFrameReady();
    }
    else
    {
        m_frame_prepared = false;
    }
#endif
}

void dxImGuiRender::Render(ImDrawData* data)
{
#if defined(USE_OGL)
    ImGui_ImplOpenGL3_RenderDrawData(data);
#elif defined(USE_SDL_GPU)
    if (m_frame_prepared && HW.IsImGuiInitialized())
        HW.QueueImGuiDrawData(data);
#endif
}

void dxImGuiRender::OnDeviceCreate(ImGuiContext* context)
{
    ImGui::SetAllocatorFunctions([](size_t size, void* /*user_data*/) { return xr_malloc(size); },
                                 [](void* ptr, void* /*user_data*/) { xr_free(ptr); });
    ImGui::SetCurrentContext(context);
    m_reinit_after_reset = false;
    m_frame_prepared = false;

#if defined(USE_OGL)
    ImGui_ImplOpenGL3_Init();
#elif defined(USE_SDL_GPU)
    HW.InitImGui();
#endif

    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = "xrRender";
}
void dxImGuiRender::OnDeviceDestroy()
{
    m_reinit_after_reset = false;
    m_frame_prepared = false;
#if defined(USE_OGL)
    ImGui_ImplOpenGL3_Shutdown();
#elif defined(USE_SDL_GPU)
    HW.ShutdownImGui();
#endif
}

void dxImGuiRender::OnDeviceResetBegin()
{
    m_frame_prepared = false;
#if defined(USE_OGL)
    ImGui_ImplOpenGL3_DestroyDeviceObjects();
#elif defined(USE_SDL_GPU)
    if (HW.IsImGuiInitialized() && HW.GetGpuDevice())
    {
        // Upstream imgui_impl_sdlgpu3::DestroyDeviceObjects() nulls TexTransferBuffer without zeroing
        // TexTransferBufferSize; full Shutdown/Init recreates backend state cleanly without forking Externals/imgui.
        SDL_WaitForGPUIdle(HW.GetGpuDevice());
        HW.ShutdownImGui();
        m_reinit_after_reset = true;
    }
#endif
}

void dxImGuiRender::OnDeviceResetEnd()
{
    m_frame_prepared = false;
#if defined(USE_OGL)
    ImGui_ImplOpenGL3_CreateDeviceObjects();
#elif defined(USE_SDL_GPU)
    if (m_reinit_after_reset && HW.GetGpuDevice())
    {
        m_reinit_after_reset = false;
        HW.InitImGui();
        if (ImGui::GetCurrentContext())
            ImGui::GetIO().BackendRendererName = "xrRender";
    }
#endif
}

#if defined(USE_SDL_GPU)
bool VerifyImGuiDeviceReset()
{
    if (HW.IsCreated())
        return false;

    ImGuiMemAllocFunc prev_alloc = nullptr;
    ImGuiMemFreeFunc prev_free = nullptr;
    void* prev_user_data = nullptr;
    ImGui::GetAllocatorFunctions(&prev_alloc, &prev_free, &prev_user_data);
    ImGuiContext* const prev_ctx = ImGui::GetCurrentContext();

    bool hw_created = false;
    bool imgui_created = false;
    ImGuiContext* ctx = nullptr;
    dxImGuiRender imgui_render;

    auto cleanup = [&]()
    {
        if (imgui_created)
        {
            if (ctx)
                ImGui::SetCurrentContext(ctx);
            imgui_render.OnDeviceDestroy();
            imgui_created = false;
        }
        if (ctx)
        {
            ImGui::DestroyContext(ctx);
            ctx = nullptr;
        }
        ImGui::SetCurrentContext(prev_ctx);
        if (prev_alloc && prev_free)
            ImGui::SetAllocatorFunctions(prev_alloc, prev_free, prev_user_data);
        if (hw_created)
        {
            HW.DestroyDevice();
            hw_created = false;
        }
    };

    struct ScopeGuard
    {
        decltype(cleanup)& fn;
        ~ScopeGuard() { fn(); }
    } guard{cleanup};

    if (!HW.CreateDevice(nullptr, false))
        return false;
    hw_created = true;

    // Match DevToolsHost/dxImGuiRender allocator setup before CreateContext so DestroyContext frees with xr_free.
    ImGui::SetAllocatorFunctions([](size_t size, void* /*user_data*/) { return xr_malloc(size); },
                                 [](void* ptr, void* /*user_data*/) { xr_free(ptr); });
    ctx = ImGui::CreateContext();
    if (!ctx)
        return false;
    ImGui::SetCurrentContext(ctx);

    ImGuiIO& init_io = ImGui::GetIO();
    init_io.IniFilename = nullptr;
    init_io.LogFilename = nullptr;

    imgui_render.OnDeviceCreate(ctx);
    imgui_created = true;
    if (!HW.IsImGuiInitialized())
        return false;
    if (!init_io.BackendRendererName || std::strcmp(init_io.BackendRendererName, "xrRender") != 0)
        return false;

    auto render_and_prepare = [&](const char* label) -> bool
    {
        ImGui::SetCurrentContext(ctx);
        imgui_render.Frame();

        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(320.0f, 240.0f);
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        io.DeltaTime = 1.0f / 60.0f;

        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(8.0f, 8.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(240.0f, 80.0f), ImGuiCond_Always);
        if (ImGui::Begin(label))
            ImGui::TextUnformatted(label);
        ImGui::End();
        ImGui::Render();

        ImDrawData* draw_data = ImGui::GetDrawData();
        if (!draw_data || draw_data->TotalVtxCount <= 0 || draw_data->TotalIdxCount <= 0)
            return false;

        SDL_GPUDevice* dev = HW.GetGpuDevice();
        if (!dev)
            return false;

        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
        if (!cmd)
            return false;

        ImGui_ImplSDLGPU3_PrepareDrawData(draw_data, cmd);
        if (!SDL_SubmitGPUCommandBuffer(cmd))
            return false;
        SDL_WaitForGPUIdle(dev);

        if (!draw_data->Textures || draw_data->Textures->Size <= 0)
            return false;

        bool has_ready_texture = false;
        for (ImTextureData* tex : *draw_data->Textures)
        {
            if (!tex)
                continue;
            if (tex->Status != ImTextureStatus_OK || tex->GetTexID() == ImTextureID_Invalid)
                return false;
            has_ready_texture = true;
        }
        return has_ready_texture;
    };

    // Frame 1: initial font atlas upload (populates TexTransferBuffer and TexTransferBufferSize > 0).
    if (!render_and_prepare("ImGuiResetFrame1"))
        return false;

    // Simulate mid-session CRenderDevice::Reset().
    ImGui::SetCurrentContext(ctx);
    imgui_render.OnDeviceResetBegin();
    if (HW.IsImGuiInitialized())
        return false;
    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures)
    {
        if (tex && tex->RefCount == 1 && tex->GetTexID() != ImTextureID_Invalid)
            return false;
    }

    imgui_render.OnDeviceResetEnd();
    if (!HW.IsImGuiInitialized())
        return false;
    if (!ImGui::GetIO().BackendRendererName || std::strcmp(ImGui::GetIO().BackendRendererName, "xrRender") != 0)
        return false;

    // Frame 2: post-reset font atlas WantCreate upload must allocate a fresh TexTransferBuffer without SIGSEGV.
    if (!render_and_prepare("ImGuiResetFrame2"))
        return false;

    // Back-to-back reset without an intervening frame + redundant OnDeviceResetEnd no-op check, then Frame 3.
    ImGui::SetCurrentContext(ctx);
    imgui_render.OnDeviceResetBegin();
    imgui_render.OnDeviceResetEnd();
    imgui_render.OnDeviceResetBegin();
    imgui_render.OnDeviceResetEnd();
    imgui_render.OnDeviceResetEnd();
    if (!HW.IsImGuiInitialized())
        return false;
    if (!render_and_prepare("ImGuiResetFrame3"))
        return false;

    auto begin_frame_ui = [&](const char* label)
    {
        ImGui::SetCurrentContext(ctx);
        imgui_render.Frame();

        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(320.0f, 240.0f);
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        io.DeltaTime = 1.0f / 60.0f;

        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(8.0f, 8.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(240.0f, 80.0f), ImGuiCond_Always);
        if (ImGui::Begin(label))
            ImGui::TextUnformatted(label);
        ImGui::End();
    };

    // Flush any dummy-texture uploads queued during CreateDevice before exercising Tape().BeginFrame() / Present().
    HW.Present();

    // Path A: real FrameMove() order — Frame() -> NewFrame() -> CRenderDevice::Reset() BEFORE ImGui::Render().
    begin_frame_ui("ImGuiResetPathA");
    if (!HW.IsImGuiFrameReady())
        return false;

    imgui_render.OnDeviceResetBegin();
    HW.Reset();
    imgui_render.OnDeviceResetEnd();
    if (!HW.IsImGuiInitialized() || HW.IsImGuiFrameReady() || HW.HasQueuedImGuiDrawData())
        return false;

    ImGui::Render();
    ImDrawData* stale_a = ImGui::GetDrawData();
    if (!stale_a || !stale_a->Valid || stale_a->TotalVtxCount <= 0)
        return false;

    // Queuing must be suppressed by dxImGuiRender::Render() and rejected by CHW::QueueImGuiDrawData().
    imgui_render.Render(stale_a);
    if (HW.HasQueuedImGuiDrawData())
        return false;
    HW.QueueImGuiDrawData(stale_a);
    if (HW.HasQueuedImGuiDrawData())
        return false;

    HW.Tape().BeginFrame();
    HW.Present();
    HW.Tape().BeginFrame();
    if (!HW.Tape().Flush(nullptr, false, nullptr, 0, 0, stale_a))
        return false;

    if (!render_and_prepare("ImGuiResetPathANextFrame"))
        return false;

    // Path B: mid-frame reset AFTER ImGui::Render() and queuing, before Present().
    begin_frame_ui("ImGuiResetPathB");
    ImGui::Render();
    ImDrawData* stale_b = ImGui::GetDrawData();
    if (!stale_b || !stale_b->Valid || stale_b->TotalVtxCount <= 0)
        return false;

    imgui_render.Render(stale_b);
    if (!HW.HasQueuedImGuiDrawData())
        return false;

    imgui_render.OnDeviceResetBegin();
    HW.Reset();
    imgui_render.OnDeviceResetEnd();
    if (!HW.IsImGuiInitialized() || HW.IsImGuiFrameReady() || HW.HasQueuedImGuiDrawData())
        return false;

    HW.QueueImGuiDrawData(stale_b);
    if (HW.HasQueuedImGuiDrawData())
        return false;

    HW.Tape().BeginFrame();
    HW.Present();
    HW.Tape().BeginFrame();
    if (!HW.Tape().Flush(nullptr, false, nullptr, 0, 0, stale_b))
        return false;

    if (!render_and_prepare("ImGuiResetPathBNextFrame"))
        return false;

    cleanup();
    return !HW.IsImGuiInitialized() && !HW.IsCreated();
}
#endif
} // namespace xray::render::RENDER_NAMESPACE
