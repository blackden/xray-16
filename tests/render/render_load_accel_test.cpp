// CTest `render_load_accel` (Wave 3 #173, M2-render):
// Verifies:
// - Test A (ParallelDdsAndBatchedUpload): two-stage parallel CPU DDS decode + batched SDL_GPU upload
//   across >1 wave (64-texture waves), compressed .db archive, DXT1/RGBA8/A8/BGRA8/BGR8, reduce_lod,
//   RenderLoadStats counters, and exact GPU texel readback;
// - Test B (MultiChunkUploadBatch): SdlGpuCommandTape BeginUploadBatch/EndUploadBatch across >64 MiB
//   chunks, single upload >64 MiB, 3-slot ring fence overlap, staging release, and GPU readback;
// - Test C (ShaderCacheTimingStats): ShaderCompiler cache_read_ns vs compile_ns and CHW/IRender stats;
// - Test D (ModelPoolParallelPrefetch): CModelPool::Prefetch() parallel .ogf VFS open/decompress +
//   batched VB/IB upload + GMLib dynamic material resolution.

#include "common/temp_dir.hpp"
#include "common/xr_test.hpp"

#include "xrCore/xrCore.h"

#include "Common/d3d9compat.hpp"
#include "core/Compression/rt_compressor.h"
#include "core/Threading/TaskManager.hpp"
#include "xrCore/Animation/Bone.hpp"
#include "xrCore/FMesh.hpp"
#include "xrCore/FS.h"
#include "xrCore/_obb.h"
#include "vfs/vfs.h"
#include "vfs/xr_ini.h"

#include "Include/xrRender/IRender.h"
#include "render/RenderBackendSdlGpu.hpp"
#include "render/RenderEngineHost.hpp"
#include "render/RendererModule.hpp"
#include "render/RenderTypes.hpp"
#include "render/backend_sdl_gpu/SdlGpuBackend.hpp"
#include "render/backend_sdl_gpu/SdlGpuCommandTape.hpp"
#include "render/shader_compiler/ShaderCompiler.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace xray::render;
using namespace xray::render::shader_compiler;

namespace xray::render::render_sdlgpu
{
[[nodiscard]] bool VerifyDeferredUploadAndReadback(const xr_vector<pcstr>& tex_names, pcstr readback_tex_name,
                                                   std::array<uint8_t, 4>& out_rgba, RenderLoadStats& out_stats);
[[nodiscard]] bool VerifyModelPoolParallelPrefetch(const xr_vector<pcstr>& expected_names, pcstr skeleton_name);
[[nodiscard]] bool VerifyWarmLevelRetention();
} // namespace xray::render::render_sdlgpu

