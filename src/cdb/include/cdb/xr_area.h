#pragma once
#include "xr_collide_defs.h"
#include "Common/Noncopyable.hpp"
#include "xrXRC.h"
#include "xrCDB.h"
#include "xrCore/_sphere.h"
#include "math/_fbox.h"

#include <memory>

// fwd. decl.
class ISpatial;
class ISpatial_DB;
class ICollisionForm;
class IGameObject;
class Lock;

//-----------------------------------------------------------------------------------------------------------
// Debug visualisation sink for CObjectSpace (implemented by the renderer, injected by the game level).
// cdb only records spheres; it never owns or creates the implementation.
//-----------------------------------------------------------------------------------------------------------
class IObjectSpaceDebugRender
{
public:
    virtual ~IObjectSpaceDebugRender() = default;
    virtual void dbgRender() = 0;
    virtual void dbgReserveSphere(size_t count) = 0;
    virtual void dbgAddSphere(const Fsphere& sphere, u32 color) = 0;
};

//-----------------------------------------------------------------------------------------------------------
// Space Area
//-----------------------------------------------------------------------------------------------------------
#ifdef _MANAGED
class CObjectSpaceData
{
    // You should not try to create CObjectSpace in the managed environment.
    CObjectSpaceData() = delete;
};
#else
struct CObjectSpaceData
{
    thread_local static xrXRC xrc;
    thread_local static collide::rq_results r_temp;
    thread_local static xr_vector<ISpatial*> r_spatial;
};
#endif

struct hdrCFORM;
class CObjectSpace : protected CObjectSpaceData, public Noncopyable
{
    ISpatial_DB* SpatialSpace{};
    std::shared_ptr<CDB::MODEL> Static;
    Fbox m_BoundingVolume;
    IObjectSpaceDebugRender* m_debugRender{}; // not owned

private:
    void CreateInternal(const void* verts, const void* tris, const hdrCFORM& H, CDB::build_callback build_callback,
                        CDB::serialize_callback serialize_callback, CDB::deserialize_callback deserialize_callback,
                        CDB::remapping_materials_callback remapping_materials_callback, IReader* cacheStream,
                        u32 cform_crc32, u32 materials_crc32);
    bool _RayTest(const Fvector& start, const Fvector& dir, float range, collide::rq_target tgt,
                  collide::ray_cache* cache, IGameObject* ignore_object);
    bool _RayPick(const Fvector& start, const Fvector& dir, float range, collide::rq_target tgt, collide::rq_result& R,
                  IGameObject* ignore_object);
    bool _RayQuery(collide::rq_results& dest, const collide::ray_defs& rq, collide::rq_callback* cb, LPVOID user_data,
                   collide::test_callback* tb, IGameObject* ignore_object);
    bool _RayQuery2(collide::rq_results& dest, const collide::ray_defs& rq, collide::rq_callback* cb, LPVOID user_data,
                    collide::test_callback* tb, IGameObject* ignore_object);
    bool _RayQuery3(collide::rq_results& dest, const collide::ray_defs& rq, collide::rq_callback* cb, LPVOID user_data,
                    collide::test_callback* tb, IGameObject* ignore_object);

public:
    CObjectSpace(ISpatial_DB* spatialSpace);
    ~CObjectSpace();

    void Load(CDB::build_callback build_callback, CDB::serialize_callback serialize_callback,
              CDB::deserialize_callback deserialize_callback,
              CDB::remapping_materials_callback remapping_materials_callback);

    void Load(LPCSTR path, LPCSTR fname, CDB::build_callback build_callback, CDB::serialize_callback serialize_callback,
              CDB::deserialize_callback deserialize_callback,
              CDB::remapping_materials_callback remapping_materials_callback);

    void Load(IReader* R, CDB::build_callback build_callback, CDB::serialize_callback serialize_callback,
              CDB::deserialize_callback deserialize_callback,
              CDB::remapping_materials_callback remapping_materials_callback);

    void Create(const void* verts, const void* tris, const hdrCFORM& H, CDB::build_callback build_callback,
                CDB::serialize_callback serialize_callback, CDB::deserialize_callback deserialize_callback,
                CDB::remapping_materials_callback remapping_materials_callback, IReader* cacheStream = nullptr);

    // Occluded/No
    bool RayTest(const Fvector& start, const Fvector& dir, float range, collide::rq_target tgt,
                 collide::ray_cache* cache, IGameObject* ignore_object);

    // Game raypick (nearest) - returns object and addititional params
    bool RayPick(const Fvector& start, const Fvector& dir, float range, collide::rq_target tgt, collide::rq_result& R,
                 IGameObject* ignore_object);

    // General collision query
    bool RayQuery(collide::rq_results& dest, const collide::ray_defs& rq, collide::rq_callback* cb, LPVOID user_data,
                  collide::test_callback* tb, IGameObject* ignore_object);
    bool RayQuery(collide::rq_results& dest, ICollisionForm* target, const collide::ray_defs& rq);

    bool BoxQuery(Fvector const& box_center, Fvector const& box_z_axis, Fvector const& box_y_axis,
                  Fvector const& box_sizes, xr_vector<Fvector>* out_tris);

    int GetNearest(xr_vector<IGameObject*>& q_nearest, const Fvector& point, float range, IGameObject* ignore_object);
    int GetNearest(xr_vector<ISpatial*>& q_spatial, xr_vector<IGameObject*>& q_nearest, const Fvector& point,
                   float range, IGameObject* ignore_object);

    CDB::TRI* GetStaticTris() { return Static ? Static->get_tris() : nullptr; }
    Fvector* GetStaticVerts() { return Static ? Static->get_verts() : nullptr; }
    CDB::MODEL* GetStaticModel() { return Static.get(); }
    [[nodiscard]] std::shared_ptr<CDB::MODEL> GetStaticModelShared() const { return Static; }
    const Fbox& GetBoundingVolume() const { return m_BoundingVolume; }
    // Debugging
    void SetDebugRender(IObjectSpaceDebugRender* render) { m_debugRender = render; }
    IObjectSpaceDebugRender* GetDebugRender() const { return m_debugRender; }
#ifdef DEBUG
    void dbgRender();
#endif
};
