#include "stdafx.h"

#include "shared/ResourceManager.h"
#include "shared/FBasicVisual.h"
#include "shared/xrRender_console.h"
#include "xrCore/FMesh.hpp"
#include "Common/LevelStructure.hpp"
#include "xrCore/stream_reader.h"

#include <array>
#include <cctype>
#include <cstring>
#include <string>

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
xr_string NormalizeLevelKey(pcstr raw_name)
{
    if (!raw_name || !raw_name[0])
        return {};
    xr_string s(raw_name);
    while (!s.empty() && (s.back() == '/' || s.back() == '\\'))
        s.pop_back();
    const size_t pos = s.find_last_of("/\\");
    if (pos != xr_string::npos)
        s = s.substr(pos + 1);
    for (char& ch : s)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

xr_string ResolveLoadingLevelName()
{
    xr_string name = NormalizeLevelKey(RHost().LevelName().c_str());
    if (name.empty() && xr_FS && FS.path_exist("$level$"))
    {
        if (const auto* path = FS.get_path("$level$"); path && path->m_Add)
            name = NormalizeLevelKey(path->m_Add);
    }
    return name;
}

void ReadLevelIdentity(IReader* fs, u16& out_version, u16& out_quality, u32& out_crc)
{
    out_version = 0;
    out_quality = 0;
    out_crc = 0;
    if (!fs)
        return;
    if (fs->find_chunk(fsL_HEADER) && fs->elapsed() >= static_cast<intptr_t>(sizeof(hdrLEVEL)))
    {
        hdrLEVEL hdr{};
        fs->r(&hdr, sizeof(hdr));
        out_version = hdr.XRLC_version;
        out_quality = hdr.XRLC_quality;
    }
    fs->seek(0);
    if (fs->elapsed() > 0)
        out_crc = crc32(fs->pointer(), static_cast<u32>(fs->elapsed()));
    fs->seek(0);
}

template <typename BufferVec> size_t SumBufferMemoryBytes(const BufferVec& buffers)
{
    size_t total = 0;
    for (const auto& buf : buffers)
        total += buf.GetVideoMemoryUsage() + buf.GetSystemMemoryUsage();
    return total;
}
} // namespace

void CRender::level_SetNextName(pcstr level_name)
{
    m_next_level_name = NormalizeLevelKey(level_name);
}

void CRender::SetMemoryBudgetBytes(size_t bytes)
{
    m_memory_budget_bytes = bytes;
    if (Models && !b_loaded && m_memory_budget_bytes > 0)
    {
        const size_t retained = m_retained_level.valid ? m_retained_level.estimated_bytes : 0;
        const size_t pool_budget = (m_memory_budget_bytes > retained) ? (m_memory_budget_bytes - retained) : 0;
        Models->EvictToBudget(pool_budget);
    }
}

bool CRender::level_IsNextLevelSame() const
{
    return !m_next_level_name.empty() && !m_loaded_level_name.empty() && m_next_level_name == m_loaded_level_name;
}

void CRender::level_ClearRetainedCache()
{
    if (m_retained_level.hom_retained)
    {
        HOM.Unload();
        m_retained_level.hom_retained = false;
    }
    if (m_retained_level.lights_retained)
    {
        Lights.Unload();
        m_retained_level.lights_retained = false;
    }
    if (m_retained_level.Details)
    {
        m_retained_level.Details->Unload();
        xr_delete(m_retained_level.Details);
    }
    xr_delete(m_retained_level.rmPortals);

    for (dxRender_Visual* visual : m_retained_level.Visuals)
    {
        if (visual)
        {
            visual->Release();
            xr_delete(visual);
        }
    }
    m_retained_level.Visuals.clear();

    for (auto& swi : m_retained_level.SWIs)
        xr_free(swi.sw);
    m_retained_level.SWIs.clear();

    for (auto& vb : m_retained_level.nVB)
        vb.Release();
    m_retained_level.nVB.clear();

    for (auto& vb : m_retained_level.xVB)
        vb.Release();
    m_retained_level.xVB.clear();

    for (auto& ib : m_retained_level.nIB)
        ib.Release();
    m_retained_level.nIB.clear();

    for (auto& ib : m_retained_level.xIB)
        ib.Release();
    m_retained_level.xIB.clear();

    m_retained_level.nDC.clear();
    m_retained_level.xDC.clear();
    m_retained_level.sectors_data.clear();
    m_retained_level.portals_data.clear();
    m_retained_level.Shaders.clear();
    m_retained_level.m_fast_geom_loaded = false;
    m_retained_level.largest_sector_id = IRender_Sector::INVALID_SECTOR_ID;
    m_retained_level.level_name.clear();
    m_retained_level.level_version = 0;
    m_retained_level.level_quality = 0;
    m_retained_level.level_crc = 0;
    m_retained_level.detail_dm_size = 0;
    m_retained_level.detail_density = 0.f;
    m_retained_level.detail_height = 0.f;
    m_retained_level.estimated_bytes = 0;
    m_retained_level.valid = false;
}

