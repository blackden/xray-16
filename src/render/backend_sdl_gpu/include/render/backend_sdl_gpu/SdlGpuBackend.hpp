#pragma once

// L2 `render` / backend_sdl_gpu (M5.A-7 #103, ADR-0006):
// Native SDL_GPU implementation of `IRenderBackend` (`renderer_sdl_gpu`).

#include "render/IRenderBackend.hpp"
#include "render/RenderBackendSdlGpu.hpp"
#include "render/backend_sdl_gpu/SdlGpuCommandTape.hpp"
#include "render/backend_sdl_gpu/SdlGpuDevice.hpp"
#include "render/backend_sdl_gpu/SdlGpuPsoCache.hpp"
#include "render/backend_sdl_gpu/SdlGpuShaderCache.hpp"
#include "Include/xrRender/RainRender.h"
#include "math/_plane.h"

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xray::render
{
class RenderBackendSdlGpu final : public IRenderBackend
{
public:
    RenderBackendSdlGpu() = default;
    ~RenderBackendSdlGpu() override;

    RenderBackendKind GetKind() const noexcept override { return RenderBackendKind::SdlGpu; }
    const char* GetName() const noexcept override { return RENDERER_SDL_GPU_MODE; }

    bool Create(const RenderInitDesc& desc) override;
    void Destroy() override;
    bool Reset(uint32_t width, uint32_t height) override;
    bool IsCreated() const noexcept override { return m_hw.IsCreated(); }
    DeviceState GetDeviceState() const override { return m_hw.GetDeviceState(); }
    bool ValidateContextAfterWake() override { return m_hw.ValidateContextAfterWake(); }
    void OnAppActivate() override { m_hw.OnAppActivate(); }
    void OnAppDeactivate() override { m_hw.OnAppDeactivate(); }
    void UpdateSwapchainPresentMode();

    bool BeginFrame() override;
    void EndFrame() override;
    void Present(uint32_t src_width, uint32_t src_height) override;
    void Clear(const RenderClearDesc& desc) override;
    void OnFrame() override;

    void SetColorGrading(float gamma, float brightness, float contrast, const Fcolor& balance) override;
    ColorGrading GetColorGrading() const override { return m_grading; }

    RenderHandle CreateBuffer(RenderBufferKind kind, uint32_t size_bytes, const void* initial_data) override;
    bool UpdateBuffer(RenderHandle buffer, uint32_t offset, uint32_t size_bytes, const void* data) override;
    void DestroyBuffer(RenderHandle buffer) override;

    RenderHandle CreateTexture(const RenderTextureDesc& desc) override;
    void DestroyTexture(RenderHandle texture) override;
    RenderHandle CreateRenderTarget(const RenderTextureDesc& desc) override;
    void DestroyRenderTarget(RenderHandle target) override;

    std::unique_ptr<IImGuiRender> CreateImGuiRender() override;

    [[nodiscard]] bool SupportsShaderHotReload() const noexcept override { return true; }
    bool RequestShaderReload() override;

    // Extended SDL_GPU backend accessors (tests and M5.A-7 command tape)
    [[nodiscard]] SdlGpuHW& GetHW() noexcept { return m_hw; }
    [[nodiscard]] const SdlGpuHW& GetHW() const noexcept { return m_hw; }
    [[nodiscard]] SDL_GPUDevice* GetDevice() const noexcept { return m_hw.GpuDevice(); }
    [[nodiscard]] SDL_GPUCommandBuffer* CurrentCommandBuffer() const noexcept { return m_frame_cmd; }

    [[nodiscard]] SdlGpuCommandTape& CommandTape() noexcept { return m_tape; }
    [[nodiscard]] const SdlGpuCommandTape& CommandTape() const noexcept { return m_tape; }
    [[nodiscard]] SdlGpuShaderCache& ShaderCache() noexcept { return m_shader_cache; }
    [[nodiscard]] const SdlGpuShaderCache& ShaderCache() const noexcept { return m_shader_cache; }
    [[nodiscard]] SdlGpuPsoCache& PsoCache() noexcept { return m_pso_cache; }
    [[nodiscard]] const SdlGpuPsoCache& PsoCache() const noexcept { return m_pso_cache; }

    [[nodiscard]] RenderHandle BackbufferColorTarget() const noexcept { return m_backbuffer_color; }
    [[nodiscard]] RenderHandle BackbufferDepthTarget() const noexcept { return m_backbuffer_depth; }
    [[nodiscard]] uint32_t Width() const noexcept { return m_width; }
    [[nodiscard]] uint32_t Height() const noexcept { return m_height; }

    [[nodiscard]] SDL_GPUTexture* GetGPUTexture(RenderHandle handle,
                                                SDL_GPUTextureFormat* out_format = nullptr) const noexcept;
    [[nodiscard]] SDL_GPUBuffer* GetGPUBuffer(RenderHandle handle, uint32_t* out_size = nullptr) const noexcept;
    [[nodiscard]] const void* GetConstantBufferData(RenderHandle handle, uint32_t* out_size = nullptr) const noexcept;

    bool UploadTexture2D(RenderHandle texture, uint32_t width, uint32_t height, const void* rgba_pixels,
                         uint32_t byte_size);

    [[nodiscard]] SDL_GPUSampler* CreateSampler(const SDL_GPUSamplerCreateInfo& info, const char* debug_name = nullptr);
    void DestroySampler(SDL_GPUSampler* sampler);

    bool ReadbackFrame(RenderHandle target, uint32_t width, uint32_t height, std::vector<uint8_t>& out_rgba) const;
    bool ReadbackFrame(uint32_t& out_width, uint32_t& out_height, std::vector<uint8_t>& out_rgba) const;

private:
    struct BufferRecord
    {
        RenderBufferKind kind{RenderBufferKind::Vertex};
        uint32_t size{};
        SDL_GPUBuffer* gpu_buffer{};
        std::vector<uint8_t> constant_data;
    };

    struct ImageRecord
    {
        SDL_GPUTexture* gpu_texture{};
        SDL_GPUTextureFormat format{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM};
        uint32_t width{};
        uint32_t height{};
        uint32_t mip_levels{1};
        bool render_target{};
    };

    RenderHandle NextHandle() noexcept;
    RenderHandle CreateImage(const RenderTextureDesc& desc, bool render_target);
    void DestroyImage(RenderHandle handle);
    bool CreateBackbufferTargets(uint32_t width, uint32_t height);
    void DestroyBackbufferTargets();
    void ReleaseAllResources();

    SdlGpuHW m_hw;
    SdlGpuCommandTape m_tape;
    SdlGpuShaderCache m_shader_cache;
    SdlGpuPsoCache m_pso_cache;

    uint32_t m_width{};
    uint32_t m_height{};
    bool m_vsync{true};
    bool m_in_frame{};
    SDL_GPUCommandBuffer* m_frame_cmd{};

    RenderHandle m_next_handle{INVALID_RENDER_HANDLE};
    RenderHandle m_backbuffer_color{INVALID_RENDER_HANDLE};
    RenderHandle m_backbuffer_depth{INVALID_RENDER_HANDLE};

    ColorGrading m_grading{};
    uint64_t m_ticks{};
    uint64_t m_presented_frames{};

    std::unordered_map<RenderHandle, BufferRecord> m_buffers;
    std::unordered_map<RenderHandle, ImageRecord> m_images;
    std::unordered_set<SDL_GPUSampler*> m_samplers;
};

[[nodiscard]] std::unique_ptr<IRenderBackend> CreateSdlGpuRenderBackend();

namespace render_sdlgpu
{
[[nodiscard]] IRenderBackend& GetModuleRenderBackendSdlGpu();
// Regression check: verifies SDeclaration/ShaderElement/CBlender_Compile member alignment (UBSan).
[[nodiscard]] bool VerifyResourceMemberAlignment();
// Regression check: verifies shared R_constant_table* refreshes screen_res across RT size switches.
[[nodiscard]] bool VerifyScreenResRefreshOnRtSwitch();
// Regression check: verifies pos_decompression_params and m_texgen/mVPTexgen preserve bottom-up GL parity.
[[nodiscard]] bool VerifyPosDecompressParamsAndTexgenParity();
// Regression check: verifies Reset() ctable invalidation prevents UAF and SdlGpuState::Apply(cmd_list) isolates ctxs.
[[nodiscard]] bool VerifyResetCtableInvalidationAndMultiContextState();
// Regression check: verifies interior unbound texture slots are cleared and attachment feedback/type mismatches are
// blocked.
[[nodiscard]] bool VerifyTextureSlotHygieneAndFeedbackGuard();
// Regression check: verifies SM_FOR_GAMESAVE 128x128 RGBA8 DDS thumbnail encoding, flip_y, alpha=255, and gli load.
[[nodiscard]] bool VerifyGameSaveDdsThumbnailTest();
// Regression check: verifies deferred sector_id propagation to shadowed point-light omniparts and build_subspace
// bounds.
[[nodiscard]] bool VerifyDeferredLightSectorAndSubspaceBounds();
// Regression check: verifies BufferUtils atomic AddRef/Release refcounting under multi-thread contention.
[[nodiscard]] bool VerifyBufferUtilsAtomicRefcounting();
// Regression check: verifies dsgraph cmp_pass/cmp_ssa Strict Weak Ordering (libstdc++-10 unguarded partition).
[[nodiscard]] bool VerifyDsgraphPassSortStrictWeakOrdering();
// Computes the rain shadowmap bounding-sphere radius matching render_rain::calculate()
// (`aspect_h_over_w` = height / width, e.g. 9.0f / 16.0f = 0.5625f).
[[nodiscard]] float ComputeRainBoundingSphereRadius(float fov_deg, float aspect_h_over_w, float rain_far) noexcept;
// Regression check: verifies CBackend cull-mode override preservation and render_rain stationary/cvar invalidation.
[[nodiscard]] bool VerifyRainCullOverrideAndStationaryInit();
// Test helpers for orthographic [0, +1] Z clip-space and rain drop wrap/overshoot invariants.
void ComputeOrthoOffCenterLHForTest(Fmatrix& out, float l, float r, float b, float t, float zn, float zf);
bool StepRainDropForTest(RainState& owner, RainState::Item& one, const Fvector& vEye, const Fplane& src_plane,
                         u32 dwTimeGlobal, float dt, float source_radius, float source_offset, float max_distance);
} // namespace render_sdlgpu
} // namespace xray::render