namespace
{
void ensure_offscreen_video_hint()
{
#if !defined(XR_PLATFORM_APPLE)
    const char* display = std::getenv("DISPLAY");
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    const char* driver = std::getenv("SDL_VIDEODRIVER");
    if ((!display || !display[0]) && (!wayland || !wayland[0]) && (!driver || !driver[0]))
        setenv("SDL_VIDEODRIVER", "offscreen", 0);
#endif
}

void write_bytes(const fs::path& path, const std::string& data)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

void put_u16(std::string& out, u16 v)
{
    out.append(reinterpret_cast<const char*>(&v), sizeof(v));
}

void put_u32(std::string& out, u32 v)
{
    out.append(reinterpret_cast<const char*>(&v), sizeof(v));
}

void put_chunk(std::string& out, u32 id, const std::string& body)
{
    put_u32(out, id);
    put_u32(out, static_cast<u32>(body.size()));
    out += body;
}

struct ArchEntry
{
    std::string name;
    std::string data;
    bool compress = false;
};

std::string build_archive(const std::vector<ArchEntry>& entries, const char* header_ini)
{
    std::string out;
    if (header_ini)
        put_chunk(out, CFS_HeaderChunkID, header_ini);

    const size_t blob_start = out.size() + 8;
    std::string blob;
    std::string table;
    for (const ArchEntry& e : entries)
    {
        const u32 ptr = static_cast<u32>(blob_start + blob.size());
        std::string payload = e.data;
        if (e.compress && !e.data.empty())
        {
            const u32 worst = rtc_csize(static_cast<u32>(e.data.size()));
            std::string comp(worst, '\0');
            const size_t comp_sz = rtc_compress(comp.data(), comp.size(), e.data.data(), e.data.size());
            if (comp_sz > 0u && comp_sz < e.data.size())
            {
                comp.resize(comp_sz);
                payload = std::move(comp);
            }
        }
        blob += payload;
        put_u16(table, static_cast<u16>(e.name.size() + 4 * sizeof(u32)));
        put_u32(table, static_cast<u32>(e.data.size()));
        put_u32(table, static_cast<u32>(payload.size()));
        put_u32(table, 0);
        table += e.name;
        put_u32(table, ptr);
    }
    put_chunk(out, 0, blob);
    put_chunk(out, 1, table);
    return out;
}

enum class DdsKind
{
    RGBA8,
    BGRA8,
    A8,
    BGR8,
    DXT1,
    DXT3,
    DXT5,
    CubemapRGBA8,
};

std::string make_synthetic_dds(DdsKind kind, u32 width, u32 height, u32 mip_count, std::array<u8, 4> rgba)
{
    std::string dds;
    dds.reserve(128 + width * height * 4 * (kind == DdsKind::CubemapRGBA8 ? 12u : 2u));
    dds += "DDS ";
    put_u32(dds, 124u); // dwSize
    const bool compressed = (kind == DdsKind::DXT1 || kind == DdsKind::DXT3 || kind == DdsKind::DXT5);
    u32 flags = 0x1u | 0x2u | 0x4u | 0x1000u; // CAPS | HEIGHT | WIDTH | PIXELFORMAT
    if (mip_count > 1)
        flags |= 0x20000u;                 // MIPMAPCOUNT
    flags |= compressed ? 0x80000u : 0x8u; // LINEARSIZE vs PITCH
    put_u32(dds, flags);
    put_u32(dds, height);
    put_u32(dds, width);

    u32 pitch_or_linear = 0;
    if (kind == DdsKind::DXT1)
        pitch_or_linear = std::max(1u, width / 4u) * std::max(1u, height / 4u) * 8u;
    else if (kind == DdsKind::DXT3 || kind == DdsKind::DXT5)
        pitch_or_linear = std::max(1u, width / 4u) * std::max(1u, height / 4u) * 16u;
    else if (kind == DdsKind::A8)
        pitch_or_linear = width;
    else if (kind == DdsKind::BGR8)
        pitch_or_linear = width * 3u;
    else
        pitch_or_linear = width * 4u;
    put_u32(dds, pitch_or_linear);
    put_u32(dds, 1u); // dwDepth
    put_u32(dds, mip_count);
    for (int i = 0; i < 11; ++i)
        put_u32(dds, 0u); // dwReserved1[11]

    // DDS_PIXELFORMAT (32 bytes)
    put_u32(dds, 32u);
    if (kind == DdsKind::DXT1 || kind == DdsKind::DXT3 || kind == DdsKind::DXT5)
    {
        const u32 fourcc = (kind == DdsKind::DXT1)   ? 0x31545844u  // 'DXT1'
                           : (kind == DdsKind::DXT3) ? 0x33545844u  // 'DXT3'
                                                     : 0x35545844u; // 'DXT5'
        put_u32(dds, 0x4u);                                         // DDPF_FOURCC
        put_u32(dds, fourcc);
        put_u32(dds, 0u);
        put_u32(dds, 0u);
        put_u32(dds, 0u);
        put_u32(dds, 0u);
        put_u32(dds, 0u);
    }
    else if (kind == DdsKind::A8)
    {
        put_u32(dds, 0x2u); // DDPF_ALPHA
        put_u32(dds, 0u);
        put_u32(dds, 8u);
        put_u32(dds, 0u);
        put_u32(dds, 0u);
        put_u32(dds, 0u);
        put_u32(dds, 0x000000FFu);
    }
    else if (kind == DdsKind::BGR8)
    {
        put_u32(dds, 0x40u); // DDPF_RGB
        put_u32(dds, 0u);
        put_u32(dds, 24u);
        put_u32(dds, 0x00FF0000u);
        put_u32(dds, 0x0000FF00u);
        put_u32(dds, 0x000000FFu);
        put_u32(dds, 0u);
    }
    else if (kind == DdsKind::BGRA8)
    {
        put_u32(dds, 0x41u); // DDPF_RGB | DDPF_ALPHAPIXELS
        put_u32(dds, 0u);
        put_u32(dds, 32u);
        put_u32(dds, 0x00FF0000u);
        put_u32(dds, 0x0000FF00u);
        put_u32(dds, 0x000000FFu);
        put_u32(dds, 0xFF000000u);
    }
    else // RGBA8 / CubemapRGBA8
    {
        put_u32(dds, 0x41u); // DDPF_RGB | DDPF_ALPHAPIXELS
        put_u32(dds, 0u);
        put_u32(dds, 32u);
        put_u32(dds, 0x000000FFu);
        put_u32(dds, 0x0000FF00u);
        put_u32(dds, 0x00FF0000u);
        put_u32(dds, 0xFF000000u);
    }

    u32 caps = 0x1000u; // DDSCAPS_TEXTURE
    if (mip_count > 1)
        caps |= 0x400008u; // DDSCAPS_COMPLEX | DDSCAPS_MIPMAP
    if (kind == DdsKind::CubemapRGBA8)
        caps |= 0x8u; // DDSCAPS_COMPLEX
    put_u32(dds, caps);
    put_u32(dds, kind == DdsKind::CubemapRGBA8 ? 0xFE00u : 0u); // DDSCAPS2_CUBEMAP | ALLFACES
    put_u32(dds, 0u);
    put_u32(dds, 0u);
    put_u32(dds, 0u);

    const u32 faces = (kind == DdsKind::CubemapRGBA8) ? 6u : 1u;
    for (u32 face = 0; face < faces; ++face)
    {
        for (u32 mip = 0; mip < mip_count; ++mip)
        {
            const u32 mw = std::max(1u, width >> mip);
            const u32 mh = std::max(1u, height >> mip);
            if (kind == DdsKind::DXT1)
            {
                const u32 blocks_x = std::max(1u, (mw + 3u) / 4u);
                const u32 blocks_y = std::max(1u, (mh + 3u) / 4u);
                for (u32 b = 0; b < blocks_x * blocks_y; ++b)
                {
                    // Solid white 4x4 BC1 block (c0=0xFFFF, c1=0xFFFF, indices=0)
                    const u8 block[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00};
                    dds.append(reinterpret_cast<const char*>(block), 8);
                }
            }
            else if (kind == DdsKind::DXT3)
            {
                const u32 blocks_x = std::max(1u, (mw + 3u) / 4u);
                const u32 blocks_y = std::max(1u, (mh + 3u) / 4u);
                for (u32 b = 0; b < blocks_x * blocks_y; ++b)
                {
                    // Explicit 4-bit alpha 0xA (170) + pure red RGB565 (0xF800) -> {255, 0, 0, 170}
                    const u8 block[16] = {0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA,
                                          0x00, 0xF8, 0x00, 0xF8, 0x00, 0x00, 0x00, 0x00};
                    dds.append(reinterpret_cast<const char*>(block), 16);
                }
            }
            else if (kind == DdsKind::DXT5)
            {
                const u32 blocks_x = std::max(1u, (mw + 3u) / 4u);
                const u32 blocks_y = std::max(1u, (mh + 3u) / 4u);
                for (u32 b = 0; b < blocks_x * blocks_y; ++b)
                {
                    // Interpolated alpha a0=204, a1=204, indices=0 + pure green RGB565 (0x07E0) -> {0, 255, 0, 204}
                    const u8 block[16] = {0xCC, 0xCC, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                          0xE0, 0x07, 0xE0, 0x07, 0x00, 0x00, 0x00, 0x00};
                    dds.append(reinterpret_cast<const char*>(block), 16);
                }
            }
            else
            {
                const u8 face_r =
                    (kind == DdsKind::CubemapRGBA8) ? static_cast<u8>((rgba[0] + face * 30u) & 0xFFu) : rgba[0];
                for (u32 px = 0; px < mw * mh; ++px)
                {
                    if (kind == DdsKind::A8)
                    {
                        dds.push_back(static_cast<char>(rgba[3]));
                    }
                    else if (kind == DdsKind::BGR8)
                    {
                        dds.push_back(static_cast<char>(rgba[2]));
                        dds.push_back(static_cast<char>(rgba[1]));
                        dds.push_back(static_cast<char>(rgba[0]));
                    }
                    else if (kind == DdsKind::BGRA8)
                    {
                        dds.push_back(static_cast<char>(rgba[2]));
                        dds.push_back(static_cast<char>(rgba[1]));
                        dds.push_back(static_cast<char>(rgba[0]));
                        dds.push_back(static_cast<char>(rgba[3]));
                    }
                    else
                    {
                        dds.push_back(static_cast<char>(face_r));
                        dds.push_back(static_cast<char>(rgba[1]));
                        dds.push_back(static_cast<char>(rgba[2]));
                        dds.push_back(static_cast<char>(rgba[3]));
                    }
                }
            }
        }
    }

    return dds;
}

std::string make_static_ogf(float offset_x)
{
    CMemoryWriter w;
    ogf_header hdr{};
    hdr.format_version = xrOGF_FormatVersion;
    hdr.type = MT_NORMAL;
    hdr.shader_id = 0;
    hdr.bb.min.set(offset_x - 1.f, -1.f, -1.f);
    hdr.bb.max.set(offset_x + 1.f, 1.f, 1.f);
    hdr.bs.c.set(offset_x, 0.f, 0.f);
    hdr.bs.r = 1.732f;
    w.w_chunk(OGF_HEADER, &hdr, sizeof(hdr));

    struct PosVert
    {
        float x, y, z;
    };
    const std::array<PosVert, 3> verts = {{{offset_x, 0.f, 0.f}, {offset_x + 1.f, 0.f, 0.f}, {offset_x, 1.f, 0.f}}};
    w.open_chunk(OGF_VERTICES);
    w.w_u32(D3DFVF_XYZ);
    w.w_u32(static_cast<u32>(verts.size()));
    w.w(verts.data(), static_cast<u32>(sizeof(verts)));
    w.close_chunk();

    const std::array<u16, 3> indices = {{0, 1, 2}};
    w.open_chunk(OGF_INDICES);
    w.w_u32(static_cast<u32>(indices.size()));
    w.w(indices.data(), static_cast<u32>(sizeof(indices)));
    w.close_chunk();

    return std::string(reinterpret_cast<const char*>(w.pointer()), w.size());
}

std::string make_rigid_skeleton_ogf()
{
    CMemoryWriter w;
    ogf_header hdr{};
    hdr.format_version = xrOGF_FormatVersion;
    hdr.type = MT_SKELETON_RIGID;
    hdr.shader_id = 0;
    hdr.bb.min.set(-1.f, -1.f, -1.f);
    hdr.bb.max.set(1.f, 1.f, 1.f);
    hdr.bs.c.set(0.f, 0.f, 0.f);
    hdr.bs.r = 1.732f;
    w.w_chunk(OGF_HEADER, &hdr, sizeof(hdr));

    w.open_chunk(OGF_S_BONE_NAMES);
    w.w_u32(1);
    Fobb obb{};
    obb.m_rotate.identity();
    obb.m_translate.set(0.f, 0.f, 0.f);
    obb.m_halfsize.set(0.5f, 0.5f, 0.5f);
    w.w_stringZ("root");
    w.w_stringZ("");
    w.w(&obb, sizeof(obb));
    w.close_chunk();

    CMemoryWriter child;
    ogf_header chdr{};
    chdr.format_version = xrOGF_FormatVersion;
    chdr.type = MT_SKELETON_GEOMDEF_ST;
    chdr.shader_id = 0;
    chdr.bb.min.set(-1.f, -1.f, -1.f);
    chdr.bb.max.set(1.f, 1.f, 1.f);
    chdr.bs.c.set(0.f, 0.f, 0.f);
    chdr.bs.r = 1.732f;
    child.w_chunk(OGF_HEADER, &chdr, sizeof(chdr));

    std::array<vertBoned1W, 3> cverts{};
    for (size_t i = 0; i < cverts.size(); ++i)
    {
        cverts[i].P.set(static_cast<float>(i), 0.f, 0.f);
        cverts[i].N.set(0.f, 0.f, 1.f);
        cverts[i].T.set(1.f, 0.f, 0.f);
        cverts[i].B.set(0.f, 1.f, 0.f);
        cverts[i].u = 0.f;
        cverts[i].v = 0.f;
        cverts[i].matrix = 0u;
    }
    child.open_chunk(OGF_VERTICES);
    child.w_u32(OGF_VERTEXFORMAT_FVF_1L);
    child.w_u32(static_cast<u32>(cverts.size()));
    child.w(cverts.data(), static_cast<u32>(sizeof(cverts)));
    child.close_chunk();

    const std::array<u16, 3> cindices = {{0, 1, 2}};
    child.open_chunk(OGF_INDICES);
    child.w_u32(static_cast<u32>(cindices.size()));
    child.w(cindices.data(), static_cast<u32>(sizeof(cindices)));
    child.close_chunk();

    w.open_chunk(OGF_CHILDREN);
    w.open_chunk(0);
    w.w(child.pointer(), static_cast<u32>(child.size()));
    w.close_chunk();
    w.close_chunk();

    return std::string(reinterpret_cast<const char*>(w.pointer()), w.size());
}

class NoOpShaderScriptRegistrar final : public xray::render::IShaderScriptRegistrar
{
public:
    bool Initialize(Exporter) override { return true; }
    void Shutdown() override {}
    void LoadFileIntoNamespace(const char*, const char*) override {}
    bool HasFunction(const char*, const char*) override { return false; }
    const char* GlobalNamespace() const override { return "_G"; }
    lua_State* GetLuaState() override { return nullptr; }
};

class FakeEngineHost final : public IRenderEngineHost
{
public:
    RenderDeviceState state{
        dwWidth,
        dwHeight,
        dwFrame,
        dwTimeGlobal,
        dwTimeContinual,
        fTimeDelta,
        fTimeGlobal,
        b_is_Ready,
        vCameraPosition,
        vCameraDirection,
        vCameraTop,
        vCameraRight,
        vCameraPositionSaved,
        vCameraDirectionSaved,
        mView,
        mInvView,
        mProject,
        mFullTransform,
        mInvFullTransform,
        fFOV,
        fASPECT,
        device_flags,
        device_mode,
        texture_lod,
        vis_distance,
        hud_flags,
        is_rendering,
    };