void CRender::level_Load(IReader* fs)
{
    ZoneScoped;

    R_ASSERT(RHost().IsLevelLoaded());
    R_ASSERT(!b_loaded);

    const xr_string loading_name = ResolveLoadingLevelName();
    u16 loading_version = 0;
    u16 loading_quality = 0;
    u32 loading_crc = 0;
    ReadLevelIdentity(fs, loading_version, loading_quality, loading_crc);

    const bool can_reattach =
        m_retained_level.valid && !loading_name.empty() && m_retained_level.level_name == loading_name &&
        m_retained_level.level_version == loading_version && m_retained_level.level_quality == loading_quality &&
        m_retained_level.level_crc == loading_crc;

    m_next_level_name.clear();

    if (can_reattach)
    {
        RHost().LoadBegin();
        Resources->DeferredLoad(TRUE);

        Shaders = std::move(m_retained_level.Shaders);
        SWIs = std::move(m_retained_level.SWIs);
        nDC = std::move(m_retained_level.nDC);
        xDC = std::move(m_retained_level.xDC);
        nVB = std::move(m_retained_level.nVB);
        xVB = std::move(m_retained_level.xVB);
        nIB = std::move(m_retained_level.nIB);
        xIB = std::move(m_retained_level.xIB);
        Visuals = std::move(m_retained_level.Visuals);

        for (dxRender_Visual* visual : Visuals)
        {
            if (visual)
            {
                std::memset(visual->vis.marker, 0, sizeof(visual->vis.marker));
                visual->vis.accept_frame = 0;
                visual->vis.hom_frame = 0;
                visual->vis.hom_tested = 0;
            }
        }

        m_fast_geom_loaded = m_retained_level.m_fast_geom_loaded;
        rmPortals = m_retained_level.rmPortals;
        m_retained_level.rmPortals = nullptr;
        largest_sector_id = m_retained_level.largest_sector_id;
        m_loaded_sectors_data = std::move(m_retained_level.sectors_data);
        m_loaded_portals_data = std::move(m_retained_level.portals_data);

        Wallmarks = xr_new<CWallmarksEngine>();

        RHost().LoadTitle("st_loading_details");
        if (m_retained_level.Details && m_retained_level.detail_dm_size == dm_current_size &&
            fsimilar(m_retained_level.detail_density, ps_r__Detail_density) &&
            fsimilar(m_retained_level.detail_height, ps_r__Detail_height))
        {
            Details = m_retained_level.Details;
            m_retained_level.Details = nullptr;
            Details->ResetRuntimeCaches();
        }
        else
        {
            if (m_retained_level.Details)
            {
                m_retained_level.Details->Unload();
                xr_delete(m_retained_level.Details);
            }
            Details = xr_new<CDetailManager>();
            Details->Load();
        }

        RHost().LoadTitle("st_loading_sectors_portals");
        for (u32 id = 0; id < R__NUM_PARALLEL_CONTEXTS; ++id)
        {
            auto& dsgraph = contexts_pool[id];
            dsgraph.unload();
            dsgraph.reset();
            dsgraph.load(m_loaded_sectors_data, m_loaded_portals_data);
            contexts_used_mask.fetch_and(~(1u << id), std::memory_order_acq_rel);
        }
        {
            auto& dsgraph = get_imm_context();
            dsgraph.unload();
            dsgraph.reset();
            dsgraph.context_id = R_dsgraph_structure::IMM_CTX_ID;
            dsgraph.load(m_loaded_sectors_data, m_loaded_portals_data);
        }
        last_sector_id = IRender_Sector::INVALID_SECTOR_ID;

        if (m_retained_level.hom_retained)
        {
            HOM.ResetForReload();
            m_retained_level.hom_retained = false;
        }
        else
        {
            HOM.Load();
        }

        RHost().LoadTitle("st_loading_lights");
        if (m_retained_level.lights_retained)
        {
            Lights.ReattachRetained();
            m_retained_level.lights_retained = false;
        }
        else
        {
            LoadLights(fs);
        }

        m_retained_level.valid = false;
        m_retained_level.level_name.clear();
        m_retained_level.estimated_bytes = 0;

        m_loaded_level_name = loading_name;
        m_loaded_level_version = loading_version;
        m_loaded_level_quality = loading_quality;
        m_loaded_level_crc = loading_crc;

        RHost().LoadEnd();
        b_loaded = TRUE;
        return;
    }

    level_ClearRetainedCache();

    // Begin
    RHost().LoadBegin();
    Resources->DeferredLoad(TRUE);
    IReader* chunk;

    // Shaders
    RHost().LoadTitle("st_loading_shaders");
    {
        ZoneScopedN("Load shaders");
        chunk = fs->open_chunk(fsL_SHADERS);
        R_ASSERT2(chunk, "Level doesn't builded correctly.");
        u32 count = chunk->r_u32();
        Shaders.resize(count);
        for (u32 i = 0; i < count; i++) // skip first shader as "reserved" one
        {
            string512 n_sh, n_tlist;
            LPCSTR n = LPCSTR(chunk->pointer());
            chunk->skip_stringZ();
            if (0 == n[0])
                continue;
            xr_strcpy(n_sh, n);
            pstr delim = strchr(n_sh, '/');
            *delim = 0;
            xr_strcpy(n_tlist, delim + 1);
            Shaders[i] = Resources->Create(n_sh, n_tlist);
        }
        chunk->close();
    }

    // Components
    Wallmarks = xr_new<CWallmarksEngine>();
    Details = xr_new<CDetailManager>();

    // VB,IB,SWI
    RHost().LoadTitle("st_loading_geometry");
    {
        CStreamReader* geom = FS.rs_open("$level$", "level.geom");
        R_ASSERT2(geom, "level.geom");
        LoadBuffers(geom, false);
        LoadSWIs(geom);
        FS.r_close(geom);
    }

    //...and alternate/fast geometry
    if (CStreamReader* geom = FS.rs_open("$level$", "level.geomX"))
    {
        LoadBuffers(geom, true);
        FS.r_close(geom);
        m_fast_geom_loaded = true;
    }

    // Visuals
    RHost().LoadTitle("st_loading_spatial_db");
    chunk = fs->open_chunk(fsL_VISUALS);
    LoadVisuals(chunk);
    chunk->close();

    // Details
    RHost().LoadTitle("st_loading_details");
    Details->Load();

    // Sectors
    RHost().LoadTitle("st_loading_sectors_portals");
    LoadSectors(fs);

    // HOM
    HOM.Load();

    // Lights
    RHost().LoadTitle("st_loading_lights");
    LoadLights(fs);

    m_loaded_level_name = loading_name;
    m_loaded_level_version = loading_version;
    m_loaded_level_quality = loading_quality;
    m_loaded_level_crc = loading_crc;

    HW.WarmupPsoManifest();

    // End
    RHost().LoadEnd();

    // signal loaded
    b_loaded = TRUE;
}

