#include "stdafx.h"

#include "ModelPool.h"

#include "materials/GameMtlLib.h"
#include "xrCore/Threading/ParallelFor.hpp"

#include <string>
#include <unordered_set>

#ifndef _EDITOR
#include "xrCore/FMesh.hpp"
#include "FHierrarhyVisual.h"
#include "SkeletonAnimated.h"
#include "FVisual.h"
#include "FProgressive.h"
#include "FSkinned.h"
#include "FLOD.h"
#include "FTreeVisual.h"
#include "ParticleGroup.h"
#include "ParticleEffect.h"
#else
#include "FMesh.h"
#include "FVisual.h"
#include "FProgressive.h"
#include "ParticleEffect.h"
#include "ParticleGroup.h"
#include "FSkinned.h"
#include "FHierrarhyVisual.h"
#include "SkeletonAnimated.h"
#include "IGame_Persistent.h"
#endif

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
void RegisterSkeletonMaterials(dxRender_Visual* V, u32 type)
{
    switch (type)
    {
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:
    {
        const u16 def_idx = GMLib.GetMaterialIdx("default_object");
        R_ASSERT2(GMLib.GetMaterialByIdx(def_idx)->Flags.is(SGameMtl::flDynamic), "'default_object' - must be dynamic");
        auto* K = static_cast<CKinematics*>(V);
        VERIFY(K);
        const u16 cnt = K->LL_BoneCount();
        for (u16 k = 0; k < cnt; k++)
        {
            CBoneData& bd = K->LL_GetData(k);
            if (bd.game_mtl_name.c_str())
            {
                bd.game_mtl_idx = GMLib.GetMaterialIdx(bd.game_mtl_name.c_str());
                R_ASSERT2(GMLib.GetMaterialByIdx(bd.game_mtl_idx)->Flags.is(SGameMtl::flDynamic),
                          "Required dynamic game material");
            }
            else
            {
                bd.game_mtl_idx = def_idx;
            }
        }
    }
    break;
    default:
        break;
    }
}
} // namespace

dxRender_Visual* CModelPool::Instance_Create(u32 type)
{
    dxRender_Visual* V = nullptr;

    // Check types
    switch (type)
    {
    case MT_NORMAL: // our base visual
        V = xr_new<Fvisual>();
        break;
    case MT_HIERRARHY:
        V = xr_new<FHierrarhyVisual>();
        break;
    case MT_PROGRESSIVE: // dynamic-resolution visual
        V = xr_new<FProgressive>();
        break;
    case MT_SKELETON_ANIM:
        V = xr_new<CKinematicsAnimated>();
        break;
    case MT_SKELETON_RIGID:
        V = xr_new<CKinematics>();
        break;
    case MT_SKELETON_GEOMDEF_PM:
        V = xr_new<CSkeletonX_PM>();
        break;
    case MT_SKELETON_GEOMDEF_ST:
        V = xr_new<CSkeletonX_ST>();
        break;
    case MT_PARTICLE_EFFECT:
        V = xr_new<PS::CParticleEffect>();
        break;
    case MT_PARTICLE_GROUP:
        V = xr_new<PS::CParticleGroup>();
        break;
#ifndef _EDITOR
    case MT_LOD:
        V = xr_new<FLOD>();
        break;
    case MT_TREE_ST:
        V = xr_new<FTreeVisual_ST>();
        break;
    case MT_TREE_PM:
        V = xr_new<FTreeVisual_PM>();
        break;
#endif
    default:
        FATAL("Unknown visual type");
        break;
    }
    R_ASSERT(V);
    V->Type = type;
    return V;
}

dxRender_Visual* CModelPool::Instance_Duplicate(dxRender_Visual* V)
{
    R_ASSERT(V);
    dxRender_Visual* N = Instance_Create(V->Type);
    N->Copy(V);
    N->Spawn();
    // inc ref counter
    for (xr_vector<ModelDef>::iterator I = Models.begin(); I != Models.end(); ++I)
        if (I->model == V)
        {
            I->refs++;
            break;
        }
    return N;
}