    RenderDeviceState& State() override { return state; }
    void SetNearer(bool) override {}
    bool RenderBegin() override { return true; }
    void RenderEnd() override {}
    float GetRenderTotalMs() const override { return 0.f; }
    void AddRenderPhaseCallback(IRenderPhaseCallback*, int) override {}
    void RemoveRenderPhaseCallback(IRenderPhaseCallback*) override {}
    bool IsDebugMode() const override { return false; }
    bool IsMtJobSystemEnabled() const override { return true; }

    bool IsLevelLoaded() const override { return level_loaded; }
    CObjectSpace& ObjectSpace() override
    {
        FATAL("Not expected in render_load_accel");
        std::abort();
    }
    IRenderHud* HUD() override { return nullptr; }
    IRenderable* ViewEntityRenderable() override { return nullptr; }
    ISpatial* ViewEntitySpatial() override { return nullptr; }
    IGameObject* AsGameObject(IRenderable*) override { return nullptr; }
    shared_str LevelName() const override { return level_name; }

    IEnvironmentSource& Environment() override
    {
        FATAL("Not expected in render_load_accel");
        std::abort();
    }
    ISpatial_DB& SpatialSpace() override
    {
        if (spatial_db)
            return *spatial_db;
        FATAL("Not expected in render_load_accel");
        std::abort();
    }
    ShadersExternalData& ShaderConstants() override
    {
        FATAL("Not expected in render_load_accel");
        std::abort();
    }
    pcstr GameTypeName() const override { return "single"; }
    void LoadBegin() override {}
    void LoadTitle(pcstr) override {}
    void LoadEnd() override {}
    void OnSectorChanged(int) override {}
    bool MainMenuCanSkipScene() const override { return false; }
    bool MainMenuActiveOrLevelNotExist() const override { return true; }
    bool OnRenderPPUI_query() override { return false; }
    void OnRenderPPUI_main() override {}
    void OnRenderPPUI_PP() override {}
    void GetCurrentDof(Fvector3&) override {}
    void SetBaseDof(const Fvector3&) override {}