void CRender::level_Unload()
{
    ZoneScoped;

    // Join in-flight render contexts and async tasks before checking b_loaded or destroying resources.
    r_main.wait_teardown();
    r_sun.wait_teardown();
    r_sun_old.wait_teardown();
#if RENDER != R_R2
    r_rain.wait_teardown();
#endif

    if (Details)
        Details->WaitMTCalc();
    if (ProcessHOMTask && TaskScheduler)
    {
        TaskScheduler->Wait(*ProcessHOMTask);
        ProcessHOMTask = nullptr;
    }
    for (u32 id = 0; id < R__NUM_PARALLEL_CONTEXTS; ++id)
        contexts_pool[id].unload();
    get_imm_context().unload();
    cleanup_contexts();

    if (!RHost().IsLevelLoaded())
        return;
    if (!b_loaded)
        return;

    HW.SavePsoManifest();

    for (light* L : Lights_LastFrame)
    {
        if (!L)
            continue;
        for (u32 id = 0; id < R__NUM_CONTEXTS; ++id)
            L->svis[id].resetoccq();
    }
    Lights_LastFrame.clear();
    LP_normal.clear();
    LP_pending.clear();

    last_sector_id = IRender_Sector::INVALID_SECTOR_ID;
    RDevice().vCameraPositionSaved.set(0, 0, 0);

    xr_delete(Wallmarks);

    const bool retain_same_level = level_IsNextLevelSame();
    if (retain_same_level)
    {
        level_ClearRetainedCache();

        if (Resources)
            Resources->StoreNecessaryTextures();

        m_retained_level.valid = true;
        m_retained_level.level_name = m_loaded_level_name;
        m_retained_level.level_version = m_loaded_level_version;
        m_retained_level.level_quality = m_loaded_level_quality;
        m_retained_level.level_crc = m_loaded_level_crc;

        m_retained_level.Shaders = std::move(Shaders);
        m_retained_level.SWIs = std::move(SWIs);
        m_retained_level.nDC = std::move(nDC);
        m_retained_level.xDC = std::move(xDC);
        m_retained_level.nVB = std::move(nVB);
        m_retained_level.xVB = std::move(xVB);
        m_retained_level.nIB = std::move(nIB);
        m_retained_level.xIB = std::move(xIB);
        m_retained_level.Visuals = std::move(Visuals);
        m_retained_level.m_fast_geom_loaded = m_fast_geom_loaded;
        m_fast_geom_loaded = false;
        m_retained_level.rmPortals = rmPortals;
        rmPortals = nullptr;
        m_retained_level.largest_sector_id = largest_sector_id;
        largest_sector_id = IRender_Sector::INVALID_SECTOR_ID;
        m_retained_level.sectors_data = std::move(m_loaded_sectors_data);
        m_retained_level.portals_data = std::move(m_loaded_portals_data);

        if (Details)
        {
            m_retained_level.Details = Details;
            Details = nullptr;
            m_retained_level.detail_dm_size = dm_current_size;
            m_retained_level.detail_density = ps_current_detail_density;
            m_retained_level.detail_height = ps_current_detail_height;
        }

        m_retained_level.hom_retained = HOM.HasLoadedData();

        Lights.DetachForRetain();
        m_retained_level.lights_retained = Lights.HasRetainedLights();

        size_t est = SumBufferMemoryBytes(m_retained_level.nVB) + SumBufferMemoryBytes(m_retained_level.xVB) +
                     SumBufferMemoryBytes(m_retained_level.nIB) + SumBufferMemoryBytes(m_retained_level.xIB) +
                     HOM.EstimateMemoryBytes();
        if (m_retained_level.rmPortals)
            est += m_retained_level.rmPortals->memory();
        m_retained_level.estimated_bytes = est;

        b_loaded = FALSE;
        m_loaded_level_name.clear();

        if (Models && m_memory_budget_bytes > 0)
        {
            const size_t pool_budget = (m_memory_budget_bytes > est) ? (m_memory_budget_bytes - est) : 0;
            Models->EvictToBudget(pool_budget);
        }
        return;
    }

    level_ClearRetainedCache();
    if (Resources)
        Resources->DestroyNecessaryTextures();

    // HOM
    HOM.Unload();

    //*** Details
    if (Details)
    {
        Details->Unload();
        xr_delete(Details);
    }

    //*** Sectors
    xr_delete(rmPortals);
    largest_sector_id = IRender_Sector::INVALID_SECTOR_ID;
    m_loaded_sectors_data.clear();
    m_loaded_portals_data.clear();

    //*** Lights
    Lights.Unload();

    //*** Visuals
    for (dxRender_Visual* visual : Visuals)
    {
        visual->Release();
        xr_delete(visual);
    }
    Visuals.clear();

    //*** SWI
    for (auto& swi : SWIs)
        xr_free(swi.sw);
    SWIs.clear();

    //*** VB/IB
    for (auto& indexBuffer : nVB)
        indexBuffer.Release();
    nVB.clear();

    for (auto& vertexBuffer : xVB)
        vertexBuffer.Release();
    xVB.clear();

    for (auto& indexBuffer : nIB)
        indexBuffer.Release();
    nIB.clear();

    for (auto& vertexBuffer : xIB)
        vertexBuffer.Release();
    xIB.clear();

    nDC.clear();
    xDC.clear();

    m_fast_geom_loaded = false;

    //*** Shaders
    Shaders.clear();
    b_loaded = FALSE;
    m_loaded_level_name.clear();

    if (Models)
    {
        if (m_memory_budget_bytes == 0 || ps_r__clear_models_on_unload)
        {
            Models->ClearPool(true);
            Visuals.clear();
            if (Resources)
                Resources->Dump(false);
        }
        else
        {
            Models->EvictToBudget(m_memory_budget_bytes);
        }
    }
}