dxRender_Visual* CModelPool::Instance_Load(const char* N, BOOL allow_register)
{
    string_path fn;
    string_path name;

    // Add default ext if no ext at all
    if (nullptr == strext(N))
        strconcat(sizeof(name), name, N, ".ogf");
    else
        xr_strcpy(name, sizeof(name), N);

    // Load data from MESHES or LEVEL
    if (!FS.exist(N))
    {
        if (!FS.exist(fn, "$level$", name))
            if (!FS.exist(fn, "$game_meshes$", name))
            {
#ifdef _EDITOR
                Msg("! Can't find model file '%s'.", name);
                return 0;
#else
                xrDebug::Fatal(DEBUG_INFO, "Can't find model file '%s'.", name);
#endif
            }
    }
    else
    {
        xr_strcpy(fn, N);
    }

// Actual loading
#ifdef DEBUG
    if (bLogging)
        Msg("- Uncached model loading: %s", fn);
#endif // DEBUG

    IReader* data = FS.r_open(fn);
    dxRender_Visual* V = Instance_Load(N, data, allow_register);
    FS.r_close(data);
    return V;
}

dxRender_Visual* CModelPool::Instance_Load(LPCSTR name, IReader* data, BOOL allow_register)
{
    dxRender_Visual* V;

    ogf_header H;
    data->r_chunk_safe(OGF_HEADER, &H, sizeof(H));
    V = Instance_Create(H.type);
    V->Load(name, data, 0);

    RegisterSkeletonMaterials(V, H.type);

    // Registration
    if (allow_register)
        Instance_Register(name, V);
    return V;
}

void CModelPool::Instance_Register(LPCSTR N, dxRender_Visual* V)
{
    // Registration
    ModelDef M;
    M.name = N;
    M.model = V;
    Models.push_back(M);
}

void CModelPool::Destroy()
{
    // Pool
    Pool.clear();
    PoolUseSeq.clear();

    // Registry
    while (!Registry.empty())
    {
        REGISTRY_IT it = Registry.begin();
        dxRender_Visual* V = (dxRender_Visual*)it->first;
#ifdef _DEBUG
        Msg("ModelPool: Destroy object: '%s'", V->dbg_name.c_str());
#endif
        DeleteInternal(V, TRUE);
    }

    // Base/Reference
    for (auto& md : Models)
    {
        md.model->Release();
        xr_delete(md.model);
    }

    Models.clear();

    // cleanup motions container
    g_pMotionsContainer->clean(false);

    extern shared_str s_bones_array_const;
    s_bones_array_const = nullptr;
}

CModelPool::CModelPool()
{
    bLogging = TRUE;
    bForceDiscard = FALSE;
    bAllowChildrenDuplicate = TRUE;
    g_pMotionsContainer = xr_new<motions_container>();
}

CModelPool::~CModelPool()
{
    Destroy();
    xr_delete(g_pMotionsContainer);
}

dxRender_Visual* CModelPool::Instance_Find(LPCSTR N)
{
    dxRender_Visual* Model = nullptr;
    xr_vector<ModelDef>::iterator I;
    for (I = Models.begin(); I != Models.end(); ++I)
    {
        if (I->name[0] && 0 == xr_strcmp(I->name.c_str(), N))
        {
            Model = I->model;
            break;
        }
    }
    return Model;
}