    void ExecuteConsole(pcstr) override {}
    void AddConsoleCommand(IRenderConsoleCommand*) override {}
    void RemoveConsoleCommand(IRenderConsoleCommand*) override {}

    IShaderScriptRegistrar& ShaderScripts() override
    {
        if (allow_shader_scripts)
            return shader_scripts;
        FATAL("Not expected in render_load_accel");
        std::abort();
    }
    IRenderVideoSource* CreateVideoSource() override { return nullptr; }
    void DestroyVideoSource(IRenderVideoSource*&) override {}
    IGameFont* CreateGameFont(pcstr) override { return nullptr; }
    void DestroyGameFont(IGameFont*&) override {}

    u32 dwWidth{64};
    u32 dwHeight{64};
    u32 dwFrame{};
    u32 dwTimeGlobal{};
    u32 dwTimeContinual{};
    float fTimeDelta{0.016f};
    float fTimeGlobal{};
    bool b_is_Ready{true};
    Fvector vCameraPosition{};
    Fvector vCameraDirection{0.f, 0.f, 1.f};
    Fvector vCameraTop{0.f, 1.f, 0.f};
    Fvector vCameraRight{1.f, 0.f, 0.f};
    Fvector vCameraPositionSaved{};
    Fvector vCameraDirectionSaved{};
    Fmatrix mView{};
    Fmatrix mInvView{};
    Fmatrix mProject{};
    Fmatrix mFullTransform{};
    Fmatrix mInvFullTransform{};
    float fFOV{67.5f};
    float fASPECT{1.f};
    Flags32 device_flags{};
    DeviceMode device_mode{};
    int texture_lod{2};
    float vis_distance{1.f};
    Flags32 hud_flags{};
    bool is_rendering{};
    bool level_loaded{false};
    bool allow_shader_scripts{false};
    NoOpShaderScriptRegistrar shader_scripts{};
    shared_str level_name;
    ISpatial_DB* spatial_db{nullptr};
};

void test_parallel_dds_and_batched_upload_and_model_prefetch()
{
    xr_test::TempDir tmp("render_load_accel_fs");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;

    const fs::path root = tmp.path();
    fs::create_directories(root / "gamedata" / "textures" / "TestMixed");
    fs::create_directories(root / "gamedata" / "meshes");
    fs::create_directories(root / "appdata" / "logs");

    write_bytes(root / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                     "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                     "$game_textures$ = true| true| $game_data$| textures\\\r\n"
                                     "$game_meshes$ = true| true| $game_data$| meshes\\\r\n"
                                     "$level$ = false| false| $game_data$| levels\\stub\\\r\n"
                                     "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                     "$game_saves$ = true| false| $app_data_root$| savedgames\\\r\n"
                                     "$logs$ = true| false| $app_data_root$| logs\\\r\n");

    const std::string settings_ltx = "[reduce_lod_texture_list]\r\n"
                                     "testmixed = 1\r\n"
                                     "\r\n"
                                     "[prefetch_visuals_single]\r\n"
                                     "pref_mesh_0.ogf = 1\r\n"
                                     "PREF_MESH_1.OGF = 1\r\n"
                                     "pref_mesh_1 = 1\r\n"
                                     "pref_mesh_2 = 1\r\n"
                                     "pref_mesh_3 = 1\r\n"
                                     "pref_skel.ogf = 1\r\n";
    write_bytes(root / "gamedata" / "system.ltx", settings_ltx);

    // Loose DDS textures (RGBA8, A8, BGRA8, BGR8, mixed-case LOD-reduced, dummy bump fallback)
    fs::create_directories(root / "gamedata" / "textures" / "ed");
    write_bytes(root / "gamedata" / "textures" / "ed" / "ed_dummy_bump.dds",
                make_synthetic_dds(DdsKind::RGBA8, 2, 2, 1, {128, 128, 255, 255}));
    write_bytes(root / "gamedata" / "textures" / "tex_rgba8_check.dds",
                make_synthetic_dds(DdsKind::RGBA8, 4, 4, 3, {220, 40, 120, 255}));
    write_bytes(root / "gamedata" / "textures" / "tex_a8_conv.dds",
                make_synthetic_dds(DdsKind::A8, 4, 4, 2, {0, 0, 0, 165}));
    write_bytes(root / "gamedata" / "textures" / "tex_bgra8_conv.dds",
                make_synthetic_dds(DdsKind::BGRA8, 4, 4, 2, {30, 180, 90, 255}));
    write_bytes(root / "gamedata" / "textures" / "tex_bgr8_conv.dds",
                make_synthetic_dds(DdsKind::BGR8, 4, 4, 2, {12, 34, 200, 255}));
    write_bytes(root / "gamedata" / "textures" / "TestMixed" / "Tex_Lod.dds",
                make_synthetic_dds(DdsKind::RGBA8, 4, 4, 3, {80, 160, 240, 255}));

    // Compressed .db archive with DXT1/DXT3/DXT5/Cubemap + >1 wave (68 textures) + static/skeleton .ogf meshes
    rtc_initialize();
    std::vector<ArchEntry> entries;
    entries.push_back(ArchEntry{"textures\\tex_dxt1_check.dds",
                                make_synthetic_dds(DdsKind::DXT1, 4, 4, 3, {255, 255, 255, 255}), true});
    entries.push_back(
        ArchEntry{"textures\\tex_dxt3_check.dds", make_synthetic_dds(DdsKind::DXT3, 4, 4, 3, {255, 0, 0, 170}), true});
    entries.push_back(ArchEntry{"textures\\tex_dxt5_bump_check.dds",
                                make_synthetic_dds(DdsKind::DXT5, 4, 4, 3, {0, 255, 0, 204}), true});
    entries.push_back(ArchEntry{"textures\\sky_cube_check.dds",
                                make_synthetic_dds(DdsKind::CubemapRGBA8, 4, 4, 2, {40, 120, 200, 255}), true});
    constexpr int kWaveExtras = 68;
    for (int i = 0; i < kWaveExtras; ++i)
    {
        const u8 c = static_cast<u8>((i * 17) & 0xFF);
        entries.push_back(ArchEntry{"textures\\tex_wave_" + std::to_string(i) + ".dds",
                                    make_synthetic_dds(DdsKind::RGBA8, 2, 2, 1, {c, 64, 192, 255}), true});
    }
    write_bytes(root / "accel_tex.db",
                build_archive(entries, "[header]\r\nauto_load = true\r\nentry_point = gamedata\r\n"));

    // Synthetic .ogf meshes in loose gamedata
    write_bytes(root / "gamedata" / "meshes" / "pref_mesh_0.ogf", make_static_ogf(0.f));
    write_bytes(root / "gamedata" / "meshes" / "pref_mesh_1.ogf", make_static_ogf(1.f));
    write_bytes(root / "gamedata" / "meshes" / "pref_mesh_2.ogf", make_static_ogf(2.f));
    write_bytes(root / "gamedata" / "meshes" / "pref_mesh_3.ogf", make_static_ogf(3.f));
    write_bytes(root / "gamedata" / "meshes" / "pref_skel.ogf", make_rigid_skeleton_ogf());

    const std::string fsgame = (root / "fsgame.ltx").string();
    xray::vfs::RegisterCoreHooks();
    Core.Initialize("render_load_accel", "", true, fsgame.c_str());

    CHECK(TaskScheduler != nullptr);
    if (TaskScheduler)
        CHECK(TaskScheduler->GetWorkersCount() >= size_t{2});

    {
        const std::string sys_ltx_path = (root / "gamedata" / "system.ltx").string();
        CInifile settings_ini(sys_ltx_path.c_str());
        const CInifile* prev_settings = pSettings;
        pSettings = &settings_ini;

        FakeEngineHost host;
        RendererModule* mod = GetSdlGpuRendererModule();
        CHECK(mod != nullptr);
        if (mod)
        {
            mod->BindEngineHost(&host);
            mod->SetupEnv(RENDERER_SDL_GPU_MODE);
            const RendererModuleServices svc = mod->GetServices();
            CHECK(svc.render != nullptr);
            if (svc.render)
            {
                u32 w = 64;
                u32 h = 64;
                float w2 = 32.f;
                float h2 = 32.f;
                svc.render->Create(nullptr, w, h, w2, h2);

                // Test A: ParallelDdsAndBatchedUpload (> 64 textures across 2 waves + compressed .db + conversions)
                xr_vector<std::string> wave_names;
                xr_vector<pcstr> tex_ptrs;
                tex_ptrs.push_back("tex_rgba8_check");
                tex_ptrs.push_back("tex_dxt1_check");
                tex_ptrs.push_back("tex_dxt3_check");
                tex_ptrs.push_back("tex_dxt5_bump_check");
                tex_ptrs.push_back("sky_cube_check");
                tex_ptrs.push_back("tex_a8_conv");
                tex_ptrs.push_back("tex_bgra8_conv");
                tex_ptrs.push_back("tex_bgr8_conv");
                tex_ptrs.push_back("TestMixed\\Tex_Lod");
                tex_ptrs.push_back("missing_probe_bump");
                wave_names.reserve(kWaveExtras);
                for (int i = 0; i < kWaveExtras; ++i)
                {
                    wave_names.push_back("tex_wave_" + std::to_string(i));
                    tex_ptrs.push_back(wave_names.back().c_str());
                }

                std::array<uint8_t, 4> rgba_readback{};
                RenderLoadStats load_stats{};
                CHECK(xray::render::render_sdlgpu::VerifyDeferredUploadAndReadback(tex_ptrs, "tex_rgba8_check",
                                                                                   rgba_readback, load_stats));
                CHECK_EQ(load_stats.textures_uploaded, static_cast<u32>(tex_ptrs.size()));
                CHECK(load_stats.deferred_upload_cpu_ms >= 0.0);
                CHECK(load_stats.deferred_upload_gpu_ms >= 0.0);
                CHECK_EQ(rgba_readback[0], uint8_t{220});
                CHECK_EQ(rgba_readback[1], uint8_t{40});
                CHECK_EQ(rgba_readback[2], uint8_t{120});
                CHECK_EQ(rgba_readback[3], uint8_t{255});

                // Verify GPU texel readback for all remaining CoP 2D DDS formats (DXT1, DXT3, DXT5, A8, BGRA8, BGR8)
                auto check_format_readback = [](pcstr tex_name, std::array<uint8_t, 4> expected)
                {
                    std::array<uint8_t, 4> rb{};
                    RenderLoadStats st{};
                    xr_vector<pcstr> one{tex_name};
                    CHECK(xray::render::render_sdlgpu::VerifyDeferredUploadAndReadback(one, tex_name, rb, st));
                    CHECK_EQ(st.textures_uploaded, u32{1});
                    CHECK_EQ(rb[0], expected[0]);
                    CHECK_EQ(rb[1], expected[1]);
                    CHECK_EQ(rb[2], expected[2]);
                    CHECK_EQ(rb[3], expected[3]);
                };
                check_format_readback("tex_dxt1_check", {255, 255, 255, 255});
                check_format_readback("tex_dxt3_check", {255, 0, 0, 170});
                check_format_readback("tex_dxt5_bump_check", {0, 255, 0, 204});
                check_format_readback("tex_a8_conv", {165, 165, 165, 165});
                check_format_readback("tex_bgra8_conv", {30, 180, 90, 255});
                check_format_readback("tex_bgr8_conv", {12, 34, 200, 255});

                // Test D: ModelPoolParallelPrefetch
                const xr_vector<pcstr> expected_models{"pref_mesh_0", "pref_mesh_1", "pref_mesh_2", "pref_mesh_3",
                                                       "pref_skel"};
                CHECK(xray::render::render_sdlgpu::VerifyModelPoolParallelPrefetch(expected_models, "pref_skel"));

                svc.render->Destroy();
            }
            mod->ClearEnv();
            mod->BindEngineHost(nullptr);
        }

        pSettings = prev_settings;
    }
    Core._destroy();
}

void test_multi_chunk_upload_batch()
{
    auto backend = CreateSdlGpuRenderBackend();
    auto* sdl_gpu = dynamic_cast<RenderBackendSdlGpu*>(backend.get());
    CHECK(sdl_gpu != nullptr);
    if (!sdl_gpu)
        return;

    RenderInitDesc desc{};
    desc.native_window = nullptr;
    desc.width = 16;
    desc.height = 16;
    if (!sdl_gpu->Create(desc))
    {
        CHECK(false);
        return;
    }

    SDL_GPUDevice* dev = sdl_gpu->GetDevice();
    auto& tape = sdl_gpu->CommandTape();
    CHECK(!tape.IsUploadBatchActive());

    // Allocate staging buffers across >64 MiB chunk cap and >3 ring slots, including a single >64 MiB upload.
    constexpr uint32_t k25MiB = 25u * 1024u * 1024u;
    constexpr uint32_t k45MiB = 45u * 1024u * 1024u;
    constexpr uint32_t k64MiB = SdlGpuCommandTape::kMaxBatchStagingBytes;
    constexpr uint32_t k65MiB = 65u * 1024u * 1024u;

    SDL_GPUBufferCreateInfo bci{};
    bci.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bci.size = k65MiB;
    SDL_GPUBuffer* buf_large = SDL_CreateGPUBuffer(dev, &bci);
    bci.size = k45MiB;
    SDL_GPUBuffer* buf_med = SDL_CreateGPUBuffer(dev, &bci);
    CHECK(buf_large != nullptr && buf_med != nullptr);

    const RenderHandle tex_h = sdl_gpu->CreateTexture(RenderTextureDesc{2, 2, RenderFormat::RGBA8, 1});
    const RenderHandle rt_h = sdl_gpu->CreateRenderTarget(RenderTextureDesc{16, 16, RenderFormat::RGBA8, 1});
    const RenderHandle rt_mip_h = sdl_gpu->CreateRenderTarget(RenderTextureDesc{16, 16, RenderFormat::RGBA8, 1});
    CHECK(tex_h != INVALID_RENDER_HANDLE && rt_h != INVALID_RENDER_HANDLE && rt_mip_h != INVALID_RENDER_HANDLE);

    // Mipped COLOR_TARGET | SAMPLER texture for batched generate_mipmaps = true verification.
    SDL_GPUTextureCreateInfo mip_ci{};
    mip_ci.type = SDL_GPU_TEXTURETYPE_2D;
    mip_ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    mip_ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    mip_ci.width = 4;
    mip_ci.height = 4;
    mip_ci.layer_count_or_depth = 1;
    mip_ci.num_levels = 3;
    mip_ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    SDL_GPUTexture* tex_mip = SDL_CreateGPUTexture(dev, &mip_ci);
    CHECK(tex_mip != nullptr);

    std::vector<uint8_t> chunk_data(k65MiB, 0x5Au);
    const std::array<uint8_t, 16> tex_pixels = {
        42, 199, 77, 255, 42, 199, 77, 255, 42, 199, 77, 255, 42, 199, 77, 255,
    };
    std::array<uint8_t, 64> mip0_pixels{};
    for (size_t i = 0; i < mip0_pixels.size(); i += 4)
    {
        mip0_pixels[i + 0] = 16;
        mip0_pixels[i + 1] = 208;
        mip0_pixels[i + 2] = 64;
        mip0_pixels[i + 3] = 255;
    }

    // Batch 1: multi-chunk (>64 MiB), >3 ring slots, single >64 MiB upload, and mipmap generation.
    tape.BeginUploadBatch();
    CHECK(tape.IsUploadBatchActive());

    // Chunk 0: 25 + 25 = 50 MiB
    tape.QueueBufferUpload(buf_large, 0, chunk_data.data(), k25MiB, false);
    tape.QueueBufferUpload(buf_large, k25MiB, chunk_data.data(), k25MiB, false);
    // Triggers chunk 0 flush (50 + 25 > 64 MiB), chunk 1 gets 25 MiB
    tape.QueueBufferUpload(buf_med, 0, chunk_data.data(), k25MiB, false);
    // Triggers chunk 1 flush (25 + 45 > 64 MiB), chunk 2 gets 45 MiB
    tape.QueueBufferUpload(buf_med, 0, chunk_data.data(), k45MiB, false);
    // Triggers chunk 2 flush (45 + 65 > 64 MiB), chunk 3 gets dedicated 65 MiB (> kMaxBatchStagingBytes, ring wrap!)
    tape.QueueBufferUpload(buf_large, 0, chunk_data.data(), k65MiB, false);
    // Triggers chunk 3 flush, chunk 4 gets 2x2 RGBA8 texture + 4x4 mip0 upload with generate_mipmaps = true
    tape.QueueTextureUpload(sdl_gpu->GetGPUTexture(tex_h), 2, 2, 1, 0, 0, tex_pixels.data(),
                            static_cast<uint32_t>(tex_pixels.size()), false);
    if (tex_mip)
    {
        tape.QueueTextureUpload(tex_mip, 4, 4, 1, 0, 0, mip0_pixels.data(), static_cast<uint32_t>(mip0_pixels.size()),
                                true);
    }

    tape.EndUploadBatch();
    CHECK(!tape.IsUploadBatchActive());

    // Batch 2: start an empty batch directly with a single >64 MiB upload, then exact 64 MiB boundary probe.
    tape.BeginUploadBatch();
    CHECK(tape.IsUploadBatchActive());
    tape.QueueBufferUpload(buf_large, 0, chunk_data.data(), k65MiB, false);
    tape.QueueBufferUpload(buf_med, 0, chunk_data.data(), 16u, false);
    tape.EndUploadBatch();
    CHECK(!tape.IsUploadBatchActive());

    tape.BeginUploadBatch();
    CHECK(tape.IsUploadBatchActive());
    tape.QueueBufferUpload(buf_large, 0, chunk_data.data(), k64MiB - 16u, false);
    tape.QueueBufferUpload(buf_large, k64MiB - 16u, chunk_data.data(), 16u, false); // exact kMaxBatchStagingBytes
    tape.QueueBufferUpload(buf_med, 0, chunk_data.data(), 16u, false);              // +16B crosses cap -> flushes chunk
    tape.EndUploadBatch();
    CHECK(!tape.IsUploadBatchActive());

    // Draw using the batched texture to confirm GPU residency after EndUploadBatch()
    const char* vs_src = R"(#version 450
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 0) out vec2 v_uv;
void main() {
    gl_Position = vec4(a_pos, 0.0, 1.0);
    v_uv = a_uv;
}
)";
    const char* ps_src = R"(#version 450
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 SV_Target0;
layout(set = 2, binding = 0) uniform sampler2D s_tex;
void main() {
    SV_Target0 = texture(s_tex, v_uv);
}
)";

    std::string err;
    const SdlGpuCompiledStage* vs =
        sdl_gpu->ShaderCache().GetOrCompileSource("batch_test.vs", vs_src, ShaderStage::Vertex, nullptr, &err);
    const SdlGpuCompiledStage* ps =
        sdl_gpu->ShaderCache().GetOrCompileSource("batch_test.ps", ps_src, ShaderStage::Pixel, nullptr, &err);
    CHECK(vs != nullptr && ps != nullptr);

    struct QuadVert
    {
        float x, y, u, v;
    };
    const std::array<QuadVert, 3> tri = {{{-1.f, -1.f, 0.5f, 0.5f}, {3.f, -1.f, 0.5f, 0.5f}, {-1.f, 3.f, 0.5f, 0.5f}}};
    const RenderHandle vb =
        sdl_gpu->CreateBuffer(RenderBufferKind::Vertex, static_cast<uint32_t>(sizeof(tri)), tri.data());

    SDL_GPUSamplerCreateInfo smp_ci{};
    smp_ci.min_filter = SDL_GPU_FILTER_NEAREST;
    smp_ci.mag_filter = SDL_GPU_FILTER_NEAREST;
    smp_ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    smp_ci.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_ci.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smp_ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    SDL_GPUSampler* smp = sdl_gpu->CreateSampler(smp_ci, "batch_nearest");

    SDL_GPUSamplerCreateInfo smp_mip2_ci = smp_ci;
    smp_mip2_ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    smp_mip2_ci.min_lod = 2.0f;
    smp_mip2_ci.max_lod = 2.0f;
    SDL_GPUSampler* smp_mip2 = sdl_gpu->CreateSampler(smp_mip2_ci, "batch_mip2");

    SDL_GPUTextureFormat rt_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUTexture* gpu_rt = sdl_gpu->GetGPUTexture(rt_h, &rt_fmt);
    SDL_GPUTexture* gpu_rt_mip = sdl_gpu->GetGPUTexture(rt_mip_h);

    SdlGpuPsoDesc pso_desc{};
    pso_desc.vertex_shader = vs;
    pso_desc.fragment_shader = ps;
    pso_desc.vertex_buffers.push_back(
        SDL_GPUVertexBufferDescription{0, static_cast<Uint32>(sizeof(QuadVert)), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0});
    pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0});
    pso_desc.vertex_attributes.push_back(SDL_GPUVertexAttribute{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 8});
    pso_desc.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pso_desc.rasterizer_state = MakeDefaultRasterizerState();
    pso_desc.multisample_state = MakeDefaultMultisampleState();
    pso_desc.depth_stencil_state = MakeDefaultDepthStencilState(false, false);
    pso_desc.color_targets.push_back(MakeDefaultColorTargetDesc(rt_fmt));
    SDL_GPUGraphicsPipeline* pso = sdl_gpu->PsoCache().GetOrCreate(pso_desc, &err);
    CHECK(pso != nullptr);

    if (pso && gpu_rt && gpu_rt_mip && smp && smp_mip2 && tex_mip)
    {
        tape.BeginFrame();
        SdlGpuPassTargetKey key{};
        key.color[0] = gpu_rt;
        key.target_w = 16;
        key.target_h = 16;
        tape.RecordClearRT(gpu_rt, SDL_FColor{0.f, 0.f, 0.f, 0.f});

        SdlGpuDrawRecord dc{};
        dc.pipeline = pso;
        dc.viewport = SDL_GPUViewport{0.f, 0.f, 16.f, 16.f, 0.f, 1.f};
        dc.vb = sdl_gpu->GetGPUBuffer(vb);
        dc.vertex_count = 3;
        const SDL_GPUTextureSamplerBinding bind{sdl_gpu->GetGPUTexture(tex_h), smp};
        tape.RecordDraw(key, dc, nullptr, 0, false, nullptr, 0, false, nullptr, 0, &bind, 1);

        SdlGpuPassTargetKey mip_key{};
        mip_key.color[0] = gpu_rt_mip;
        mip_key.target_w = 16;
        mip_key.target_h = 16;
        tape.RecordClearRT(gpu_rt_mip, SDL_FColor{0.f, 0.f, 0.f, 0.f});
        const SDL_GPUTextureSamplerBinding mip_bind{tex_mip, smp_mip2};
        tape.RecordDraw(mip_key, dc, nullptr, 0, false, nullptr, 0, false, nullptr, 0, &mip_bind, 1);

        CHECK(tape.Flush(nullptr, false, nullptr, 0, 0, nullptr));

        std::vector<uint8_t> rgba;
        CHECK(sdl_gpu->ReadbackFrame(rt_h, 16, 16, rgba));
        CHECK_EQ(rgba.size(), size_t{16 * 16 * 4});
        if (rgba.size() >= 4u)
        {
            CHECK_EQ(rgba[0], uint8_t{42});
            CHECK_EQ(rgba[1], uint8_t{199});
            CHECK_EQ(rgba[2], uint8_t{77});
            CHECK_EQ(rgba[3], uint8_t{255});
        }

        std::vector<uint8_t> mip_rgba;
        CHECK(sdl_gpu->ReadbackFrame(rt_mip_h, 16, 16, mip_rgba));
        CHECK_EQ(mip_rgba.size(), size_t{16 * 16 * 4});
        if (mip_rgba.size() >= 4u)
        {
            CHECK_EQ(mip_rgba[0], uint8_t{16});
            CHECK_EQ(mip_rgba[1], uint8_t{208});
            CHECK_EQ(mip_rgba[2], uint8_t{64});
            CHECK_EQ(mip_rgba[3], uint8_t{255});
        }
    }

    SDL_WaitForGPUIdle(dev);
    if (tex_mip)
        SDL_ReleaseGPUTexture(dev, tex_mip);
    sdl_gpu->DestroySampler(smp_mip2);
    sdl_gpu->DestroySampler(smp);
    sdl_gpu->DestroyBuffer(vb);
    sdl_gpu->DestroyRenderTarget(rt_mip_h);
    sdl_gpu->DestroyRenderTarget(rt_h);
    sdl_gpu->DestroyTexture(tex_h);
    if (buf_med)
        SDL_ReleaseGPUBuffer(dev, buf_med);
    if (buf_large)
        SDL_ReleaseGPUBuffer(dev, buf_large);
    sdl_gpu->Destroy();
}