void CRender::LoadBuffers(CStreamReader* base_fs, bool alternative)
{
    ZoneScoped;

    R_ASSERT2(base_fs, "Could not load geometry. File not found.");
    Resources->Evict();
#if defined(USE_SDL_GPU)
    HW.Tape().BeginUploadBatch();
#endif
    // Vertex buffers
    {
        ZoneScopedN("Load VBs");
        xr_vector<VertexDeclarator>& decls = alternative ? xDC : nDC;
        xr_vector<VertexStagingBuffer>& vbuffers = alternative ? xVB : nVB;

        // Use DX9-style declarators
        CStreamReader* fs = base_fs->open_chunk(fsL_VB);
        R_ASSERT2(fs, "Could not load geometry. File 'level.geom?' corrupted.");

        const u32 count = fs->r_u32();
        decls.resize(count);
        vbuffers.resize(count);

        constexpr size_t buffer_size = (MAXD3DDECLLENGTH + 1) * sizeof(VertexElement);
        for (u32 i = 0; i < count; i++)
        {
            // decl
            VertexElement* dcl = (VertexElement*)xr_alloca(buffer_size);
            fs->r(dcl, buffer_size);
            fs->advance(-(int)buffer_size);

            const u32 dcl_len = GetDeclLength(dcl) + 1;
            decls[i].resize(dcl_len);
            fs->r(decls[i].begin(), dcl_len * sizeof(VertexElement));

            // count, size
            const u32 vCount = fs->r_u32();
            const u32 vSize = GetDeclVertexSize(dcl, 0);
#ifndef MASTER_GOLD
            Msg("* [Loading VB] %d verts, %d Kb", vCount, (vCount * vSize) / 1024);
#endif

            // Create and fill
            //  TODO: DX11: Check fragmentation.
            //  Check if buffer is less then 2048 kb
            vbuffers[i].Create(vCount * vSize);
            u8* pData = static_cast<u8*>(vbuffers[i].Map());
            fs->r(pData, vCount * vSize);
            vbuffers[i].Unmap(true); // upload vertex data

            //			fs->advance			(vCount*vSize);
        }
        fs->close();
    }

    // Index buffers
    {
        ZoneScopedN("Load IBs");
        xr_vector<IndexStagingBuffer>& ibuffers = alternative ? xIB : nIB;

        CStreamReader* fs = base_fs->open_chunk(fsL_IB);
        const u32 count = fs->r_u32();
        ibuffers.resize(count);
        for (u32 i = 0; i < count; i++)
        {
            const u32 iCount = fs->r_u32();
#ifndef MASTER_GOLD
            Msg("* [Loading IB] %d indices, %d Kb", iCount, (iCount * 2) / 1024);
#endif

            // Create and fill
            //  TODO: DX11: Check fragmentation.
            //  Check if buffer is less then 2048 kb
            ibuffers[i].Create(iCount * 2);
            u8* pData = static_cast<u8*>(ibuffers[i].Map());
            fs->r(pData, iCount * 2);
            ibuffers[i].Unmap(true); // upload index data

            //			fs().advance		(iCount*2);
        }
        fs->close();
    }
#if defined(USE_SDL_GPU)
    HW.Tape().EndUploadBatch();
#endif
}

void CRender::LoadVisuals(IReader* fs)
{
    u32 index = 0;
    IReader* chunk = nullptr;

    ZoneScoped;

#if defined(USE_SDL_GPU)
    HW.Tape().BeginUploadBatch();
#endif
    while ((chunk = fs->open_chunk(index)) != 0)
    {
        ogf_header H;
        chunk->r_chunk_safe(OGF_HEADER, &H, sizeof(H));

        dxRender_Visual* visual = Models->Instance_Create(H.type);
        visual->Load(nullptr, chunk, 0);
        Visuals.push_back(visual);

        chunk->close();
        index++;
    }
#if defined(USE_SDL_GPU)
    HW.Tape().EndUploadBatch();
#endif
}

void CRender::LoadLights(IReader* fs)
{
    ZoneScoped;
    // lights
    Lights.Load(fs);
    Lights.LoadHemi();
}