dxRender_Visual* CModelPool::Create(const char* name, IReader* data)
{
#ifdef _EDITOR
    if (!name || !name[0])
        return 0;
#endif
    string_path low_name;
    VERIFY(xr_strlen(name) < sizeof(low_name));
    xr_strcpy(low_name, name);
    xr_strlwr(low_name);
    if (strext(low_name))
        *strext(low_name) = 0;
    //	Msg						("-CREATE %s",low_name);

    // 0. Search POOL
    POOL_IT it = Pool.find(low_name);
    if (it != Pool.end())
    {
        // 1. Instance found
        dxRender_Visual* Model = it->second;
        Model->Spawn();
        PoolUseSeq.erase(Model);
        Pool.erase(it);
        return Model;
    }
    else
    {
        // 1. Search for already loaded model (reference, base model)
        dxRender_Visual* Base = Instance_Find(low_name);

        if (nullptr == Base)
        {
            // 2. If not found
            bAllowChildrenDuplicate = FALSE;
            if (data)
                Base = Instance_Load(low_name, data, TRUE);
            else
                Base = Instance_Load(low_name, TRUE);
            bAllowChildrenDuplicate = TRUE;
#ifdef _EDITOR
            if (!Base)
                return 0;
#endif
        }
        // 3. If found - return (cloned) reference
        dxRender_Visual* Model = Instance_Duplicate(Base);
        Registry.emplace(Model, low_name);
        return Model;
    }
}

dxRender_Visual* CModelPool::CreateChild(LPCSTR name, IReader* data)
{
    string256 low_name;
    VERIFY(xr_strlen(name) < 256);
    xr_strcpy(low_name, name);
    xr_strlwr(low_name);
    if (strext(low_name))
        *strext(low_name) = 0;

    // 1. Search for already loaded model
    dxRender_Visual* Base = Instance_Find(low_name);
    //.	if (0==Base) Base	 	= Instance_Load(name,data,FALSE);
    if (nullptr == Base)
    {
        if (data)
            Base = Instance_Load(low_name, data, FALSE);
        else
            Base = Instance_Load(low_name, FALSE);
    }

    dxRender_Visual* Model = bAllowChildrenDuplicate ? Instance_Duplicate(Base) : Base;
    return Model;
}

void CModelPool::DeleteInternal(dxRender_Visual*& V, BOOL bDiscard)
{
    VERIFY(!RDevice().is_rendering);
    if (!V)
        return;
    V->Depart();
    if (bDiscard || bForceDiscard)
    {
        Discard(V, TRUE);
    }
    else
    {
        //
        REGISTRY_IT it = Registry.find(V);
        if (it != Registry.end())
        {
            // Registry entry found - move it to pool
            Pool.emplace(it->second, V);
            PoolUseSeq[V] = ++m_pool_seq;
        }
        else
        {
            // Registry entry not-found - just special type of visual / particles / etc.
            xr_delete(V);
        }
    }
    V = nullptr;
}

void CModelPool::Delete(dxRender_Visual*& V, BOOL bDiscard)
{
    if (nullptr == V)
        return;
    if (RDevice().is_rendering)
    {
        VERIFY(!bDiscard);
        std::scoped_lock<std::mutex> lock{m_delete_queue_mutex};
        ModelsToDelete.push_back(V);
    }
    else
    {
        DeleteInternal(V, bDiscard);
    }
    V = nullptr;
}

void CModelPool::DeleteQueue()
{
    xr_vector<dxRender_Visual*> batch;
    {
        std::scoped_lock<std::mutex> lock{m_delete_queue_mutex};
        batch.swap(ModelsToDelete);
    }
    for (u32 it = 0; it < batch.size(); it++)
        DeleteInternal(batch[it]);
}