void test_shader_cache_timing_stats()
{
    xr_test::TempDir tmp("shader_cache_timing");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;

    const char* ps_src = R"(#version 450
layout(location = 0) out vec4 SV_Target0;
void main() { SV_Target0 = vec4(0.25, 0.5, 0.75, 1.0); }
)";

    // 1. Direct ShaderCompiler timing fields (miss -> compile_ns > 0, hit -> cache_read_ns > 0 && compile_ns == 0)
    {
        ShaderCompiler compiler;
        CompileOptions opts;
        opts.target = TargetFormat::SPIRV;
        opts.enable_disk_cache = true;
        opts.cache_dir = tmp.path() / "direct";

        const CompileResult r_miss = compiler.CompileSource("timing_test.ps", ps_src, ShaderStage::Pixel, opts);
        CHECK(r_miss.ok);
        CHECK(!r_miss.shader.from_cache);
        CHECK(r_miss.compile_ns > 0u);
        CHECK_EQ(r_miss.cache_read_ns, uint64_t{0});

        const CompileResult r_hit = compiler.CompileSource("timing_test.ps", ps_src, ShaderStage::Pixel, opts);
        CHECK(r_hit.ok);
        CHECK(r_hit.shader.from_cache);
        CHECK(r_hit.cache_read_ns > 0u);
        CHECK_EQ(r_hit.compile_ns, uint64_t{0});
    }

    // 2. SdlGpuShaderCache -> CHW -> IRender::GetLoadStats() integration
    FakeEngineHost host;
    RendererModule* mod = GetSdlGpuRendererModule();
    CHECK(mod != nullptr);
    if (!mod)
        return;

    mod->BindEngineHost(&host);
    mod->SetupEnv(RENDERER_SDL_GPU_MODE);
    const RendererModuleServices svc = mod->GetServices();
    CHECK(svc.render != nullptr);
    if (svc.render)
    {
        u32 w = 32;
        u32 h = 32;
        float w2 = 16.f;
        float h2 = 16.f;
        svc.render->Create(nullptr, w, h, w2, h2);
        svc.render->ResetLoadStats();

        auto backend = CreateSdlGpuRenderBackend();
        auto* sdl_gpu = dynamic_cast<RenderBackendSdlGpu*>(backend.get());
        CHECK(sdl_gpu != nullptr);
        if (sdl_gpu)
        {
            RenderInitDesc desc{};
            desc.native_window = nullptr;
            desc.width = 32;
            desc.height = 32;
            if (sdl_gpu->Create(desc))
            {
                CompileOptions opts;
                opts.target = sdl_gpu->GetHW().CompilerTargetFormat();
                opts.enable_disk_cache = true;
                opts.cache_dir = tmp.path() / "hw_cache";

                SdlGpuShaderCache cache1;
                cache1.Initialize(sdl_gpu->GetDevice(), opts.target);
                cache1.SetBaseCompileOptions(opts);
                std::string err;
                const SdlGpuCompiledStage* s1 =
                    cache1.GetOrCompileSource("hw_timing.ps", ps_src, ShaderStage::Pixel, nullptr, &err);
                CHECK(s1 != nullptr);

                const RenderLoadStats stats_after_miss = svc.render->GetLoadStats();
                CHECK_EQ(stats_after_miss.shader_cache_misses, 1u);
                CHECK_EQ(stats_after_miss.shader_cache_hits, 0u);
                CHECK(stats_after_miss.shader_compile_ms > 0.0);

                // Second cache instance against same .xsgc directory forces disk cache hit
                SdlGpuShaderCache cache2;
                cache2.Initialize(sdl_gpu->GetDevice(), opts.target);
                cache2.SetBaseCompileOptions(opts);
                const SdlGpuCompiledStage* s2 =
                    cache2.GetOrCompileSource("hw_timing.ps", ps_src, ShaderStage::Pixel, nullptr, &err);
                CHECK(s2 != nullptr);

                const RenderLoadStats stats_after_hit = svc.render->GetLoadStats();
                CHECK_EQ(stats_after_hit.shader_cache_misses, 1u);
                CHECK_EQ(stats_after_hit.shader_cache_hits, 1u);
                CHECK(stats_after_hit.shader_cache_read_ms > 0.0);

                cache2.Shutdown();
                cache1.Shutdown();
                sdl_gpu->Destroy();
            }
        }
        svc.render->Destroy();
    }
    mod->ClearEnv();
    mod->BindEngineHost(nullptr);
}