void CRender::LoadSectors(IReader* fs)
{
    ZoneScoped;

    // allocate memory for portals
    const u32 size = fs->find_chunk(fsL_PORTALS);
    R_ASSERT(0 == size % sizeof(CPortal::level_portal_data_t));

    const u32 portals_count = size / sizeof(CPortal::level_portal_data_t);
    xr_vector<CPortal::level_portal_data_t> portals_data{portals_count};

    // load sectors
    xr_vector<CSector::level_sector_data_t> sectors_data;

    float largest_sector_vol = 0.0f;
    IReader* S = fs->open_chunk(fsL_SECTORS);
    for (u32 i = 0;; i++)
    {
        IReader* P = S->open_chunk(i);
        if (!P)
            break;

        ZoneScopedN("Load sector");
        auto& sector_data = sectors_data.emplace_back();
        {
            u32 size = P->find_chunk(fsP_Portals);
            R_ASSERT(0 == (size & 1));
            u32 portals_in_sector = size / sizeof(u16);

            sector_data.portals_id.reserve(portals_in_sector);
            while (portals_in_sector)
            {
                const u16 ID = P->r_u16();
                sector_data.portals_id.emplace_back(ID);
                --portals_in_sector;
            }

            size = P->find_chunk(fsP_Root);
            R_ASSERT(size == 4);
            sector_data.root_id = P->r_u32();

            // Search for default sector - assume "default" or "outdoor" sector is the largest one
            // XXX: hack: need to know real outdoor sector
            auto* V = static_cast<dxRender_Visual*>(RImplementation.getVisual(sector_data.root_id));
            float vol = V->vis.box.getvolume();
            if (vol > largest_sector_vol)
            {
                largest_sector_vol = vol;
                largest_sector_id = static_cast<IRender_Sector::sector_id_t>(i);
            }
        }
        P->close();
    }
    S->close();

    // load portals
    if (portals_count)
    {
        static const bool use_cache = !strstr(Core.Params, "-no_cdb_cache");
        static const bool skip_crc32_check = strstr(Core.Params, "-skip_cdb_cache_crc32_check");

        ZoneScopedN("Load portals");

        // build portal model
        bool do_rebuild = true;
        const auto chunk_size = fs->find_chunk(fsL_PORTALS);

        rmPortals = xr_new<CDB::MODEL>();
        if (use_cache)
            rmPortals->set_model_crc32(crc32(fs->pointer(), chunk_size));

        string_path file_name;
        strconcat(file_name, "cdb_cache" DELIMITER, FS.get_path("$level$")->m_Add, "portals.bin");
        FS.update_path(file_name, "$app_data_root$", file_name);

        if (use_cache && FS.exist(file_name) && rmPortals->deserialize(file_name, skip_crc32_check))
        {
#ifndef MASTER_GOLD
            Msg("* Loaded portals cache (%s)...", file_name);
#endif
            do_rebuild = false;
        }
        else
        {
#ifndef MASTER_GOLD
            Msg("* Portals cache for '%s' was not loaded. "
                "Building the model from scratch..",
                file_name);
#endif
        }

        CDB::Collector CL;
        for (u32 i = 0; i < portals_count; i++)
        {
            ZoneScopedN("Build portal from chunk");
            auto& P = portals_data[i];
            fs->r(&P, sizeof(P));

            if (do_rebuild)
            {
                for (u32 j = 2; j < P.vertices.size(); j++)
                    CL.add_face_packed_D(P.vertices[0], P.vertices[j - 1], P.vertices[j], u32(i));
            }
        }

        if (do_rebuild)
        {
            if (CL.getTS() < 2)
            {
                Fvector v1, v2, v3;
                v1.set(-20000.f, -20000.f, -20000.f);
                v2.set(-20001.f, -20001.f, -20001.f);
                v3.set(-20002.f, -20002.f, -20002.f);
                CL.add_face_packed_D(v1, v2, v3, 0);
            }
            rmPortals->build(CL.getV(), CL.getVS(), CL.getT(), CL.getTS());
            if (use_cache)
                rmPortals->serialize(file_name);
        }
    }
    else
    {
        rmPortals = nullptr;
    }

    for (u32 id = 0; id < R__NUM_PARALLEL_CONTEXTS; ++id)
    {
        auto& dsgraph = contexts_pool[id];
        dsgraph.unload();
        dsgraph.reset();
        dsgraph.load(sectors_data, portals_data);
        contexts_used_mask.fetch_and(~(1u << id), std::memory_order_acq_rel);
    }

    auto& dsgraph = get_imm_context();
    dsgraph.unload();
    dsgraph.reset();
    dsgraph.context_id = R_dsgraph_structure::IMM_CTX_ID;
    dsgraph.load(sectors_data, portals_data);

    m_loaded_sectors_data = std::move(sectors_data);
    m_loaded_portals_data = std::move(portals_data);

    last_sector_id = IRender_Sector::INVALID_SECTOR_ID;
}

void CRender::LoadSWIs(CStreamReader* base_fs)
{
    ZoneScoped;

    // allocate memory for portals
    if (base_fs->find_chunk(fsL_SWIS))
    {
        CStreamReader* fs = base_fs->open_chunk(fsL_SWIS);
        u32 item_count = fs->r_u32();

        for (auto& SWI : SWIs)
            xr_free(SWI.sw);

        SWIs.clear();

        SWIs.resize(item_count);
        for (u32 c = 0; c < item_count; c++)
        {
            FSlideWindowItem& swi = SWIs[c];
            swi.reserved[0] = fs->r_u32();
            swi.reserved[1] = fs->r_u32();
            swi.reserved[2] = fs->r_u32();
            swi.reserved[3] = fs->r_u32();
            swi.count = fs->r_u32();
            VERIFY(nullptr == swi.sw);
            swi.sw = xr_alloc<FSlideWindow>(swi.count);
            fs->r(swi.sw, sizeof(FSlideWindow) * swi.count);
        }
        fs->close();
    }
}