void CModelPool::Discard(dxRender_Visual*& V, BOOL b_complete)
{
    PoolUseSeq.erase(V);
    //
    REGISTRY_IT it = Registry.find(V);
    if (it != Registry.end())
    {
        // Pool - OK

        // Base
        const shared_str& name = it->second;
        xr_vector<ModelDef>::iterator I = Models.begin();
        xr_vector<ModelDef>::iterator I_e = Models.end();

        for (; I != I_e; ++I)
        {
            if (I->name == name)
            {
                if (b_complete || strchr(name.c_str(), '#'))
                {
                    VERIFY(I->refs > 0);
                    I->refs--;
                    if (0 == I->refs)
                    {
                        bForceDiscard = TRUE;
                        I->model->Release();
                        xr_delete(I->model);
                        Models.erase(I);
                        bForceDiscard = FALSE;
                    }
                    break;
                }
                else
                {
                    if (I->refs > 0)
                        I->refs--;
                    break;
                }
            }
        }
        // Registry
        xr_delete(V);
        //.		xr_free			(name);
        Registry.erase(it);
    }
    else
    {
        // Registry entry not-found - just special type of visual / particles / etc.
        xr_delete(V);
    }
    V = nullptr;
}

void CModelPool::Prefetch()
{
    Logging(FALSE);
    // prefetch visuals
    string256 section;
    strconcat(sizeof(section), section, "prefetch_visuals_", RHost().GameTypeName());
    if (!pSettings || !pSettings->section_exist(section))
    {
        Logging(TRUE);
        return;
    }

    const CInifile::Sect& sect = pSettings->r_section(section);

    struct PrefetchEntry
    {
        string_path low_name{};
        string_path resolved_fn{};
        IReader* reader{};
    };

    xr_vector<PrefetchEntry> entries;
    entries.reserve(sect.Data.size());
    std::unordered_set<std::string> seen_names;
    seen_names.reserve(sect.Data.size());

    for (auto I = sect.Data.cbegin(); I != sect.Data.cend(); ++I)
    {
        pcstr name = I->first.c_str();
        if (!name || !name[0])
            continue;

        PrefetchEntry entry;
        VERIFY(xr_strlen(name) < sizeof(entry.low_name));
        xr_strcpy(entry.low_name, name);
        xr_strlwr(entry.low_name);
        if (strext(entry.low_name))
            *strext(entry.low_name) = 0;

        if (!seen_names.emplace(entry.low_name).second)
            continue;

        if (Pool.find(entry.low_name) != Pool.end() || Instance_Find(entry.low_name) != nullptr)
            continue;

        entries.push_back(entry);
    }

    auto open_ogf = [](PrefetchEntry& e)
    {
        string_path name;
        if (nullptr == strext(e.low_name))
            strconcat(sizeof(name), name, e.low_name, ".ogf");
        else
            xr_strcpy(name, sizeof(name), e.low_name);

        if (!FS.exist(e.low_name))
        {
            if (!FS.exist(e.resolved_fn, "$level$", name))
            {
                if (!FS.exist(e.resolved_fn, "$game_meshes$", name))
                    return;
            }
        }
        else
        {
            xr_strcpy(e.resolved_fn, e.low_name);
        }

        e.reader = FS.r_open(e.resolved_fn);
    };

    const bool use_mt = (g_engine_host && g_engine_host->IsMtJobSystemEnabled() && TaskScheduler &&
                         TaskScheduler->GetWorkersCount() > 1 && entries.size() > 1);
    if (use_mt)
    {
        xr_parallel_for(TaskRange<size_t>(0, entries.size(), 1),
                        [&](const TaskRange<size_t>& range)
                        {
                            for (size_t i = range.begin(); i != range.end(); ++i)
                                open_ogf(entries[i]);
                        });
    }
    else
    {
        for (auto& e : entries)
            open_ogf(e);
    }

#if defined(USE_SDL_GPU)
    HW.Tape().BeginUploadBatch();
#endif
    for (auto& e : entries)
    {
        if (Pool.find(e.low_name) != Pool.end() || Instance_Find(e.low_name) != nullptr)
        {
            if (e.reader)
                FS.r_close(e.reader);
            continue;
        }

        if (!e.reader)
        {
            dxRender_Visual* V = Create(e.low_name);
            Delete(V, FALSE);
            continue;
        }

        bAllowChildrenDuplicate = FALSE;
        dxRender_Visual* Base = Instance_Load(e.low_name, e.reader, TRUE);
        FS.r_close(e.reader);
        bAllowChildrenDuplicate = TRUE;

        if (Base)
        {
            dxRender_Visual* V = Instance_Duplicate(Base);
            Registry.emplace(V, e.low_name);
            Delete(V, FALSE);
        }
    }
#if defined(USE_SDL_GPU)
    HW.Tape().EndUploadBatch();
#endif
    Logging(TRUE);
}

