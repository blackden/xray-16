#include "stdafx.h"

#include "FHierrarhyVisual.h"
#include "SkeletonCustom.h"
#include "xrCore/Threading/ParallelFor.hpp"
#include "Include/xrRender/IRenderable.h"

#include "FLOD.h"
#include "LightTrack.h"
#include "ParticleGroup.h"
#include "FTreeVisual.h"

#include <cmath>

namespace xray::render::RENDER_NAMESPACE
{
using namespace R_dsgraph;

////////////////////////////////////////////////////////////////////////////////////////////////////
// Scene graph actual insertion and sorting ////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
float r_ssaDISCARD;
float r_ssaDONTSORT;
float r_ssaLOD_A, r_ssaLOD_B;
float r_ssaGLOD_start, r_ssaGLOD_end;
float r_ssaHZBvsTEX;

ICF float CalcSSA(float& distSQ, Fvector& C, dxRender_Visual* V)
{
    float R = V->vis.sphere.R + 0;
    distSQ = RDevice().vCameraPosition.distance_to_sqr(C) + EPS;
    return R / distSQ;
}
ICF float CalcSSA(float& distSQ, Fvector& C, float R)
{
    distSQ = RDevice().vCameraPosition.distance_to_sqr(C) + EPS;
    return R / distSQ;
}

void R_dsgraph_structure::insert_dynamic(IRenderable* root, dxRender_Visual* pVisual, Fmatrix& xform, Fvector& Center)
{
    ZoneScoped;

    [[maybe_unused]] CRender& RI = RImplementation;

    if (pVisual->vis.marker[context_id] == marker)
        return;
    pVisual->vis.marker[context_id] = marker;

#if RENDER == R_R1
    if (RI.o.vis_intersect && (pVisual->vis.accept_frame != RDevice().dwFrame))
        return;
    pVisual->vis.accept_frame = RDevice().dwFrame;
#endif

    float distSQ;
    float SSA = CalcSSA(distSQ, Center, pVisual);
    if (SSA <= r_ssaDISCARD)
        return;

    // Distortive geometry should be marked and R2 special-cases it
    // a) Allow to optimize RT order
    // b) Should be rendered to special distort buffer in another pass
    VERIFY(pVisual->shader._get());
    const Shader* vis_sh = pVisual->shader._get();
    ShaderElement* sh_d = vis_sh ? vis_sh->E[4]._get() : nullptr; // 4=L_special
    if (sh_d)
    {
        if (RImplementation.o.distortion && sh_d && sh_d->flags.bDistort && o.pmask[sh_d->flags.iPriority / 2])
        {
            mapDistort.insert_anyway(distSQ, _MatrixItemS({SSA, root, pVisual, xform, sh_d})); // sh_d -> L_special
        }
    }

    // Select shader
    ShaderElement* sh = RImplementation.rimp_select_sh_dynamic(pVisual, distSQ, o.phase);
    if (nullptr == sh)
        return;
    if (!o.pmask[sh->flags.iPriority / 2])
        return;

    // HUD rendering
    if (root && root->renderable_HUD())
    {
        if (sh->flags.bStrictB2F)
        {
            mapHUDSorted.insert_anyway(distSQ, _MatrixItemS({SSA, root, pVisual, xform, sh}));
            return;
        }
        mapHUD.insert_anyway(distSQ, _MatrixItemS({SSA, root, pVisual, xform, sh}));

#if RENDER != R_R1
        if (sh->flags.bEmissive && sh_d)
            mapHUDEmissive.insert_anyway(distSQ, _MatrixItemS({SSA, root, pVisual, xform, sh_d})); // sh_d -> L_special
#endif
        return;
    }

// Shadows registering
#if RENDER == R_R1
    RI.L_Shadows->add_element(_MatrixItem{SSA, root, pVisual, xform});
#endif
    if (root && root->renderable_Invisible())
        return;

    // strict-sorting selection
    if (sh->flags.bStrictB2F)
    {
        mapSorted.insert_anyway(distSQ, _MatrixItemS({SSA, root, pVisual, xform, sh}));
        return;
    }

#if RENDER != R_R1
    // Emissive geometry should be marked and R2 special-cases it
    // a) Allow to skeep already lit pixels
    // b) Allow to make them 100% lit and really bright
    // c) Should not cast shadows
    // d) Should be rendered to accumulation buffer in the second pass
    if (sh->flags.bEmissive)
    {
        mapEmissive.insert_anyway(distSQ, _MatrixItemS({SSA, root, pVisual, xform, sh_d})); // sh_d -> L_special
    }
    if (sh->flags.bWmark && o.pmask_wmark)
    {
        mapWmark.insert_anyway(distSQ, _MatrixItemS({SSA, root, pVisual, xform, sh}));
        return;
    }
#endif

    for (u32 iPass = 0; iPass < sh->passes.size(); ++iPass)
    {
        SPass* pass = sh->passes[iPass]._get();
        mapMatrix_T& map = mapMatrixPasses[sh->flags.iPriority / 2][iPass];
        mapMatrixItems& matrixItems = map[pass];

        // Create common node
        // NOTE: Invisible elements exist only in R1
        matrixItems.emplace_back(_MatrixItem{SSA, root, pVisual, xform});

        // Need to sort for HZB efficient use
        if (SSA > matrixItems.ssa)
        {
            matrixItems.ssa = SSA;
        }
    }

#if RENDER != R_R1
    if (val_recorder)
    {
        Fbox3 temp;
        temp.xform(pVisual->vis.box, xform);
        val_recorder->push_back(temp);
    }
#endif
}

void R_dsgraph_structure::insert_static(dxRender_Visual* pVisual)
{
    ZoneScoped;

    [[maybe_unused]] CRender& RI = RImplementation;

    if (pVisual->vis.marker[context_id] == marker)
        return;
    pVisual->vis.marker[context_id] = marker;

#if RENDER == R_R1
    if (RI.o.vis_intersect && (pVisual->vis.accept_frame != RDevice().dwFrame))
        return;
    pVisual->vis.accept_frame = RDevice().dwFrame;
#endif

    float distSQ;
    float SSA = CalcSSA(distSQ, pVisual->vis.sphere.P, pVisual);
    if (SSA <= r_ssaDISCARD)
        return;

    // Distortive geometry should be marked and R2 special-cases it
    // a) Allow to optimize RT order
    // b) Should be rendered to special distort buffer in another pass
    VERIFY(pVisual->shader._get());
    const Shader* vis_sh = pVisual->shader._get();
    ShaderElement* sh_d = vis_sh ? vis_sh->E[4]._get() : nullptr; // 4=L_special
    if (sh_d)
    {
        if (RImplementation.o.distortion && sh_d && sh_d->flags.bDistort && o.pmask[sh_d->flags.iPriority / 2])
        {
            mapDistort.insert_anyway(distSQ,
                                     _MatrixItemS({SSA, nullptr, pVisual, Fidentity, sh_d})); // sh_d -> L_special
        }
    }

    // Select shader
    ShaderElement* sh = RImplementation.rimp_select_sh_static(pVisual, distSQ, o.phase);
    if (nullptr == sh)
        return;
    if (!o.pmask[sh->flags.iPriority / 2])
        return;

    // strict-sorting selection
    if (sh->flags.bStrictB2F)
    {
        // TODO: Выяснить, почему в единственном месте параметр ssa не используется
        // Визуально различий не замечено
        mapSorted.insert_anyway(distSQ, _MatrixItemS({/*0*/ SSA, nullptr, pVisual, Fidentity, sh}));
        return;
    }

#if RENDER != R_R1
    // Emissive geometry should be marked and R2 special-cases it
    // a) Allow to skeep already lit pixels
    // b) Allow to make them 100% lit and really bright
    // c) Should not cast shadows
    // d) Should be rendered to accumulation buffer in the second pass
    if (sh->flags.bEmissive && sh_d)
    {
        mapEmissive.insert_anyway(distSQ, _MatrixItemS({SSA, nullptr, pVisual, Fidentity, sh_d})); // sh_d -> L_special
    }
    if (sh->flags.bWmark && o.pmask_wmark)
    {
        mapWmark.insert_anyway(distSQ, _MatrixItemS({SSA, nullptr, pVisual, Fidentity, sh}));
        return;
    }
#endif

    if (val_feedback && counter_S == val_feedback_breakp)
        val_feedback->rfeedback_static(pVisual);

    counter_S++;

    for (u32 iPass = 0; iPass < sh->passes.size(); ++iPass)
    {
        SPass* pass = sh->passes[iPass]._get();
        mapNormal_T& map = mapNormalPasses[sh->flags.iPriority / 2][iPass];
        mapNormalItems& normalItems = map[pass];

        normalItems.emplace_back(_NormalItem{SSA, pVisual});

        // Need to sort for HZB efficient use
        if (SSA > normalItems.ssa)
        {
            normalItems.ssa = SSA;
        }
    }

#if RENDER != R_R1
    if (val_recorder)
    {
        val_recorder->push_back(pVisual->vis.box);
    }
#endif
}

////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
void R_dsgraph_structure::add_leafs_dynamic(IRenderable* root, dxRender_Visual* pVisual, Fmatrix& xform)
{
    ZoneScoped;

    if (nullptr == pVisual)
        return;

    // Visual is 100% visible - simply add it
    switch (pVisual->Type)
    {
    case MT_PARTICLE_GROUP:
    {
        // Add all children, doesn't perform any tests
        PS::CParticleGroup* pG = (PS::CParticleGroup*)pVisual;
        for (auto& it : pG->items)
        {
            PS::CParticleGroup::SItem& I = it;
            if (I._effect)
                add_leafs_dynamic(root, I._effect, xform);
            for (auto& pit : I._children_related)
                add_leafs_dynamic(root, pit, xform);
            for (auto& pit : I._children_free)
                add_leafs_dynamic(root, pit, xform);
        }
    }
        return;
    case MT_HIERRARHY:
    {
        // Add all children, doesn't perform any tests
        FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
        for (auto& i : pV->children)
        {
            // i->vis.obj_data = pV->getVisData().obj_data; // Наследники используют шейдерные данные от родительского
            // визуала
            //  [use shader data from parent model, rather than it childrens]

            add_leafs_dynamic(root, i, xform);
        }
    }
        return;
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:
    {
        // Add all children, doesn't perform any tests
        CKinematics* pV = (CKinematics*)pVisual;
        BOOL _use_lod = FALSE;
        if (pV->m_lod)
        {
            Fsphere vis_sphere;
            pV->CopyVisSphere(vis_sphere);
            Fvector Tpos;
            float D;
            xform.transform_tiny(Tpos, vis_sphere.P);
            float ssa = CalcSSA(D, Tpos, vis_sphere.R / 2.f); // assume dynamics never consume full sphere
            if (ssa < r_ssaLOD_A)
                _use_lod = TRUE;
        }
        if (_use_lod)
        {
            add_leafs_dynamic(root, pV->m_lod, xform);
        }
        else
        {
            pV->CalculateBones(TRUE);
            if (o.phase == CRender::PHASE_NORMAL)
            {
                pV->CalculateWallmarks(root ? root->renderable_HUD() : false); //. bug?
            }
            for (auto& i : pV->children)
            {
                // i->vis.obj_data = pV->getVisData().obj_data; // Наследники используют шейдерные данные от
                // родительского визуала
                //  [use shader data from parent model, rather than it childrens]
                add_leafs_dynamic(root, i, xform);
            }
        }
    }
        return;
    default:
    {
        // General type of visual
        // Calculate distance to it's center
        Fvector Tpos;
        xform.transform_tiny(Tpos, pVisual->vis.sphere.P);
        insert_dynamic(root, pVisual, xform, Tpos);
    }
        return;
    }
}

void R_dsgraph_structure::add_leafs_static(dxRender_Visual* pVisual)
{
    ZoneScoped;

    if (o.use_hom)
    {
        if (auto* kin = PCKinematics(pVisual))
        {
            vis_data& vis = pVisual->vis;
            vis_data v_copy{};
            kin->CopyVisBounds(v_copy.box, v_copy.sphere);
            v_copy.hom_frame = vis.hom_frame;
            v_copy.hom_tested = vis.hom_tested;
            const BOOL bVisible = RImplementation.HOM.visible(v_copy);
            vis.hom_frame = v_copy.hom_frame;
            vis.hom_tested = v_copy.hom_tested;
            if (!bVisible)
                return;
        }
        else if (!RImplementation.HOM.visible(pVisual->vis))
        {
            return;
        }
    }

    // Visual is 100% visible - simply add it
    switch (pVisual->Type)
    {
    case MT_PARTICLE_GROUP:
    {
        // Xottab_DUTY: for dynamic objects we need matrixб
        // which is nullptr, when we use add_leafs_Static
        Log("Dynamic particles added via static procedure. Please, contact Xottab_DUTY and tell him about the issue.");
        NODEFAULT;

        // Add all children, doesn't perform any tests
        /*PS::CParticleGroup* pG = (PS::CParticleGroup*)pVisual;
        for (auto& it : pG->items)
        {
            PS::CParticleGroup::SItem& I = it;
            if (I._effect)
                add_leafs_Dynamic(I._effect);
            for (auto& pit : I._children_related)
                add_leafs_Dynamic(pit);
            for (auto& pit : I._children_free)
                add_leafs_Dynamic(pit);
        }*/
    }
        return;
    case MT_HIERRARHY:
    {
        // Add all children, doesn't perform any tests
        FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
        for (auto& i : pV->children)
        {
            // i->vis.obj_data = pV->getVisData().obj_data; // Наследники используют шейдерные данные от родительского
            // визуала
            //  [use shader data from parent model, rather than it childrens]
            add_leafs_static(i);
        }
    }
        return;
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:
    {
        // Add all children, doesn't perform any tests
        CKinematics* pV = (CKinematics*)pVisual;
        pV->CalculateBones(TRUE);
        for (auto& i : pV->children)
        {
            // i->vis.obj_data = pV->getVisData().obj_data; // Наследники используют шейдерные данные от родительского
            // визуала
            //  [use shader data from parent model, rather than it childrens]
            add_leafs_static(i);
        }
    }
        return;
    case MT_LOD:
    {
        FLOD* pV = (FLOD*)pVisual;
        float D;
        float ssa = CalcSSA(D, pV->vis.sphere.P, pV);
        ssa *= pV->lod_factor;
        if (ssa < r_ssaLOD_A)
        {
            if (ssa < r_ssaDISCARD)
                return;
            mapLOD.insert_anyway(D, _LodItem({ssa, pVisual}));
        }
#if RENDER != R_R1
        if (ssa > r_ssaLOD_B || o.phase == CRender::PHASE_SMAP)
#else
        if (ssa > r_ssaLOD_B)
#endif
        {
            // Add all children, doesn't perform any tests
            for (auto& i : pV->children)
            {
                // i->vis.obj_data = pV->getVisData().obj_data; // Наследники используют шейдерные данные от
                // родительского визуала
                //  [use shader data from parent model, rather than it childrens]
                add_leafs_static(i);
            }
        }
    }
        return;
    case MT_TREE_PM:
    case MT_TREE_ST:
    {
        // General type of visual
        insert_static(pVisual);
    }
        return;
    default:
    {
        // General type of visual
        insert_static(pVisual);
    }
        return;
    }
}

////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////

/* Xottab_DUTY: this function is only called from add_Static,
 * but we need a matrix, which is nullptr at this point
BOOL R_dsgraph_structure::add_Dynamic(dxRender_Visual* pVisual, u32 planes) // normal processing
{
    // Check frustum visibility and calculate distance to visual's center
    Fvector Tpos; // transformed position
    EFC_Visible VIS;

    val_pTransform->transform_tiny(Tpos, pVisual->vis.sphere.P);
    VIS = View->testSphere(Tpos, pVisual->vis.sphere.R, planes);
    if (fcvNone == VIS)
        return FALSE;

    // If we get here visual is visible or partially visible
    switch (pVisual->Type)
    {
    case MT_PARTICLE_GROUP:
    {
        // Add all children, doesn't perform any tests
        PS::CParticleGroup* pG = (PS::CParticleGroup*)pVisual;
        for (auto& it : pG->items)
        {
            PS::CParticleGroup::SItem& I = it;
            if (fcvPartial == VIS)
            {
                if (I._effect)
                    add_Dynamic(I._effect, planes);
                for (auto& pit : I._children_related)
                    add_Dynamic(pit, planes);
                for (auto& pit : I._children_free)
                    add_Dynamic(pit, planes);
            }
            else
            {
                if (I._effect)
                    add_leafs_Dynamic(I._effect);
                for (auto& pit : I._children_related)
                    add_leafs_Dynamic(pit);
                for (auto& pit : I._children_free)
                    add_leafs_Dynamic(pit);
            }
        }
    }
    break;
    case MT_HIERRARHY:
    {
        // Add all children
        FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
        if (fcvPartial == VIS)
        {
            for (auto& i : pV->children)
                add_Dynamic(i, planes);
        }
        else
        {
            for (auto& i : pV->children)
                add_leafs_Dynamic(i);
        }
    }
    break;
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:
    {
        // Add all children, doesn't perform any tests
        CKinematics* pV = (CKinematics*)pVisual;
        BOOL _use_lod = FALSE;
        if (pV->m_lod)
        {
            Fvector Tpos2;
            float D;
            val_pTransform->transform_tiny(Tpos2, pV->vis.sphere.P);
            float ssa = CalcSSA(D, Tpos2, pV->vis.sphere.R / 2.f); // assume dynamics never consume full sphere
            if (ssa < r_ssaLOD_A)
                _use_lod = TRUE;
        }
        if (_use_lod)
        {
            add_leafs_Dynamic(pV->m_lod);
        }
        else
        {
            pV->CalculateBones(TRUE);
            pV->CalculateWallmarks(val_pObject ? val_pObject->renderable_HUD() : false); //. bug?
            for (auto& i : pV->children)
                add_leafs_Dynamic(i);
        }
    }
    break;
    default:
    {
        // General type of visual
        r_dsgraph_insert_dynamic(pVisual, Tpos);
    }
    break;
    }
    return TRUE;
}*/

void R_dsgraph_structure::add_static(dxRender_Visual* pVisual, const CFrustum& view, u32 planes)
{
    ZoneScoped;

    vis_data& vis = pVisual->vis;
    Fbox vis_box;
    Fsphere vis_sphere;
    if (auto* kin = PCKinematics(pVisual))
        kin->CopyVisBounds(vis_box, vis_sphere);
    else
    {
        vis_box = vis.box;
        vis_sphere = vis.sphere;
    }

    // Check frustum visibility and calculate distance to visual's center
    const EFC_Visible VIS = view.testSAABB(vis_sphere.P, vis_sphere.R, vis_box.data(), planes);
    if (fcvNone == VIS)
        return;

    if (o.use_hom)
    {
        vis_data v_copy{};
        v_copy.box = vis_box;
        v_copy.sphere = vis_sphere;
        v_copy.hom_frame = vis.hom_frame;
        v_copy.hom_tested = vis.hom_tested;
        const BOOL bVisible = RImplementation.HOM.visible(v_copy);
        vis.hom_frame = v_copy.hom_frame;
        vis.hom_tested = v_copy.hom_tested;
        if (!bVisible)
            return;
    }

    // If we get here visual is visible or partially visible
    switch (pVisual->Type)
    {
    case MT_PARTICLE_GROUP:
    {
        // Xottab_DUTY: for dynamic objects we need matrix,
        // which is nullptr, when we use add_Static
        Log("Dynamic particles added via static procedure. Please, contact Xottab_DUTY and tell him about the issue.");
        NODEFAULT;

        // Add all children, doesn't perform any tests
        /*PS::CParticleGroup* pG = (PS::CParticleGroup*)pVisual;
        for (auto& it : pG->items)
        {
            PS::CParticleGroup::SItem& I = it;
            if (fcvPartial == VIS)
            {
                if (I._effect)
                    add_Dynamic(I._effect, planes);
                for (auto& pit : I._children_related)
                    add_Dynamic(pit, planes);
                for (auto& pit : I._children_free)
                    add_Dynamic(pit, planes);
            }
            else
            {
                if (I._effect)
                    add_leafs_Dynamic(I._effect);
                for (auto& pit : I._children_related)
                    add_leafs_Dynamic(pit);
                for (auto& pit : I._children_free)
                    add_leafs_Dynamic(pit);
            }
        }*/
    }
    break;
    case MT_HIERRARHY:
    {
        // Add all children
        FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
        if (fcvPartial == VIS)
        {
            for (auto& i : pV->children)
                add_static(i, view, planes);
        }
        else
        {
            for (auto& i : pV->children)
                add_leafs_static(i);
        }
    }
    break;
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:
    {
        // Add all children, doesn't perform any tests
        CKinematics* pV = (CKinematics*)pVisual;
        pV->CalculateBones(TRUE);
        if (fcvPartial == VIS)
        {
            for (auto& i : pV->children)
                add_static(i, view, planes);
        }
        else
        {
            for (auto& i : pV->children)
                add_leafs_static(i);
        }
    }
    break;
    case MT_LOD:
    {
        FLOD* pV = (FLOD*)pVisual;
        float D;
        float ssa = CalcSSA(D, pV->vis.sphere.P, pV);
        ssa *= pV->lod_factor;
        if (ssa < r_ssaLOD_A)
        {
            if (ssa < r_ssaDISCARD)
                return;
            mapLOD.insert_anyway(D, _LodItem({ssa, pVisual}));
        }
#if RENDER != R_R1
        if (ssa > r_ssaLOD_B || o.phase == CRender::PHASE_SMAP)
#else
        if (ssa > r_ssaLOD_B)
#endif
        {
            // Add all children, perform tests
            for (auto& i : pV->children)
                add_leafs_static(i);
        }
    }
    break;
    case MT_TREE_ST:
    case MT_TREE_PM:
    {
        // General type of visual
        insert_static(pVisual);
    }
        return;
    default:
    {
        // General type of visual
        insert_static(pVisual);
    }
    break;
    }
}

void R_dsgraph_structure::load(const xr_vector<CSector::level_sector_data_t>& sectors_data,
                               const xr_vector<CPortal::level_portal_data_t>& portals_data)
{
    ZoneScoped;

    const auto portals_count = portals_data.size();
    const auto sectors_count = sectors_data.size();

    Sectors.resize(sectors_count);
    Portals.resize(portals_count);

    for (u32 idx = 0; idx < portals_count; ++idx)
    {
        auto* portal = xr_new<CPortal>();
        Portals[idx] = portal;
    }

    for (u32 idx = 0; idx < sectors_count; ++idx)
    {
        auto* sector = xr_new<CSector>();

        sector->unique_id = static_cast<IRender_Sector::sector_id_t>(idx);
        sector->setup(sectors_data[idx], Portals);
        Sectors[idx] = sector;
    }

    for (u32 idx = 0; idx < portals_count; ++idx)
    {
        auto* portal = static_cast<CPortal*>(Portals[idx]);

        portal->setup(portals_data[idx], Sectors);
    }
}

void R_dsgraph_structure::unload()
{
    for (auto* sector : Sectors)
        xr_delete(sector);
    Sectors.clear();

    for (auto* portal : Portals)
        xr_delete(portal);
    Portals.clear();
}

// sub-space rendering - main procedure
void R_dsgraph_structure::build_subspace()
{
    ZoneScoped;

    marker++; // !!! critical here

    if (o.precise_portals && RImplementation.rmPortals)
    {
        // Check if camera is too near to some portal - if so force DualRender
        Fvector box_radius;
        box_radius.set(o.query_box_side, o.query_box_side, o.query_box_side);
        Sectors_xrc.box_query(CDB::OPT_FULL_TEST, RImplementation.rmPortals, o.view_pos, box_radius);
        for (size_t K = 0; K < Sectors_xrc.r_count(); K++)
        {
            CPortal* pPortal = Portals[RImplementation.rmPortals->get_tris()[Sectors_xrc.r_begin()[K].id].dummy];
            pPortal->bDualRender = TRUE;
        }
    }

    if (!o.traverse_all_sectors && (o.sector_id == IRender_Sector::INVALID_SECTOR_ID || o.sector_id >= Sectors.size() ||
                                    Sectors[o.sector_id] == nullptr))
    {
        if (o.is_main_pass && g_engine_host && RHost().IsLevelLoaded())
            RHost().HUD()->Render_Last(context_id);
        return;
    }

    // Traverse sector/portal structure
    if (o.traverse_all_sectors)
    {
        PortalTraverser.i_marker++;
        PortalTraverser.r_sectors.clear();
        _scissor unit_scissor{};
        unit_scissor.min.set(0.f, 0.f);
        unit_scissor.max.set(1.f, 1.f);
        unit_scissor.depth = 0.f;
        for (CSector* sector : Sectors)
        {
            if (!sector || !sector->root())
                continue;
            sector->r_marker = PortalTraverser.i_marker;
            sector->r_frustums.assign(1, o.view_frustum);
            sector->r_scissors.assign(1, unit_scissor);
            PortalTraverser.r_sectors.push_back(sector);
        }
    }
    else
    {
        PortalTraverser.traverse(Sectors[o.sector_id], o.view_frustum, o.view_pos, o.xform, o.portal_traverse_flags);
    }

    // Determine visibility for static geometry hierarchy
#if 0
    static xr_vector<Task*> static_geo_tasks;
    static_geo_tasks.resize(PortalTraverser.r_sectors.size());
#endif

    if (RDevice().device_flags.test(rsDrawStatic))
    {
        for (u32 s_it = 0; s_it < PortalTraverser.r_sectors.size(); s_it++)
        {
            CSector* sector = PortalTraverser.r_sectors[s_it];
            dxRender_Visual* root = sector->root();
            // VERIFY(root->getType() == MT_HIERRARHY);

            [[maybe_unused]] const auto& children = static_cast<FHierrarhyVisual*>(root)->children;

            for (u32 v_it = 0; v_it < sector->r_frustums.size(); v_it++)
            {
#if 0
                const auto traverse_children = [&, this](const TaskRange<size_t>& range)
                {
                    for (size_t id = range.cbegin(); id != range.cend(); ++id)
                    {
                        const auto& view = sector->r_frustums[v_it];
                        add_static(children[id], view, view.getMask());
                    }
                };

                if (o.mt_calculate) // NOTE: this code doesn't work until visuals maps are separated by worker ID.
                {
                    static_geo_tasks[s_it] = &xr_parallel_for(TaskRange<size_t>(0, children.size()), false, traverse_children);
                }
                else
                {
                    traverse_children(TaskRange<size_t>(0, children.size()));
                }
#else
                const auto& view = sector->r_frustums[v_it];
                add_static(root, view, view.getMask());
#endif
            }
        }
    }

    const bool collect_dynamic_any = (o.spatial_types != 0) && RDevice().device_flags.test(rsDrawDynamic);

    if (collect_dynamic_any)
    {
        // Traverse object database
        RHost().SpatialSpace().q_frustum(lstRenderables, o.spatial_traverse_flags, o.spatial_types, o.view_frustum);

        if (o.spatial_traverse_flags & ISpatial_DB::O_ORDERED) // this should be inside of query functions
        {
            // Exact sorting order (front-to-back)
            std::sort(lstRenderables.begin(), lstRenderables.end(),
                      [&](ISpatial* s1, ISpatial* s2)
                      {
                          const float d1 = s1->GetSpatialData().sphere.P.distance_to_sqr(o.view_pos);
                          const float d2 = s2->GetSpatialData().sphere.P.distance_to_sqr(o.view_pos);
                          if (std::isnan(d1))
                              return false;
                          if (std::isnan(d2))
                              return true;
                          return d1 < d2;
                      });
        }

        u32 uID_LTRACK = 0xffffffff;
        if (o.is_main_pass) // temporary
        {
            if (o.phase == CRender::PHASE_NORMAL)
            {
                RImplementation.uLastLTRACK++;
                if (!lstRenderables.empty())
                    uID_LTRACK = RImplementation.uLastLTRACK % lstRenderables.size();

                // update light-vis for current entity / actor
                IRenderable* O = RHost().ViewEntityRenderable();
                if (O)
                {
                    CROS_impl* R = (CROS_impl*)O->renderable_ROS();
                    if (R)
                        R->update(O);
                }
            }
        }

        const bool collect_lights = o.spatial_types & STYPE_LIGHTSOURCE;

        // Determine visibility for dynamic part of scene
        for (u32 o_it = 0; o_it < lstRenderables.size(); o_it++)
        {
            ISpatial* spatial = lstRenderables[o_it];
            const auto& data = spatial->GetSpatialData();
            const u32 type = data.type;
            IRender_Sector::sector_id_t sector_id = data.sector_id;
            // Re-detect the sector only when it was invalidated by a move (spatial_move). Static objects keep
            // their cached sector and skip the 2 ray_query casts entirely - this is the bulk of per-frame rays.
            if (o.is_main_pass && (type & STYPEFLAG_INVALIDSECTOR))
            {
                const auto& entity_pos = spatial->spatial_sector_point();
                const auto detected_sector = detect_sector(entity_pos);
                if (o.mt_calculate)
                {
                    // Defer SpatialData write-back until all parallel PHASE_SMAP workers finish (#145).
                    lstSectorUpdates.emplace_back(spatial, detected_sector);
                    if (detected_sector != IRender_Sector::INVALID_SECTOR_ID)
                        sector_id = detected_sector;
                }
                else
                {
                    spatial->spatial_updatesector(detected_sector);
                    sector_id = spatial->GetSpatialData().sector_id;
                }
            }
            if (sector_id == IRender_Sector::INVALID_SECTOR_ID)
                continue; // disassociated from S/P structure
            auto* sector = Sectors[sector_id];

            if (collect_lights && (type & STYPE_LIGHTSOURCE))
            {
                // lightsource
                light* L = (light*)spatial->dcast_Light();
                VERIFY(L);
                float lod = L->get_LOD();
                if (lod > EPS_L)
                {
                    // TODO: check for HOM flag
                    vis_data& vis = L->get_homdata();
                    if (RImplementation.HOM.visible(vis))
                        RImplementation.Lights.add_light(L, sector_id);
                }
                continue;
            }

            if (PortalTraverser.i_marker != sector->r_marker)
                continue; // inactive (untouched) sector
            for (u32 v_it = 0; v_it < sector->r_frustums.size(); v_it++)
            {
                const CFrustum& view = sector->r_frustums[v_it];
                if (!view.testSphere_dirty(spatial->GetSpatialData().sphere.P, spatial->GetSpatialData().sphere.R))
                    continue;

                if (o.is_main_pass)
                {
                    if (type & STYPE_RENDERABLE)
                    {
                        // renderable
                        IRenderable* renderable = spatial->dcast_Renderable();
                        VERIFY(renderable);

                        // Occlusion: copy only HOM-relevant fields so marker[0..3] written by
                        // concurrent PHASE_SMAP workers are never clobbered (#145), and snapshot
                        // CKinematics bounds under m_vis_bounds_mutex against CalculateBones().
                        auto* visual = static_cast<dxRender_Visual*>(renderable->GetRenderData().visual);
                        vis_data& v_orig = visual->vis;
                        vis_data v_copy{};
                        Fbox orig_box;
                        if (auto* kin = PCKinematics(visual))
                            kin->CopyVisBounds(orig_box, v_copy.sphere);
                        else
                        {
                            orig_box = v_orig.box;
                            v_copy.sphere = v_orig.sphere;
                        }
                        v_copy.box.xform(orig_box, renderable->GetRenderData().xform);
                        v_copy.hom_frame = v_orig.hom_frame;
                        v_copy.hom_tested = v_orig.hom_tested;
                        BOOL bVisible = RImplementation.HOM.visible(v_copy);
                        v_orig.hom_frame = v_copy.hom_frame;
                        v_orig.hom_tested = v_copy.hom_tested;
                        if (!bVisible)
                            break; // exit loop on frustums

                        // update light-vis for selected entity
                        if (o_it == uID_LTRACK && renderable->renderable_ROS())
                        {
                            // track lighting environment
                            CROS_impl* T = (CROS_impl*)renderable->renderable_ROS();
                            T->update(renderable);
                        }

                        // Rendering
                        renderable->renderable_Render(context_id, renderable);
                    }
                    break; // exit loop on frustums
                }
                else
                {
                    // renderable
                    IRenderable* renderable = spatial->dcast_Renderable();
                    if (nullptr == renderable)
                        continue; // unknown, but renderable object (r1_glow???)
                    if (o.phase == CRender::PHASE_SMAP && !renderable->renderable_ShadowGenerate())
                        continue;

                    renderable->renderable_Render(context_id, nullptr);
                }
            }
        }

        if (RHost().IsLevelLoaded())
        {
#if RENDER != R_R1
            // Actor Shadow (Sun + Light)
            if (o.phase == CRender::PHASE_SMAP && ps_r__common_flags.test(RFLAG_ACTOR_SHADOW))
            {
                do
                {
                    ISpatial* viewEntity = RHost().ViewEntitySpatial();
                    if (viewEntity == nullptr)
                        break;
                    // Sector is updated once on the main thread in CRender::Calculate() (#145).
                    const auto sector_id = viewEntity->GetSpatialData().sector_id;
                    if (sector_id == IRender_Sector::INVALID_SECTOR_ID)
                        break; // disassociated from S/P structure
                    CSector* sector = Sectors[sector_id];
                    if (PortalTraverser.i_marker != sector->r_marker)
                        break; // inactive (untouched) sector
                    for (const CFrustum& view : sector->r_frustums)
                    {
                        if (!view.testSphere_dirty(viewEntity->GetSpatialData().sphere.P,
                                                   viewEntity->GetSpatialData().sphere.R))
                            continue;

                        // renderable
                        RHost().HUD()->Render_First(context_id);
                    }
                } while (0);
            }
#endif

            if (o.is_main_pass)
                RHost().HUD()->Render_Last(context_id);
        }
    }

#if 0
    // wait for static geo collecting to be done.
    for (auto* task : static_geo_tasks)
    {
        if (task)
            TaskScheduler->Wait(*task);
    }
#endif
}

void R_dsgraph_structure::flush_sector_updates()
{
    for (const auto& [spatial, sector_id] : lstSectorUpdates)
    {
        spatial->spatial_updatesector(sector_id);
        if (IRender_Light* rl = spatial->dcast_Light())
        {
            const auto updated_sector = spatial->GetSpatialData().sector_id;
            auto* l = static_cast<light*>(rl);
            for (light* omni : l->omnipart)
            {
                if (omni)
                    omni->spatial.sector_id = updated_sector;
            }
        }
    }
    lstSectorUpdates.clear();
}

bool VerifyDeferredLightSectorAndSubspaceBounds()
{
    struct LocalDeviceBacking
    {
        u32 dwWidth{1280u};
        u32 dwHeight{720u};
        u32 dwFrame{1u};
        u32 dwTimeGlobal{};
        u32 dwTimeContinual{};
        float fTimeDelta{};
        float fTimeGlobal{};
        bool b_is_Ready{true};
        Fvector vCameraPosition{};
        Fvector vCameraDirection{};
        Fvector vCameraTop{};
        Fvector vCameraRight{};
        Fvector vCameraPositionSaved{};
        Fvector vCameraDirectionSaved{};
        Fmatrix mView{};
        Fmatrix mInvView{};
        Fmatrix mProject{};
        Fmatrix mFullTransform{};
        Fmatrix mInvFullTransform{};
        float fFOV{67.5f};
        float fASPECT{16.0f / 9.0f};
        Flags32 device_flags{};
        DeviceMode device_mode{};
        int texture_lod{};
        float vis_distance{1.0f};
        Flags32 hud_flags{};
        bool is_rendering{};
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
    };

    struct ScopedDeviceState
    {
        std::unique_ptr<LocalDeviceBacking> local_backing;
        RenderDeviceState* prev_state{g_device_state};
        ScopedDeviceState()
        {
            if (!g_device_state)
            {
                local_backing = std::make_unique<LocalDeviceBacking>();
                g_device_state = &local_backing->state;
            }
        }
        ~ScopedDeviceState() { g_device_state = prev_state; }
    } dev_guard;

    ISpatial_DB space("test_light_sector");
    light pt_light(space);
    pt_light.set_type(IRender_Light::POINT);
    pt_light.set_shadow(true);
    pt_light.spatial.sector_id = IRender_Sector::INVALID_SECTOR_ID;
    pt_light.spatial.type |= STYPEFLAG_INVALIDSECTOR;

    light_Package pkg{};
    pt_light.Export(pkg, 3);
    if (pkg.v_shadowed.size() != 6)
        return false;
    for (light* omni : pkg.v_shadowed)
    {
        if (!omni || omni->spatial.sector_id != 3)
            return false;
    }

    R_dsgraph_structure dsgraph;
    dsgraph.lstSectorUpdates.emplace_back(&pt_light, 4);
    dsgraph.flush_sector_updates();
    if (!dsgraph.lstSectorUpdates.empty() || pt_light.spatial.sector_id != 4)
        return false;
    for (light* omni : pt_light.omnipart)
    {
        if (!omni || omni->spatial.sector_id != 4)
            return false;
    }

    dsgraph.o.is_main_pass = false;
    dsgraph.o.traverse_all_sectors = false;
    dsgraph.o.precise_portals = false;
    dsgraph.o.sector_id = IRender_Sector::INVALID_SECTOR_ID;
    const u32 m0 = dsgraph.marker;
    dsgraph.build_subspace();
    if (dsgraph.marker != m0 + 1)
        return false;

    dsgraph.o.sector_id = 42;
    dsgraph.build_subspace();
    if (dsgraph.marker != m0 + 2)
        return false;

    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
