#include "stdafx.h"
#include "cdb/ISpatial.h"
#include "cdb/Frustum.h"
#include "xrCore/_fbox.h"
#include "core/Threading/TaskManager.hpp"

#include <shared_mutex>

extern Fvector c_spatial_offset[8];

class walker
{
public:
    u32 mask;
    CFrustum* F;
    xr_vector<ISpatial*>& out_result;

public:
    walker(xr_vector<ISpatial*>& _out_result, u32 _mask, const CFrustum* _F) : out_result(_out_result)
    {
        mask = _mask;
        F = (CFrustum*)_F;
    }
    void walk(ISpatial_NODE* N, Fvector& n_C, float n_R, u32 fmask)
    {
        // box
        float n_vR = 2 * n_R;
        Fbox BB;
        BB.set(n_C.x - n_vR, n_C.y - n_vR, n_C.z - n_vR, n_C.x + n_vR, n_C.y + n_vR, n_C.z + n_vR);
        if (fcvNone == F->testAABB(BB.data(), fmask))
            return;

        // test items
        for (auto& it : N->items)
        {
            ISpatial* S = it;
            if (0 == (S->GetSpatialData().type & mask))
                continue;

            Fvector& sC = S->GetSpatialData().sphere.P;
            float sR = S->GetSpatialData().sphere.R;
            u32 tmask = fmask;
            if (fcvNone == F->testSphere(sC, sR, tmask))
                continue;

            out_result.push_back(S);
        }

        // recurse
        float c_R = n_R / 2;
        for (u32 octant = 0; octant < 8; octant++)
        {
            if (0 == N->children[octant])
                continue;
            Fvector c_C;
            c_C.mad(n_C, c_spatial_offset[octant], c_R);
            walk(N->children[octant], c_C, c_R, fmask);
        }
    }
};

void ISpatial_DB::q_frustum(xr_vector<ISpatial*>& R, u32 _o, u32 _mask, const CFrustum& _frustum)
{
    ZoneScoped;
    std::shared_lock<std::shared_mutex> lock{cs};
    const bool record_stats = !TaskScheduler || TaskManager::GetCurrentWorkerID() == 0;
    if (record_stats)
        Stats.Query.Begin();
    R.clear();
    walker W(R, _mask, &_frustum);
    W.walk(m_root, m_center, m_bounds, _frustum.getMask());
    if (record_stats)
        Stats.Query.End();
}