void CModelPool::ClearPool(BOOL b_complete)
{
    for (auto& v : Pool)
        Discard(v.second, b_complete);
    Pool.clear();
    PoolUseSeq.clear();
}

static size_t EstimateVisualBytes(dxRender_Visual* ptr)
{
    if (!ptr)
        return 0;
    size_t total = sizeof(*ptr);
    if (Fvisual* vis_ptr = dynamic_cast<Fvisual*>(ptr))
    {
        if (vis_ptr->m_fast)
        {
            if (vis_ptr->m_fast->p_rm_Indices)
            {
                total += vis_ptr->m_fast->p_rm_Indices->GetVideoMemoryUsage();
                total += vis_ptr->m_fast->p_rm_Indices->GetSystemMemoryUsage();
            }
            if (vis_ptr->m_fast->p_rm_Vertices)
            {
                total += vis_ptr->m_fast->p_rm_Vertices->GetVideoMemoryUsage();
                total += vis_ptr->m_fast->p_rm_Vertices->GetSystemMemoryUsage();
            }
        }
    }
    if (FHierrarhyVisual* hier = dynamic_cast<FHierrarhyVisual*>(ptr))
    {
        for (dxRender_Visual* child : hier->children)
            total += EstimateVisualBytes(child);
    }
    if (CKinematics* kin = PCKinematics(ptr))
    {
        total += kin->mem_usage(false);
    }
    return total;
}

size_t CModelPool::EstimateMemoryBytes() const
{
    size_t total = 0;
    for (const auto& md : Models)
        total += EstimateVisualBytes(md.model);
    for (const auto& reg : Registry)
        total += EstimateVisualBytes(reg.first);
    return total;
}

void CModelPool::EvictToBudget(size_t budget_bytes)
{
    while (EstimateMemoryBytes() > budget_bytes && !Pool.empty())
    {
        auto victim_it = Pool.end();
        u64 oldest_seq = static_cast<u64>(-1);
        for (auto it = Pool.begin(); it != Pool.end(); ++it)
        {
            const auto seq_it = PoolUseSeq.find(it->second);
            const u64 seq = (seq_it != PoolUseSeq.end()) ? seq_it->second : 0;
            if (victim_it == Pool.end() || seq < oldest_seq)
            {
                oldest_seq = seq;
                victim_it = it;
            }
        }
        if (victim_it == Pool.end())
            break;
        dxRender_Visual* victim = victim_it->second;
        PoolUseSeq.erase(victim);
        Pool.erase(victim_it);
        Discard(victim, TRUE);
    }
}

dxRender_Visual* CModelPool::CreatePE(PS::CPEDef* source)
{
    PS::CParticleEffect* V = (PS::CParticleEffect*)Instance_Create(MT_PARTICLE_EFFECT);
    V->Compile(source);
    return V;
}

dxRender_Visual* CModelPool::CreatePG(PS::CPGDef* source)
{
    PS::CParticleGroup* V = (PS::CParticleGroup*)Instance_Create(MT_PARTICLE_GROUP);
    V->Compile(source);
    return V;
}

