#include "stdafx.h"

#include "dxImGuiRender.h"

#if defined(USE_OGL)
#include <backends/imgui_impl_opengl3.h>
#elif defined(USE_SDL_GPU)
#include <backends/imgui_impl_sdlgpu3.h>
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
    if (HW.GetGpuDevice())
        ImGui_ImplSDLGPU3_NewFrame();
#endif
}

void dxImGuiRender::Render(ImDrawData* data)
{
#if defined(USE_OGL)
    ImGui_ImplOpenGL3_RenderDrawData(data);
#elif defined(USE_SDL_GPU)
    HW.QueueImGuiDrawData(data);
#endif
}

void dxImGuiRender::OnDeviceCreate(ImGuiContext* context)
{
    ImGui::SetAllocatorFunctions([](size_t size, void* /*user_data*/) { return xr_malloc(size); },
                                 [](void* ptr, void* /*user_data*/) { xr_free(ptr); });
    ImGui::SetCurrentContext(context);

    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = "xrRender";

#if defined(USE_OGL)
    ImGui_ImplOpenGL3_Init();
#elif defined(USE_SDL_GPU)
    HW.InitImGui();
#endif
}
void dxImGuiRender::OnDeviceDestroy()
{
#if defined(USE_OGL)
    ImGui_ImplOpenGL3_Shutdown();
#elif defined(USE_SDL_GPU)
    HW.ShutdownImGui();
#endif
}

void dxImGuiRender::OnDeviceResetBegin()
{
#if defined(USE_OGL)
    ImGui_ImplOpenGL3_DestroyDeviceObjects();
#elif defined(USE_SDL_GPU)
    if (HW.IsImGuiInitialized() && HW.GetGpuDevice())
        ImGui_ImplSDLGPU3_DestroyDeviceObjects();
#endif
}

void dxImGuiRender::OnDeviceResetEnd()
{
#if defined(USE_OGL)
    ImGui_ImplOpenGL3_CreateDeviceObjects();
#elif defined(USE_SDL_GPU)
    if (HW.IsImGuiInitialized() && HW.GetGpuDevice())
        ImGui_ImplSDLGPU3_CreateDeviceObjects();
#endif
}
} // namespace xray::render::RENDER_NAMESPACE