void test_warm_level_asset_retention()
{
    xr_test::TempDir tmp("render_warm_retention");
    CHECK(tmp.ok());
    if (!tmp.ok())
        return;

    const fs::path root = tmp.path();
    fs::create_directories(root / "gamedata" / "levels" / "zaton");
    fs::create_directories(root / "gamedata" / "textures" / "wpn");
    fs::create_directories(root / "gamedata" / "textures" / "levels" / "zaton");
    fs::create_directories(root / "gamedata" / "meshes");
    fs::create_directories(root / "appdata" / "savedgames");
    fs::create_directories(root / "appdata" / "logs");

    write_bytes(root / "fsgame.ltx", "$arch_dir$ = false| false| $fs_root$\r\n"
                                     "$game_data$ = true| true| $fs_root$| gamedata\\\r\n"
                                     "$game_textures$ = true| true| $game_data$| textures\\\r\n"
                                     "$game_meshes$ = true| true| $game_data$| meshes\\\r\n"
                                     "$game_levels$ = true| false| $game_data$| levels\\\r\n"
                                     "$level$ = false| false| $game_levels$| zaton\\\r\n"
                                     "$app_data_root$ = false| false| $fs_root$| appdata\\\r\n"
                                     "$game_saves$ = true| false| $app_data_root$| savedgames\\\r\n"
                                     "$logs$ = true| false| $app_data_root$| logs\\\r\n");
    write_bytes(root / "gamedata" / "system.ltx", "[reduce_lod_texture_list]\r\n");
    write_bytes(root / "gamedata" / "textures" / "wpn" / "test_hud.dds",
                make_synthetic_dds(DdsKind::RGBA8, 2, 2, 1, {200, 100, 50, 255}));
    write_bytes(root / "gamedata" / "textures" / "levels" / "zaton" / "lmap_test.dds",
                make_synthetic_dds(DdsKind::RGBA8, 2, 2, 1, {50, 100, 200, 255}));
    write_bytes(root / "gamedata" / "meshes" / "pref_mesh_0.ogf", make_static_ogf(0.f));
    write_bytes(root / "gamedata" / "meshes" / "pref_mesh_1.ogf", make_static_ogf(1.f));

    const std::string fsgame = (root / "fsgame.ltx").string();
    xray::vfs::RegisterCoreHooks();
    Core.Initialize("render_warm_retention", "", true, fsgame.c_str());

    {
        const std::string sys_ltx_path = (root / "gamedata" / "system.ltx").string();
        CInifile settings_ini(sys_ltx_path.c_str());
        const CInifile* prev_settings = pSettings;
        pSettings = &settings_ini;

        ISpatial_DB spatial("test_render_warm_spatial");
        Fbox bounds;
        bounds.set(Fvector{-128.f, -128.f, -128.f}, Fvector{128.f, 128.f, 128.f});
        spatial.initialize(bounds);

        FakeEngineHost host;
        host.level_loaded = true;
        host.allow_shader_scripts = true;
        host.level_name = "zaton";
        host.spatial_db = &spatial;

        RendererModule* mod = GetSdlGpuRendererModule();
        CHECK(mod != nullptr);
        if (mod)
        {
            mod->BindEngineHost(&host);
            mod->SetupEnv(RENDERER_SDL_GPU_MODE);
            const RendererModuleServices svc = mod->GetServices();
            CHECK(svc.render != nullptr);
            if (svc.render)
            {
                u32 w = 64;
                u32 h = 64;
                float w2 = 32.f;
                float h2 = 32.f;
                svc.render->Create(nullptr, w, h, w2, h2);
                CHECK(xray::render::render_sdlgpu::VerifyWarmLevelRetention());
                svc.render->Destroy();
            }
            mod->ClearEnv();
            mod->BindEngineHost(nullptr);
        }

        pSettings = prev_settings;
    }

    Core._destroy();
}
} // namespace

int main()
{
    ensure_offscreen_video_hint();
    test_parallel_dds_and_batched_upload_and_model_prefetch();
    test_multi_chunk_upload_batch();
    test_shader_cache_timing_stats();
    test_warm_level_asset_retention();
    return xr_test::finish("render_load_accel");
}