void CModelPool::dump()
{
    Log("--- model pool --- begin:");
    u32 sz = 0;
    u32 k = 0;
    for (xr_vector<ModelDef>::iterator I = Models.begin(); I != Models.end(); ++I)
    {
        CKinematics* K = PCKinematics(I->model);
        if (K)
        {
            u32 cur = K->mem_usage(false);
            sz += cur;
            Msg("#%3d: [%3d/%5d Kb] - %s", k++, I->refs, cur / 1024, I->name.c_str());
        }
    }
    Msg("--- models: %d, mem usage: %d Kb ", k, sz / 1024);
    sz = 0;
    k = 0;
    int free_cnt = 0;
    for (REGISTRY_IT it = Registry.begin(); it != Registry.end(); ++it)
    {
        CKinematics* K = PCKinematics((dxRender_Visual*)it->first);
        VERIFY(K);
        if (K)
        {
            u32 cur = K->mem_usage(true);
            sz += cur;
            bool b_free = (Pool.find(it->second) != Pool.end());
            if (b_free)
                ++free_cnt;
            Msg("#%3d: [%s] [%5d Kb] - %s", k++, (b_free) ? "free" : "used", cur / 1024, it->second.c_str());
        }
    }
    Msg("--- instances: %d, free %d, mem usage: %d Kb ", k, free_cnt, sz / 1024);
    Log("--- model pool --- end.");
}

void CModelPool::memory_stats(u32& vb_mem_video, u32& vb_mem_system, u32& ib_mem_video, u32& ib_mem_system)
{
    vb_mem_video = 0;
    vb_mem_system = 0;
    ib_mem_video = 0;
    ib_mem_system = 0;

    for (auto& md : Models)
    {
        dxRender_Visual* ptr = md.model;
        Fvisual* vis_ptr = dynamic_cast<Fvisual*>(ptr);

        if (vis_ptr == nullptr)
            continue;

        ib_mem_video += vis_ptr->m_fast->p_rm_Indices->GetVideoMemoryUsage();
        ib_mem_system += vis_ptr->m_fast->p_rm_Indices->GetSystemMemoryUsage();
        vb_mem_video += vis_ptr->m_fast->p_rm_Vertices->GetVideoMemoryUsage();
        vb_mem_system += vis_ptr->m_fast->p_rm_Vertices->GetSystemMemoryUsage();
    }
}