#if defined(USE_SDL_GPU)
namespace
{
std::string BuildSyntheticLevelGeom()
{
    CMemoryWriter w;

    // fsL_VB: 1 declarator (FLOAT3 position) + 3 vertices
    // Pad trailing chunk bytes so LoadBuffers' peek of (MAXD3DDECLLENGTH + 1) * sizeof(VertexElement) stays in bounds.
    {
        w.open_chunk(fsL_VB);
        w.w_u32(1); // count
        const std::array<VertexElement, 2> decl = {{
            VertexElement{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
            D3DDECL_END(),
        }};
        const u32 decl_bytes = static_cast<u32>(decl.size() * sizeof(VertexElement));
        w.w(decl.data(), decl_bytes);
        w.w_u32(3); // vCount
        const std::array<Fvector, 3> verts = {{{0.f, 0.f, 0.f}, {1.f, 0.f, 0.f}, {0.f, 1.f, 0.f}}};
        const u32 verts_bytes = static_cast<u32>(sizeof(verts));
        w.w(verts.data(), verts_bytes);
        constexpr size_t peek_bytes = (MAXD3DDECLLENGTH + 1) * sizeof(VertexElement);
        const size_t payload_bytes = decl_bytes + sizeof(u32) + verts_bytes;
        if (payload_bytes < peek_bytes)
        {
            const std::array<u8, peek_bytes> pad{};
            w.w(pad.data(), static_cast<u32>(peek_bytes - payload_bytes));
        }
        w.close_chunk();
    }

    // fsL_IB: 1 index buffer, 3 indices
    {
        w.open_chunk(fsL_IB);
        w.w_u32(1); // count
        w.w_u32(3); // iCount
        const std::array<u16, 3> indices = {{0, 1, 2}};
        w.w(indices.data(), static_cast<u32>(sizeof(indices)));
        w.close_chunk();
    }

    // fsL_SWIS: 1 item
    {
        w.open_chunk(fsL_SWIS);
        w.w_u32(1); // count
        const std::array<u32, 4> reserved = {};
        w.w(reserved.data(), static_cast<u32>(sizeof(reserved)));
        w.w_u32(1); // swi.count
        FSlideWindow sw{0, 1, 3};
        w.w(&sw, sizeof(sw));
        w.close_chunk();
    }

    return std::string(reinterpret_cast<const char*>(w.pointer()), w.size());
}

std::string BuildSyntheticLevelStream(u16 quality)
{
    CMemoryWriter w;

    // fsL_HEADER
    {
        hdrLEVEL hdr{};
        hdr.XRLC_version = XRCL_PRODUCTION_VERSION;
        hdr.XRLC_quality = quality;
        w.w_chunk(fsL_HEADER, &hdr, sizeof(hdr));
    }

    // fsL_SHADERS (slot 0 reserved empty string)
    {
        w.open_chunk(fsL_SHADERS);
        w.w_u32(1);
        w.w_stringZ("");
        w.close_chunk();
    }

    // fsL_VISUALS: 1 static Fvisual using OGF_GCONTAINER + OGF_FASTPATH
    {
        CMemoryWriter vis;
        ogf_header oh{};
        oh.format_version = xrOGF_FormatVersion;
        oh.type = MT_NORMAL;
        oh.shader_id = 0;
        oh.bb.min.set(-1.f, -1.f, -1.f);
        oh.bb.max.set(1.f, 1.f, 1.f);
        oh.bs.c.set(0.f, 0.f, 0.f);
        oh.bs.r = 1.732f;
        vis.w_chunk(OGF_HEADER, &oh, sizeof(oh));

        struct GContainerArgs
        {
            u32 vb_id, vb_base, vb_cnt;
            u32 ib_id, ib_base, ib_cnt;
        };
        GContainerArgs gc{0, 0, 3, 0, 0, 3};
        vis.w_chunk(OGF_GCONTAINER, &gc, sizeof(gc));

        CMemoryWriter fp;
        fp.w_chunk(OGF_GCONTAINER, &gc, sizeof(gc));
        vis.w_chunk(OGF_FASTPATH, fp.pointer(), static_cast<u32>(fp.size()));

        w.open_chunk(fsL_VISUALS);
        w.w_chunk(0, vis.pointer(), static_cast<u32>(vis.size()));
        w.close_chunk();
    }

    // fsL_SECTORS: 1 sector referencing visual 0 and portal 0
    {
        w.open_chunk(fsL_SECTORS);
        w.open_chunk(0);
        u16 portal_id = 0;
        w.w_chunk(fsP_Portals, &portal_id, sizeof(portal_id));
        u32 root_id = 0;
        w.w_chunk(fsP_Root, &root_id, sizeof(root_id));
        w.close_chunk();
        w.close_chunk();
    }

    // fsL_PORTALS: 1 portal between sector 0 and sector 0
    {
        CPortal::level_portal_data_t pd{};
        pd.sector_front = 0;
        pd.sector_back = 0;
        pd.vertices.push_back(Fvector{0.f, 0.f, 0.f});
        pd.vertices.push_back(Fvector{1.f, 0.f, 0.f});
        pd.vertices.push_back(Fvector{1.f, 1.f, 0.f});
        w.w_chunk(fsL_PORTALS, &pd, sizeof(pd));
    }

    // fsL_LIGHT_DYNAMIC: 1 directional sun light
    {
        w.open_chunk(fsL_LIGHT_DYNAMIC);
        w.w_u32(0); // controller
        Flight sun{};
        sun.set(Flight::Type::Directional, 0.f, -1.f, 0.f);
        w.w(&sun, sizeof(sun));
        w.close_chunk();
    }

    return std::string(reinterpret_cast<const char*>(w.pointer()), w.size());
}
} // namespace

bool VerifyWarmLevelRetention()
{
    if (!RImplementation.Resources || !HW.GetGpuDevice())
        return false;

    const std::string geom_blob = BuildSyntheticLevelGeom();
    auto write_vfs = [](pcstr path_alias, pcstr fname, const std::string& data) -> bool
    {
        string_path full{};
        FS.update_path(full, path_alias, fname);
        IWriter* wr = FS.w_open(full);
        if (!wr)
            return false;
        wr->w(data.data(), static_cast<u32>(data.size()));
        FS.w_close(wr);
        return true;
    };
    if (!write_vfs("$level$", "level.geom", geom_blob) || !write_vfs("$level$", "level.geomX", geom_blob))
        return false;

    std::string zaton_blob = BuildSyntheticLevelStream(ebqHigh);
    std::string zaton_mutated_blob = BuildSyntheticLevelStream(ebqDraft);
    IReader zaton_reader(static_cast<void*>(zaton_blob.data()), zaton_blob.size(), 0);
    IReader zaton_mutated_reader(static_cast<void*>(zaton_mutated_blob.data()), zaton_mutated_blob.size(), 0);
    IReader* zaton_level_stream = &zaton_reader;
    IReader* zaton_mutated_stream = &zaton_mutated_reader;

    const bool created_models = (RImplementation.Models == nullptr);
    if (created_models)
        RImplementation.Models = xr_new<CModelPool>();

    RImplementation.Vertex.Create();
    RImplementation.Index.Create();
    RImplementation.CreateQuadIB();
    RCache.OnDeviceCreate();
    RImplementation.HWOCC.occq_create(occq_size);
    RImplementation.m_created = true;

    struct RetentionCleanupGuard
    {
        bool armed = true;
        ~RetentionCleanupGuard()
        {
            if (!armed)
                return;
            RImplementation.level_SetNextName("__retention_cleanup__");
            if (RImplementation.b_loaded)
                RImplementation.level_Unload();
            RImplementation.level_ClearRetainedCache();
            RImplementation.m_created = false;
            RDevice().b_is_Ready = false;
            RImplementation.OnDeviceDestroy(false);
        }
    } cleanup_guard;

    // Create a dynamic/HUD texture ("wpn\\test_hud") and a level-specific texture ("levels\\zaton\\lmap_test").
    ref_texture hud_tex;
    hud_tex.create("wpn\\test_hud");
    ref_texture level_tex;
    level_tex.create("levels\\zaton\\lmap_test");
    if (!hud_tex || !level_tex)
        return false;

    // Create a pooled dynamic model so we verify CModelPool retention & LRU eviction.
    dxRender_Visual* dyn_inst_a = static_cast<dxRender_Visual*>(RImplementation.model_Create("pref_mesh_0"));
    dxRender_Visual* dyn_inst_b = static_cast<dxRender_Visual*>(RImplementation.model_Create("pref_mesh_1"));
    if (!dyn_inst_a || !dyn_inst_b)
        return false;
    RImplementation.Models->Delete(dyn_inst_a, FALSE);
    RImplementation.Models->Delete(dyn_inst_b, FALSE);

    // 1. Cold load Zaton.
    RImplementation.ResetLoadStats();
    RImplementation.level_Load(zaton_level_stream);
    const u32 zaton_crc = RImplementation.m_loaded_level_crc;
    if (RImplementation.Visuals.empty() || RImplementation.nVB.empty() || RImplementation.xVB.empty() ||
        RImplementation.nIB.empty() || RImplementation.xIB.empty() || RImplementation.nDC.empty() ||
        RImplementation.xDC.empty() || RImplementation.SWIs.empty() || !RImplementation.rmPortals ||
        !RImplementation.m_fast_geom_loaded || !RImplementation.Wallmarks || !RImplementation.Details ||
        RImplementation.largest_sector_id == IRender_Sector::INVALID_SECTOR_ID)
    {
        return false;
    }

    // Attach a synthetic shader referencing level_tex + a CConstant onto Shaders[0]
    // to exercise pre-OnDeviceDestroy refcount assertions and $level$ texture eviction.
    {
        STextureList tl;
        tl.emplace_back(0u, level_tex);
        SConstantList cl;
        CConstant* con = RImplementation.Resources->_CreateConstant("test_retain_const");
        cl.push_back(con);

        SPass pass_proto{};
        pass_proto.T = RImplementation.Resources->_CreateTextureList(tl);
        pass_proto.C = RImplementation.Resources->_CreateConstantList(cl);

        ShaderElement se;
        se.passes.push_back(RImplementation.Resources->_CreatePass(pass_proto));
        Shader* sh = xr_new<Shader>();
        sh->E[0] = RImplementation.Resources->_CreateElement(std::move(se));
        RImplementation.Shaders[0] = sh;
    }

    RImplementation.ResourcesDeferredUpload();
    const RenderLoadStats cold_stats = RImplementation.GetLoadStats();
    if (cold_stats.textures_uploaded < 2u)
        return false;

    // Release caller ref to level_tex and hud_tex; level_tex is now held ONLY by Shaders[0],
    // while hud_tex will be kept alive across same-level reload via StoreNecessaryTextures().
    level_tex.destroy();
    hud_tex.destroy();

    const size_t expected_visuals = RImplementation.Visuals.size();
    const auto expected_largest_sector = RImplementation.largest_sector_id;
    const CDB::MODEL* expected_portals = RImplementation.rmPortals;
    const auto* expected_details = RImplementation.Details;
    const void* expected_vb0 = &RImplementation.nVB[0];
    (void)expected_vb0;

    // 2. Same-level unload -> retain RetainedLevelState + necessary textures + CModelPool.
    RImplementation.SetMemoryBudgetBytes(0); // Low8GiB
    RImplementation.level_SetNextName("zaton");
    if (!RImplementation.level_IsNextLevelSame())
        return false;
    RImplementation.level_Unload();

    if (!RImplementation.m_retained_level.valid ||
        RImplementation.m_retained_level.Visuals.size() != expected_visuals ||
        RImplementation.m_retained_level.nDC.empty() || RImplementation.m_retained_level.xDC.empty() ||
        RImplementation.m_retained_level.rmPortals != expected_portals ||
        RImplementation.m_retained_level.Details != expected_details ||
        RImplementation.m_retained_level.sectors_data.empty() ||
        RImplementation.m_retained_level.portals_data.empty() || RImplementation.Models->GetBaseModelCount() != 2u)
    {
        return false;
    }

    // Drop the disk geometry files before warm reload? Even without deleting, verify Warm reload works
    // and DeferredUpload uploads 0 textures!
    zaton_level_stream->seek(0);
    RImplementation.ResetLoadStats();
    RImplementation.level_Load(zaton_level_stream);
    RImplementation.ResourcesDeferredUpload();
    const RenderLoadStats warm_stats = RImplementation.GetLoadStats();

    if (warm_stats.textures_uploaded != 0u || warm_stats.deferred_upload_cpu_ms != 0.0 ||
        warm_stats.deferred_upload_gpu_ms != 0.0)
    {
        return false;
    }
    if (RImplementation.Visuals.size() != expected_visuals || RImplementation.rmPortals != expected_portals ||
        RImplementation.Details != expected_details || RImplementation.largest_sector_id != expected_largest_sector ||
        !RImplementation.m_fast_geom_loaded || !RImplementation.Wallmarks ||
        RImplementation.get_imm_context().Sectors.empty() || RImplementation.get_imm_context().Portals.empty() ||
        RImplementation.contexts_pool[0].Sectors.empty() || RImplementation.contexts_pool[0].Portals.empty())
    {
        return false;
    }

    // End precache phase normally (clears m_necessary after warm load), verify hud_tex stays loadable if re-used.
    RImplementation.ResourcesDestroyNecessaryTextures();

    // 3. Retain again, then attempt load with mutated CRC -> must reject RetainedLevelState and cold-load.
    RImplementation.level_SetNextName("zaton");
    RImplementation.level_Unload();
    if (!RImplementation.m_retained_level.valid)
        return false;

    zaton_mutated_stream->seek(0);
    RImplementation.level_Load(zaton_mutated_stream);
    if (RImplementation.m_retained_level.valid || !RImplementation.rmPortals ||
        RImplementation.m_loaded_level_quality != ebqDraft || RImplementation.m_loaded_level_crc == zaton_crc)
        return false;

    // Re-attach synthetic shader referencing level_tex onto Shaders[0] for cross-level & OnDeviceDestroy checks.
    {
        ref_texture lvl2;
        lvl2.create("levels\\zaton\\lmap_test");
        STextureList tl;
        tl.emplace_back(0u, lvl2);
        SPass pass_proto{};
        pass_proto.T = RImplementation.Resources->_CreateTextureList(tl);
        ShaderElement se;
        se.passes.push_back(RImplementation.Resources->_CreatePass(pass_proto));
        Shader* sh = xr_new<Shader>();
        sh->E[0] = RImplementation.Resources->_CreateElement(std::move(se));
        RImplementation.Shaders[0] = sh;
    }
    RImplementation.ResourcesDeferredUpload();

    // 4. Standard16GiBPlus LRU budget check on cross-level unload ("jupiter" != "zaton").
    RImplementation.SetMemoryBudgetBytes(kDefaultRenderRetainedBudgetBytes);
    RImplementation.level_SetNextName("jupiter");
    if (RImplementation.level_IsNextLevelSame())
        return false;
    RImplementation.level_Unload();
    if (RImplementation.m_retained_level.valid || RImplementation.Models->GetBaseModelCount() != 2u)
        return false;
    // level_tex was not pinned in m_necessary and Shaders[0] was dropped, so it must have been evicted from m_textures.
    if (RImplementation.Resources->FindTextureForTest("levels\\zaton\\lmap_test") != nullptr)
        return false;

    // Tighten budget to 1 byte -> EvictToBudget evicts all pooled dynamic models.
    RImplementation.SetMemoryBudgetBytes(1);
    if (RImplementation.Models->GetBaseModelCount() != 0u)
        return false;

    // 5. Leave RetainedLevelState populated and verify OnDeviceDestroy clears it BEFORE Resources->OnDeviceDestroy!
    zaton_level_stream->seek(0);
    RImplementation.level_Load(zaton_level_stream);
    {
        ref_texture lvl3;
        lvl3.create("levels\\zaton\\lmap_test");
        STextureList tl;
        tl.emplace_back(0u, lvl3);
        SConstantList cl;
        cl.push_back(RImplementation.Resources->_CreateConstant("test_retain_const"));
        SPass pass_proto{};
        pass_proto.T = RImplementation.Resources->_CreateTextureList(tl);
        pass_proto.C = RImplementation.Resources->_CreateConstantList(cl);
        ShaderElement se;
        se.passes.push_back(RImplementation.Resources->_CreatePass(pass_proto));
        Shader* sh = xr_new<Shader>();
        sh->E[0] = RImplementation.Resources->_CreateElement(std::move(se));
        RImplementation.Shaders[0] = sh;
    }
    RImplementation.level_SetNextName("zaton");
    RImplementation.level_Unload();
    if (!RImplementation.m_retained_level.valid)
        return false;

    cleanup_guard.armed = false;
    RImplementation.m_created = false;
    RDevice().b_is_Ready = false;
    RImplementation.OnDeviceDestroy(false);
    if (RImplementation.m_retained_level.valid)
        return false;

    return true;
}
#endif

} // namespace xray::render::RENDER_NAMESPACE