#if defined(USE_SDL_GPU)
bool VerifyModelPoolParallelPrefetch(const xr_vector<pcstr>& expected_names, pcstr skeleton_name)
{
    if (!HW.GetGpuDevice())
        return false;

    bool loaded_gmlib = false;
    if (skeleton_name && skeleton_name[0] && GMLib.CountMaterial() == 0)
    {
        CMemoryWriter w;
        w.open_chunk(GAMEMTLS_CHUNK_VERSION);
        w.w_u16(GAMEMTL_VERSION_COP);
        w.close_chunk();

        w.open_chunk(GAMEMTLS_CHUNK_AUTOINC);
        w.w_u32(1);
        w.w_u32(0);
        w.close_chunk();

        w.open_chunk(GAMEMTLS_CHUNK_MTLS);
        w.open_chunk(0);
        w.open_chunk(GAMEMTL_CHUNK_MAIN);
        w.w_u32(0);
        w.w_stringZ("default_object");
        w.close_chunk();
        w.open_chunk(GAMEMTL_CHUNK_FLAGS);
        w.w_u32(SGameMtl::flDynamic);
        w.close_chunk();
        w.open_chunk(GAMEMTL_CHUNK_PHYSICS);
        w.w_float(1.f);
        w.w_float(0.f);
        w.w_float(0.f);
        w.w_float(0.f);
        w.w_float(0.f);
        w.close_chunk();
        w.open_chunk(GAMEMTL_CHUNK_FACTORS);
        w.w_float(1.f);
        w.w_float(1.f);
        w.w_float(1.f);
        w.w_float(0.f);
        w.close_chunk();
        w.close_chunk();
        w.close_chunk();

        w.open_chunk(GAMEMTLS_CHUNK_MTLS_PAIR);
        w.close_chunk();

        if (IWriter* gw = FS.w_open("$game_data$", GAMEMTL_FILENAME))
        {
            gw->w(w.pointer(), static_cast<u32>(w.size()));
            FS.w_close(gw);
            GMLib.Load();
            loaded_gmlib = true;
        }
    }

    const bool created_pool = (RImplementation.Models == nullptr);
    if (created_pool)
        RImplementation.Models = xr_new<CModelPool>();

    RImplementation.models_Prefetch();

    xr_vector<dxRender_Visual*> base_ptrs;
    base_ptrs.reserve(expected_names.size());

    bool ok = true;
    for (pcstr raw_name : expected_names)
    {
        string_path low_name;
        xr_strcpy(low_name, raw_name);
        xr_strlwr(low_name);
        if (strext(low_name))
            *strext(low_name) = 0;

        dxRender_Visual* base = RImplementation.Models->Instance_Find(low_name);
        if (!base)
        {
            ok = false;
            break;
        }
        base_ptrs.push_back(base);
        dxRender_Visual* inst = RImplementation.Models->Create(raw_name);
        if (!inst)
        {
            ok = false;
            break;
        }
        RImplementation.Models->Delete(inst, FALSE);
    }

    if (ok && skeleton_name && skeleton_name[0])
    {
        string_path low_skel;
        xr_strcpy(low_skel, skeleton_name);
        xr_strlwr(low_skel);
        if (strext(low_skel))
            *strext(low_skel) = 0;

        dxRender_Visual* base = RImplementation.Models->Instance_Find(low_skel);
        IKinematics* kin = base ? base->dcast_PKinematics() : nullptr;
        if (!kin || kin->LL_BoneCount() == 0)
        {
            ok = false;
        }
        else
        {
            const u16 mtl_idx = kin->LL_GetData(0).game_mtl_idx;
            const SGameMtl* mtl = GMLib.GetMaterialByIdx(mtl_idx);
            if (!mtl || !mtl->Flags.is(SGameMtl::flDynamic))
                ok = false;
        }
    }

    // Second Prefetch() must skip all already-pooled entries without duplicating Models or Pool refs.
    if (ok)
    {
        RImplementation.models_Prefetch();
        for (size_t i = 0; i < expected_names.size(); ++i)
        {
            string_path low_name;
            xr_strcpy(low_name, expected_names[i]);
            xr_strlwr(low_name);
            if (strext(low_name))
                *strext(low_name) = 0;

            if (RImplementation.Models->Instance_Find(low_name) != base_ptrs[i])
            {
                ok = false;
                break;
            }
            dxRender_Visual* inst = RImplementation.Models->Create(expected_names[i]);
            if (!inst)
            {
                ok = false;
                break;
            }
            // Discard(TRUE) drops refs from 1 -> 0 and erases base ONLY if no duplicate ref was added.
            RImplementation.Models->Delete(inst, TRUE);
            if (RImplementation.Models->Instance_Find(low_name) != nullptr)
            {
                ok = false;
                break;
            }
        }
    }

    if (created_pool)
    {
        RImplementation.Models->ClearPool(TRUE);
        xr_delete(RImplementation.Models);
    }
    if (loaded_gmlib)
        GMLib.Unload();
    return ok;
}
#endif

#ifdef _EDITOR
IC bool _IsBoxVisible(dxRender_Visual* visual, const Fmatrix& transform)
{
    Fbox bb;
    bb.xform(visual->vis.box, transform);
    return RImplementation.occ_visible(bb);
}
IC bool _IsValidShader(dxRender_Visual* visual, u32 priority, bool strictB2F)
{
    if (visual->shader)
        return (priority == visual->shader->E[0]->flags.iPriority) &&
               (strictB2F == visual->shader->E[0]->flags.bStrictB2F);
    return false;
}

void CModelPool::Render(dxRender_Visual* m_pVisual, const Fmatrix& mTransform, int priority, bool strictB2F,
                        float m_fLOD)
{
    // render visual
    xr_vector<dxRender_Visual*>::iterator I, E;
    switch (m_pVisual->Type)
    {
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:
    {
        if (_IsBoxVisible(m_pVisual, mTransform))
        {
            CKinematics* pV = dynamic_cast<CKinematics*>(m_pVisual);
            VERIFY(pV);
            if (fis_zero(m_fLOD, EPS) && pV->m_lod)
            {
                if (_IsValidShader(pV->m_lod, priority, strictB2F))
                {
                    RCache.set_Shader(pV->m_lod->shader ? pV->m_lod->shader : EDevice.m_WireShader);
                    RCache.set_xform_world(mTransform);
                    pV->m_lod->Render(1.f);
                }
            }
            else
            {
                I = pV->children.begin();
                E = pV->children.end();
                for (; I != E; I++)
                {
                    if (_IsValidShader(*I, priority, strictB2F))
                    {
                        RCache.set_Shader((*I)->shader ? (*I)->shader : EDevice.m_WireShader);
                        RCache.set_xform_world(mTransform);
                        (*I)->Render(m_fLOD);
                    }
                }
            }
        }
    }
    break;
    case MT_HIERRARHY:
    {
        if (_IsBoxVisible(m_pVisual, mTransform))
        {
            FHierrarhyVisual* pV = dynamic_cast<FHierrarhyVisual*>(m_pVisual);
            VERIFY(pV);
            I = pV->children.begin();
            E = pV->children.end();
            for (; I != E; I++)
            {
                if (_IsValidShader(*I, priority, strictB2F))
                {
                    RCache.set_Shader((*I)->shader ? (*I)->shader : EDevice.m_WireShader);
                    RCache.set_xform_world(mTransform);
                    (*I)->Render(m_fLOD);
                }
            }
        }
    }
    break;
    case MT_PARTICLE_GROUP:
    {
        PS::CParticleGroup* pG = dynamic_cast<PS::CParticleGroup*>(m_pVisual);
        VERIFY(pG);
        //		if (_IsBoxVisible(m_pVisual,mTransform))
        {
            RCache.set_xform_world(mTransform);
            for (PS::CParticleGroup::SItemVecIt i_it = pG->items.begin(); i_it != pG->items.end(); i_it++)
            {
                xr_vector<dxRender_Visual*> visuals;
                i_it->GetVisuals(visuals);
                for (xr_vector<dxRender_Visual*>::iterator it = visuals.begin(); it != visuals.end(); it++)
                    Render(*it, Fidentity, priority, strictB2F, m_fLOD);
            }
        }
    }
    break;
    case MT_PARTICLE_EFFECT:
    {
        //		if (_IsBoxVisible(m_pVisual,mTransform))
        {
            if (_IsValidShader(m_pVisual, priority, strictB2F))
            {
                RCache.set_Shader(m_pVisual->shader ? m_pVisual->shader : EDevice.m_WireShader);
                RCache.set_xform_world(mTransform);
                m_pVisual->Render(m_fLOD);
            }
        }
    }
    break;
    default:
        if (_IsBoxVisible(m_pVisual, mTransform))
        {
            if (_IsValidShader(m_pVisual, priority, strictB2F))
            {
                RCache.set_Shader(m_pVisual->shader ? m_pVisual->shader : EDevice.m_WireShader);
                RCache.set_xform_world(mTransform);
                m_pVisual->Render(m_fLOD);
            }
        }
        break;
    }
}

void CModelPool::RenderSingle(dxRender_Visual* m_pVisual, const Fmatrix& mTransform, float m_fLOD)
{
    for (int p = 0; p < 4; p++)
    {
        Render(m_pVisual, mTransform, p, false, m_fLOD);
        Render(m_pVisual, mTransform, p, true, m_fLOD);
    }
}
void CModelPool::OnDeviceDestroy()
{
    Destroy();
}
#endif
} // namespace xray::render::RENDER_NAMESPACE
