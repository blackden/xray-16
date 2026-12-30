#include "NullVisuals.hpp"

#include "render/RenderEngineHost.hpp"

#include "cdb/Intersect.hpp"
#include "core/Animation/Motion.hpp"
#include "materials/GameMtlLib.h"
#include "vfs/vfs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>

namespace xray::render
{
namespace
{
void MakeShortBaseName(pcstr name, string_path& out_short)
{
    xr_strcpy(out_short, sizeof(out_short), name ? name : "");
    if (pstr ext = strext(out_short))
        *ext = 0;
}

void QR2Quat(const CKeyQR& k, Fquaternion& q)
{
    q.x = float(k.x) * KEY_QuantI;
    q.y = float(k.y) * KEY_QuantI;
    q.z = float(k.z) * KEY_QuantI;
    q.w = float(k.w) * KEY_QuantI;
}

void QT8_2T(const CKeyQT8& k, const CMotion& m, Fvector& t)
{
    t.x = float(k.x1) * m._sizeT.x + m._initT.x;
    t.y = float(k.y1) * m._sizeT.y + m._initT.y;
    t.z = float(k.z1) * m._sizeT.z + m._initT.z;
}

void QT16_2T(const CKeyQT16& k, const CMotion& m, Fvector& t)
{
    t.x = float(k.x1) * m._sizeT.x + m._initT.x;
    t.y = float(k.y1) * m._sizeT.y + m._initT.y;
    t.z = float(k.z1) * m._sizeT.z + m._initT.z;
}

void DequantizeKey(CKey& dst, const CBlend& b, const CMotion& m)
{
    const u32 count = m.get_count();
    if (count == 0)
    {
        dst.Q.identity();
        dst.T.set(0.f, 0.f, 0.f);
        return;
    }

    const float time = std::max(0.f, b.timeCurrent) * float(SAMPLE_FPS);
    const u32 frame = static_cast<u32>(iFloor(time));
    const float delta = clampr(time - float(frame), 0.f, 1.f);

    if (m.test_flag(flRKeyAbsent) || m._keysR.size() <= 1)
    {
        if (m._keysR.size() > 0)
            QR2Quat(m._keysR[0], dst.Q);
        else
            dst.Q.identity();
    }
    else
    {
        Fquaternion q1, q2;
        QR2Quat(m._keysR[frame % count], q1);
        QR2Quat(m._keysR[(frame + 1) % count], q2);
        dst.Q.slerp(q1, q2, delta);
    }

    if (m.test_flag(flTKeyPresent))
    {
        Fvector t1{}, t2{};
        if (m.test_flag(flTKey16IsBit))
        {
            if (m._keysT16.size() >= count)
            {
                QT16_2T(m._keysT16[frame % count], m, t1);
                QT16_2T(m._keysT16[(frame + 1) % count], m, t2);
            }
        }
        else if (m._keysT8.size() >= count)
        {
            QT8_2T(m._keysT8[frame % count], m, t1);
            QT8_2T(m._keysT8[(frame + 1) % count], m, t2);
        }
        dst.T.lerp(t1, t2, delta);
    }
    else
    {
        dst.T.set(m._initT);
    }
}
} // namespace

// --- NullParticleCustom ------------------------------------------------------------------------

NullParticleCustom::NullParticleCustom(pcstr name) : m_name(name ? name : "")
{
    m_vis.clear();
    m_vis.box.set(-1.f, -1.f, -1.f, 1.f, 1.f, 1.f);
    m_vis.sphere.set(Fvector{0.f, 0.f, 0.f}, 1.f);
}

void NullParticleCustom::UpdateParent(const Fmatrix& m, const Fvector&, BOOL bXFORM)
{
    if (bXFORM)
        m_xform.set(m);
}

void NullParticleCustom::OnFrame(u32) {}

void NullParticleCustom::Stop(BOOL)
{
    m_playing = FALSE;
}

// --- NullVisual --------------------------------------------------------------------------------

NullVisual::~NullVisual()
{
    if (!m_dont_delete)
    {
        for (NullVisual* child : m_children)
            xr_delete(child);
    }
    m_children.clear();
}

void NullVisual::Release()
{
    if (!m_dont_delete)
    {
        for (NullVisual* child : m_children)
        {
            if (child)
                child->Release();
        }
    }
}

void NullVisual::Load(pcstr name, IReader* data, u32, NullModelPool& pool)
{
    m_dbg_name = name ? name : "";
    m_vis.clear();

    if (!data)
    {
        m_vis.box.set(-0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f);
        m_vis.sphere.set(Fvector{0.f, 0.f, 0.f}, 1.f);
        return;
    }

    if (data->find_chunk(OGF_HEADER))
    {
        ogf_header hdr{};
        data->r_chunk_safe(OGF_HEADER, &hdr, sizeof(hdr));
        m_type = hdr.type;
        m_vis.box.set(hdr.bb.min, hdr.bb.max);
        m_vis.sphere.set(hdr.bs.c, hdr.bs.r);
    }
    else
    {
        m_vis.box.set(-0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f);
        m_vis.sphere.set(Fvector{0.f, 0.f, 0.f}, 1.f);
    }

    if (m_type == MT_HIERRARHY || m_type == MT_SKELETON_RIGID || m_type == MT_SKELETON_ANIM)
    {
        if (data->find_chunk(OGF_CHILDREN_L))
        {
            const u32 cnt = data->r_u32();
            m_children.resize(cnt, nullptr);
            m_dont_delete = true;
        }
        else if (IReader* obj = data->open_chunk(OGF_CHILDREN))
        {
            string_path short_name;
            MakeShortBaseName(name, short_name);

            int idx = 0;
            while (IReader* child_reader = obj->open_chunk(static_cast<u32>(idx)))
            {
                string_path child_name, num;
                strconcat(sizeof(child_name), child_name, short_name, ":", xr_itoa(idx + 1, num, 10));
                if (IRenderVisual* child_vis = pool.CreateChild(child_name, child_reader))
                    m_children.push_back(static_cast<NullVisual*>(child_vis));
                child_reader->close();
                ++idx;
            }
            obj->close();
            m_dont_delete = false;
        }
    }
}

void NullVisual::CopyFrom(const NullVisual& src, NullModelPool& pool)
{
    m_vis = src.m_vis;
    m_type = src.m_type;
    m_dbg_name = src.m_dbg_name;

    if (!m_dont_delete)
    {
        for (NullVisual* child : m_children)
            xr_delete(child);
    }
    m_children.clear();

    if (src.m_dont_delete)
    {
        m_children = src.m_children;
        m_dont_delete = true;
        return;
    }

    m_children.reserve(src.m_children.size());
    for (NullVisual* child : src.m_children)
    {
        if (child)
            m_children.push_back(static_cast<NullVisual*>(pool.Duplicate(child)));
        else
            m_children.push_back(nullptr);
    }
    m_dont_delete = false;
}

// --- NullSharedSkeleton ------------------------------------------------------------------------

NullSharedSkeleton::~NullSharedSkeleton()
{
    xr_delete(user_data);
    if (bones)
    {
        for (CBoneData* b : *bones)
            xr_delete(b);
        xr_delete(bones);
    }
    xr_delete(bone_map_n);
    xr_delete(bone_map_p);
}

// --- NullKinematics ----------------------------------------------------------------------------

NullKinematics::~NullKinematics()
{
    xr_delete(m_lod);
    m_bone_instances.clear();
}

u32 NullKinematics::CurrentTimeMs() const noexcept
{
    if (m_host_ptr && *m_host_ptr)
        return (*m_host_ptr)->State().dwTimeGlobal;
    return 0;
}

void NullKinematics::InitBoneInstances()
{
    const size_t count = (m_shared && m_shared->bones) ? m_shared->bones->size() : 0;
    m_bone_instances.resize(count);
    for (CBoneInstance& bi : m_bone_instances)
        bi.construct();
}

void NullKinematics::Load(pcstr name, IReader* data, u32 dw_flags, NullModelPool& pool)
{
    NullVisual::Load(name, data, dw_flags, pool);

    m_shared = std::make_shared<NullSharedSkeleton>();
    m_shared->bones = xr_new<vecBones>();
    m_shared->bone_map_n = xr_new<accel>();
    m_shared->bone_map_p = xr_new<accel>();

    if (data)
    {
        if (IReader* ld = data->open_chunk(OGF_S_LODS))
        {
            string_path lod_name{};
            ld->r_string(lod_name, sizeof(lod_name));
            if (lod_name[0])
            {
                string_path fn{};
                string_path with_ext{};
                if (strext(lod_name))
                    xr_strcpy(with_ext, sizeof(with_ext), lod_name);
                else
                    strconcat(sizeof(with_ext), with_ext, lod_name, ".ogf");
                if (xr_FS && (FS.exist(fn, "$level$", with_ext) || FS.exist(fn, "$game_meshes$", with_ext)))
                    m_lod = static_cast<NullVisual*>(pool.CreateChild(lod_name, nullptr));
            }
            ld->close();
        }

        if (IReader* ud = data->open_chunk(OGF_S_USERDATA))
        {
            pcstr cfg_path = "";
            if (xr_FS)
            {
                if (const auto* path = FS.get_path("$game_config$"))
                    cfg_path = path->m_Path;
            }
            m_shared->user_data = xr_new<CInifile>(ud, cfg_path);
            ud->close();
        }
    }

    xr_vector<shared_str> parents;
    m_shared->initial_visimask.zero();

    if (data && data->find_chunk(OGF_S_BONE_NAMES))
    {
        const u32 count = data->r_u32();
        const u32 capped = std::min<u32>(count, 64u);
        for (u32 i = 0; i < capped; ++i)
        {
            string256 buf{};
            const u16 id = static_cast<u16>(m_shared->bones->size());
            data->r_stringZ(buf, sizeof(buf));
            xr_strlwr(buf);

            auto* bone = xr_new<CBoneData>(id);
            bone->name = shared_str(buf);
            bone->child_faces.resize(m_children.size());
            bone->game_mtl_idx = 0;
            bone->mass = 1.f;
            bone->bind_transform.identity();
            bone->m2b_transform.identity();
            bone->center_of_mass.set(0.f, 0.f, 0.f);
            bone->shape.Reset();
            m_shared->bones->push_back(bone);
            m_shared->bone_map_n->push_back(std::make_pair(bone->name, id));
            m_shared->bone_map_p->push_back(std::make_pair(bone->name, id));

            data->r_stringZ(buf, sizeof(buf));
            xr_strlwr(buf);
            parents.push_back(buf);

            data->r(&bone->obb, sizeof(Fobb));
            m_shared->initial_visimask.set(u64(1) << id, TRUE);
        }
    }
    else
    {
        auto* root = xr_new<CBoneData>(0);
        root->name = "root";
        root->game_mtl_idx = 0;
        root->mass = 1.f;
        root->bind_transform.identity();
        root->m2b_transform.identity();
        root->center_of_mass.set(0.f, 0.f, 0.f);
        root->obb.invalidate();
        root->obb.m_halfsize.set(0.5f, 0.5f, 0.5f);
        root->shape.Reset();
        root->shape.type = SBoneShape::stBox;
        root->shape.box = root->obb;
        m_shared->bones->push_back(root);
        m_shared->bone_map_n->push_back(std::make_pair(root->name, u16(0)));
        m_shared->bone_map_p->push_back(std::make_pair(root->name, u16(0)));
        parents.push_back("");
        m_shared->initial_visimask.set(u64(1), TRUE);
    }

    std::sort(m_shared->bone_map_n->begin(), m_shared->bone_map_n->end(),
              [](const auto& a, const auto& b) { return xr_strcmp(a.first, b.first) < 0; });
    std::sort(m_shared->bone_map_p->begin(), m_shared->bone_map_p->end(),
              [](const auto& a, const auto& b) { return std::less<>{}(a.first._get(), b.first._get()); });

    m_shared->root_bone = BI_NONE;
    for (size_t i = 0; i < m_shared->bones->size(); ++i)
    {
        CBoneData* b = (*m_shared->bones)[i];
        const shared_str& parent_name = parents[i];
        if (!parent_name || !parent_name[0])
        {
            if (m_shared->root_bone == BI_NONE)
                m_shared->root_bone = static_cast<u16>(i);
            b->SetParentID(BI_NONE);
        }
        else
        {
            const u16 pid = LL_BoneID(parent_name);
            if (pid != BI_NONE)
            {
                (*m_shared->bones)[pid]->children.push_back(b);
                b->SetParentID(pid);
            }
            else
            {
                b->SetParentID(BI_NONE);
            }
        }
    }
    if (m_shared->root_bone == BI_NONE && !m_shared->bones->empty())
        m_shared->root_bone = 0;

    if (data)
    {
        if (IReader* ikd = data->open_chunk(OGF_S_IKDATA))
        {
            for (size_t i = 0; i < m_shared->bones->size(); ++i)
            {
                CBoneData* b = (*m_shared->bones)[i];
                const u16 vers = static_cast<u16>(ikd->r_u32());
                ikd->r_stringZ(b->game_mtl_name);
                ikd->r(&b->shape, sizeof(SBoneShape));
                b->IK_data.Import(*ikd, vers);
                Fvector v_xyz{}, v_t{};
                ikd->r_fvector3(v_xyz);
                ikd->r_fvector3(v_t);
                b->bind_transform.setXYZi(v_xyz);
                b->bind_transform.translate_over(v_t);
                b->mass = ikd->r_float();
                ikd->r_fvector3(b->center_of_mass);
            }
            if (!m_shared->bones->empty())
                (*m_shared->bones)[m_shared->root_bone]->CalculateM2B(Fidentity);
            ikd->close();
        }
    }

    if (GMLib.GetMaterial("default_object") != nullptr)
    {
        const u16 def_idx = GMLib.GetMaterialIdx("default_object");
        for (CBoneData* bd : *m_shared->bones)
        {
            if (bd->game_mtl_name.c_str() && GMLib.GetMaterial(bd->game_mtl_name.c_str()) != nullptr)
                bd->game_mtl_idx = GMLib.GetMaterialIdx(bd->game_mtl_name.c_str());
            else
                bd->game_mtl_idx = def_idx;
        }
    }

    m_root_bone = m_shared->root_bone;
    m_visimask = m_shared->initial_visimask;
    InitBoneInstances();
    CalculateBones_Invalidate();
    CalculateBones(TRUE);
}

void NullKinematics::CopyFrom(const NullVisual& src, NullModelPool& pool)
{
    NullVisual::CopyFrom(src, pool);
    const auto& from = static_cast<const NullKinematics&>(src);
    m_shared = from.m_shared;
    m_root_bone = from.m_root_bone;
    m_visimask = from.m_visimask;
    m_bones_offsets.clear();
    m_update_callback = nullptr;
    m_update_callback_param = nullptr;

    xr_delete(m_lod);
    if (from.m_lod)
        m_lod = static_cast<NullVisual*>(pool.Duplicate(from.m_lod));

    InitBoneInstances();
    CalculateBones_Invalidate();
}

void NullKinematics::Spawn()
{
    NullVisual::Spawn();
    for (CBoneInstance& bi : m_bone_instances)
        bi.construct();
    m_bones_offsets.clear();
    m_update_callback = nullptr;
    m_update_callback_param = nullptr;
    if (m_shared)
    {
        m_root_bone = m_shared->root_bone;
        m_visimask = m_shared->initial_visimask;
    }
    CalculateBones_Invalidate();
}

void NullKinematics::Depart()
{
    NullVisual::Depart();
    if (m_shared)
        m_visimask = m_shared->initial_visimask;
}

void NullKinematics::Release()
{
    m_shared.reset();
    NullVisual::Release();
}

u16 NullKinematics::LL_BoneID(LPCSTR b)
{
    if (!b || !m_shared || !m_shared->bone_map_n)
        return BI_NONE;
    const auto* map = m_shared->bone_map_n;
    const auto it = std::lower_bound(map->begin(), map->end(), b,
                                     [](const auto& n, pcstr s) { return xr_strcmp(n.first.c_str(), s) < 0; });
    if (it == map->end() || xr_strcmp(it->first.c_str(), b) != 0)
        return BI_NONE;
    return it->second;
}

u16 NullKinematics::LL_BoneID(const shared_str& b)
{
    if (!m_shared || !m_shared->bone_map_p)
        return BI_NONE;
    const auto* map = m_shared->bone_map_p;
    const auto it = std::lower_bound(map->begin(), map->end(), b, [](const auto& n, const shared_str& s)
                                     { return std::less<>{}(n.first._get(), s._get()); });
    if (it == map->end() || it->first._get() != b._get())
        return BI_NONE;
    return it->second;
}

LPCSTR NullKinematics::LL_BoneName_dbg(u16 id)
{
    if (!m_shared || !m_shared->bones || id >= m_shared->bones->size())
        return nullptr;
    return (*m_shared->bones)[id]->name.c_str();
}

CBoneInstance& NullKinematics::LL_GetBoneInstance(u16 bone_id)
{
    VERIFY(bone_id < m_bone_instances.size());
    return m_bone_instances[bone_id];
}

CBoneData& NullKinematics::LL_GetData(u16 bone_id)
{
    VERIFY(m_shared && m_shared->bones && bone_id < m_shared->bones->size());
    return *(*m_shared->bones)[bone_id];
}

const IBoneData& NullKinematics::GetBoneData(u16 bone_id) const
{
    VERIFY(m_shared && m_shared->bones && bone_id < m_shared->bones->size());
    return *(*m_shared->bones)[bone_id];
}

u16 NullKinematics::LL_BoneCount() const
{
    return (m_shared && m_shared->bones) ? static_cast<u16>(m_shared->bones->size()) : 0;
}

u16 NullKinematics::LL_VisibleBoneCount()
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    const u16 count = LL_BoneCount();
    const u64 mask = count >= 64 ? ~u64(0) : ((u64(1) << count) - 1);
    return static_cast<u16>(btwCount1(m_visimask.flags & mask));
}

const Fmatrix& NullKinematics::LL_GetTransform(u16 bone_id) const
{
    VERIFY(bone_id < m_bone_instances.size());
    return m_bone_instances[bone_id].mTransform;
}

Fobb& NullKinematics::LL_GetBox(u16 bone_id)
{
    VERIFY(m_shared && m_shared->bones && bone_id < m_shared->bones->size());
    return (*m_shared->bones)[bone_id]->obb;
}

static void RecursiveBindTransform(const NullKinematics& k, xr_vector<Fmatrix>& matrices, u16 bone_id,
                                   const Fmatrix& parent)
{
    const IBoneData& bd = k.GetBoneData(bone_id);
    Fmatrix& bm = matrices[bone_id];
    bm.mul_43(parent, bd.get_bind_transform());
    for (u16 c = 0; c < bd.GetNumChildren(); ++c)
        RecursiveBindTransform(k, matrices, bd.GetChild(c).GetSelfID(), bm);
}

void NullKinematics::LL_GetBindTransform(xr_vector<Fmatrix>& matrices)
{
    const u16 count = LL_BoneCount();
    matrices.resize(count);
    if (count > 0 && m_root_bone < count)
        RecursiveBindTransform(*this, matrices, m_root_bone, Fidentity);
}

int NullKinematics::LL_GetBoneGroups(xr_vector<xr_vector<u16>>& groups)
{
    groups.resize(m_children.size());
    if (!m_shared || !m_shared->bones)
        return static_cast<int>(groups.size());
    for (u16 bone_idx = 0; bone_idx < LL_BoneCount(); ++bone_idx)
    {
        const CBoneData* bd = (*m_shared->bones)[bone_idx];
        for (size_t child_idx = 0; child_idx < m_children.size() && child_idx < bd->child_faces.size(); ++child_idx)
        {
            if (!bd->child_faces[child_idx].empty())
                groups[child_idx].push_back(bone_idx);
        }
    }
    return static_cast<int>(groups.size());
}

void NullKinematics::LL_SetBoneRoot(u16 bone_id)
{
    if (bone_id < LL_BoneCount())
        m_root_bone = bone_id;
}

BOOL NullKinematics::LL_GetBoneVisible(u16 bone_id)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (bone_id >= LL_BoneCount())
        return FALSE;
    return m_visimask.is(u64(1) << bone_id);
}

void NullKinematics::LL_SetBoneVisible(u16 bone_id, BOOL val, BOOL bRecursive)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (bone_id >= LL_BoneCount())
        return;

    const u64 mask = u64(1) << bone_id;
    m_visimask.set(mask, val);
    CBoneData* bd = (*m_shared->bones)[bone_id];
    if (!m_visimask.is(mask))
        m_bone_instances[bone_id].mTransform.scale(0.f, 0.f, 0.f);
    else
        CalculateBones_Invalidate();
    m_bone_instances[bone_id].mRenderTransform.mul_43(m_bone_instances[bone_id].mTransform, bd->m2b_transform);

    if (bRecursive)
    {
        for (CBoneData* child : bd->children)
            LL_SetBoneVisible(child->GetSelfID(), val, bRecursive);
    }
}

u64 NullKinematics::LL_GetBonesVisible()
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    return m_visimask.get();
}

void NullKinematics::LL_SetBonesVisible(u64 mask)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (!m_shared || !m_shared->bones)
        return;
    m_visimask.assign(0);
    for (u16 b = 0; b < LL_BoneCount(); ++b)
    {
        const u64 bm = u64(1) << b;
        if (mask & bm)
        {
            m_visimask.set(bm, TRUE);
        }
        else
        {
            Fmatrix& a = m_bone_instances[b].mTransform;
            Fmatrix& r = m_bone_instances[b].mRenderTransform;
            a.scale(0.f, 0.f, 0.f);
            r.mul_43(a, (*m_shared->bones)[b]->m2b_transform);
        }
    }
    CalculateBones_Invalidate();
}

void NullKinematics::LL_AddTransformToBone(KinematicsABT::additional_bone_transform& offset)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    m_bones_offsets.push_back(offset);
}

void NullKinematics::LL_ClearAdditionalTransform(u16 bone_id)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (bone_id == BI_NONE)
    {
        m_bones_offsets.clear();
        return;
    }
    m_bones_offsets.erase(std::remove_if(m_bones_offsets.begin(), m_bones_offsets.end(),
                                         [bone_id](const auto& t) { return t.m_bone_id == bone_id; }),
                          m_bones_offsets.end());
}

void NullKinematics::CalculateBonesAdditionalTransforms(const CBoneData* bd, CBoneInstance& bi)
{
    for (const auto& it : m_bones_offsets)
    {
        if (it.m_bone_id == bd->GetSelfID())
        {
            const Fvector v_old = bi.mTransform.c;
            bi.mTransform.mulB_43(it.m_transform);
            bi.mTransform.c.add(v_old, it.m_transform.c);
        }
    }
}

void NullKinematics::BuildBoneMatrix(const CBoneData* bd, CBoneInstance& bi, const Fmatrix* parent, u8)
{
    bi.mTransform.mul_43(*parent, bd->bind_transform);
    CalculateBonesAdditionalTransforms(bd, bi);
}

void NullKinematics::CLBone(const CBoneData* bd, CBoneInstance& bi, const Fmatrix* parent, u8 channel_mask)
{
    const u16 self_id = bd->GetSelfID();
    if (!LL_GetBoneVisible(self_id))
        return;

    if (bi.callback_overwrite())
    {
        if (bi.callback())
            bi.callback()(&bi);
    }
    else
    {
        BuildBoneMatrix(bd, bi, parent, channel_mask);
        if (bi.callback())
            bi.callback()(&bi);
    }
    bi.mRenderTransform.mul_43(bi.mTransform, bd->m2b_transform);
}

void NullKinematics::Bone_Calculate(CBoneData* bd, Fmatrix* parent)
{
    if (!bd)
        return;
    CBoneInstance& bi = LL_GetBoneInstance(bd->GetSelfID());
    CLBone(bd, bi, parent, u8(-1));
    for (CBoneData* child : bd->children)
        Bone_Calculate(child, &bi.mTransform);
}

void NullKinematics::BoneChainCalculate(const CBoneData* bd, CBoneInstance& bi, u8 channel_mask, bool ignore_callbacks)
{
    const u16 self_id = bd->GetSelfID();
    const BoneCallback bc = bi.callback();
    const BOOL ow = bi.callback_overwrite();
    if (ignore_callbacks)
        bi.set_callback(bi.callback_type(), nullptr, bi.callback_param(), 0);

    if (self_id == m_root_bone)
    {
        CLBone(bd, bi, &Fidentity, channel_mask);
    }
    else
    {
        const u16 parent_id = bd->GetParentID();
        if (parent_id != BI_NONE && parent_id < LL_BoneCount())
        {
            const CBoneData* parent_bd = &LL_GetData(parent_id);
            CBoneInstance parent_bi = LL_GetBoneInstance(parent_id);
            BoneChainCalculate(parent_bd, parent_bi, channel_mask, ignore_callbacks);
            CLBone(bd, bi, &parent_bi.mTransform, channel_mask);
        }
        else
        {
            CLBone(bd, bi, &Fidentity, channel_mask);
        }
    }

    bi.set_callback(bi.callback_type(), bc, bi.callback_param(), ow);
}

void NullKinematics::Bone_GetAnimPos(Fmatrix& pos, u16 id, u8 channel_mask, bool ignore_callbacks)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (id >= LL_BoneCount())
    {
        pos.identity();
        return;
    }
    CBoneInstance bi = LL_GetBoneInstance(id);
    BoneChainCalculate(&LL_GetData(id), bi, channel_mask, ignore_callbacks);
    pos.set(bi.mTransform);
}

void NullKinematics::CalculateBones_Invalidate()
{
    m_ucalc_invalidated.store(true, std::memory_order_release);
    m_ucalc_time.store(u32(-1), std::memory_order_release);
}

void NullKinematics::CalculateBones(BOOL bForceExact)
{
    if (!m_shared || !m_shared->bones || m_shared->bones->empty() || m_root_bone >= m_shared->bones->size())
        return;

    const u32 now = CurrentTimeMs();
    const u32 cached = m_ucalc_time.load(std::memory_order_acquire);
    if (cached != u32(-1) && now == cached && !bForceExact)
        return;

    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (m_in_ucalc)
        return;
    const u32 prev = m_ucalc_time.load(std::memory_order_relaxed);
    if (prev != u32(-1) && now == prev && !bForceExact)
        return;

    OnCalculateBones();

    if (prev != u32(-1) && !bForceExact && now >= prev && (now - prev) < UCalc_Interval)
        return;

    struct UCalcRecursionGuard
    {
        bool& flag;
        explicit UCalcRecursionGuard(bool& f) noexcept : flag(f) { flag = true; }
        ~UCalcRecursionGuard() { flag = false; }
    } ucalc_guard{m_in_ucalc};

    m_ucalc_invalidated.store(false, std::memory_order_release);
    Bone_Calculate((*m_shared->bones)[m_root_bone], &Fidentity);

    if (m_update_callback)
        m_update_callback(this);

    if (!m_ucalc_invalidated.load(std::memory_order_acquire))
        m_ucalc_time.store(now, std::memory_order_release);
}

bool NullKinematics::PickBone(const Fmatrix& parent_xform, pick_result& r, float dist, const Fvector& start,
                              const Fvector& dir, u16 bone_id)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (!m_shared || !m_shared->bones || bone_id >= m_shared->bones->size() || !LL_GetBoneVisible(bone_id))
        return false;

    Fmatrix inv_parent;
    if (!inv_parent.invert_b(parent_xform))
        return false;

    Fvector s{}, d{};
    inv_parent.transform_tiny(s, start);
    inv_parent.transform_dir(d, dir);

    Fobb world_obb;
    world_obb.transform((*m_shared->bones)[bone_id]->obb, m_bone_instances[bone_id].mTransform);
    Fmatrix obb_xform;
    world_obb.xform_get(obb_xform);
    Fmatrix inv_obb;
    if (!inv_obb.invert_b(obb_xform))
        return false;

    Fvector sl{}, dl{}, pl{};
    inv_obb.transform_tiny(sl, s);
    inv_obb.transform_dir(dl, d);

    Fbox local_box;
    local_box.set(-world_obb.m_halfsize.x, -world_obb.m_halfsize.y, -world_obb.m_halfsize.z, world_obb.m_halfsize.x,
                  world_obb.m_halfsize.y, world_obb.m_halfsize.z);
    if (local_box.Pick2(sl, dl, pl) != Fbox::rpOriginOutside)
        return false;

    const float hit_dist = pl.distance_to(sl);
    if (hit_dist > dist)
        return false;

    r.dist = hit_dist;
    r.normal.set(0.f, 1.f, 0.f);
    parent_xform.transform_dir(r.normal);
    r.tri[0] = r.tri[1] = r.tri[2] = Fvector{}.mad(start, dir, hit_dist);
    return true;
}

// --- NullKinematicsAnimated --------------------------------------------------------------------

void NullKinematicsAnimated::InitBlendStartup()
{
    CBlend b;
    b.set_free_state();
#ifdef DEBUG
    b.set_falloff_state();
#endif
    m_blend_pool.clear();
    for (u32 i = 0; i < MAX_BLENDED_POOL; ++i)
    {
        m_blend_pool.push_back(b);
#ifdef DEBUG
        m_blend_pool.back().set_free_state();
#endif
    }
    for (u32 i = 0; i < MAX_PARTS; ++i)
        m_blend_cycles[i].clear();
    m_blend_fx.clear();
    for (float& f : m_channel_factors)
        f = 1.f;
}

void NullKinematicsAnimated::InitBlendInstances()
{
    m_blend_instances.clear();
    m_blend_instances.resize(LL_BoneCount());
}

void NullKinematicsAnimated::Load(pcstr name, IReader* data, u32 dw_flags, NullModelPool& pool)
{
    NullKinematics::Load(name, data, dw_flags, pool);

    m_motions.clear();
    m_partition = nullptr;
    m_update_last_time = 0;

    auto load_omf = [&](pcstr omf_path)
    {
        if (!xr_FS)
            return;
        string_path fn{};
        if (!FS.exist(fn, "$level$", omf_path) && !FS.exist(fn, "$game_meshes$", omf_path))
        {
            Msg("! NullKinematicsAnimated: missing motion file '%s' for model '%s'", omf_path, name ? name : "");
            return;
        }
        m_motions.push_back(SMotionsSlot());
        bool ok = true;
        if (!g_pMotionsContainer->has(omf_path))
        {
            IReader* ms = FS.r_open(fn);
            ok = ms && m_motions.back().motions.create(omf_path, ms, m_shared->bones);
            if (ms)
                FS.r_close(ms);
        }
        if (ok)
            ok = m_motions.back().motions.create(omf_path, nullptr, m_shared->bones);
        if (!ok)
        {
            m_motions.pop_back();
            Msg("! NullKinematicsAnimated: failed to load motion file '%s' for model '%s'", omf_path, name ? name : "");
        }
    };

    if (data)
    {
        if (data->find_chunk(OGF_S_MOTION_REFS))
        {
            string_path items_nm{};
            data->r_stringZ(items_nm, sizeof(items_nm));
            const u32 set_cnt = _GetItemCount(items_nm);
            m_motions.reserve(set_cnt);
            string_path nm{};
            for (u32 k = 0; k < set_cnt; ++k)
            {
                _GetItem(items_nm, k, nm);
                if (strstr(nm, "\\*.omf") || strstr(nm, "/*.omf"))
                {
                    if (xr_FS)
                    {
                        FS_FileSet fset;
                        FS.file_list(fset, "$game_meshes$", FS_ListFiles, nm);
                        FS.file_list(fset, "$level$", FS_ListFiles, nm);
                        for (const auto& f : fset)
                            load_omf(f.name.c_str());
                    }
                    continue;
                }
                xr_strcat(nm, ".omf");
                load_omf(nm);
            }
        }
        else if (data->find_chunk(OGF_S_MOTION_REFS2))
        {
            const u32 set_cnt = data->r_u32();
            m_motions.reserve(set_cnt);
            string_path nm{};
            for (u32 k = 0; k < set_cnt; ++k)
            {
                data->r_stringZ(nm, sizeof(nm));
                if (strstr(nm, "\\*.omf") || strstr(nm, "/*.omf"))
                {
                    if (xr_FS)
                    {
                        FS_FileSet fset;
                        FS.file_list(fset, "$game_meshes$", FS_ListFiles, nm);
                        FS.file_list(fset, "$level$", FS_ListFiles, nm);
                        for (const auto& f : fset)
                            load_omf(f.name.c_str());
                    }
                    continue;
                }
                xr_strcat(nm, ".omf");
                load_omf(nm);
            }
        }
        else if (data->find_chunk(OGF_S_SMPARAMS) && data->find_chunk(OGF_S_MOTIONS))
        {
            string_path nm{};
            strconcat(sizeof(nm), nm, name ? name : "inline", ".ogf");
            m_motions.push_back(SMotionsSlot());
            if (!m_motions.back().motions.create(nm, data, m_shared->bones))
                m_motions.pop_back();
        }
    }

    if (!m_motions.empty())
    {
        m_partition = m_motions[0].motions.partition();
        if (xr_FS && FS.get_path("$game_meshes$") && name && name[0])
        {
            string_path ltx_rel{}, ltx_full{};
            MakeShortBaseName(name, ltx_rel);
            xr_strcat(ltx_rel, sizeof(ltx_rel), ".ltx");
            if (FS.exist(ltx_full, "$game_meshes$", ltx_rel))
            {
                CInifile ini(ltx_full, TRUE, TRUE, FALSE);
                if (!ini.sections().empty())
                {
                    m_partition->load([this](pcstr bone) { return LL_BoneID(bone); },
                                      [&ini](pcstr section, const CPartition::SectionVisitor& visit)
                                      {
                                          if (!ini.section_exist(section))
                                              return;
                                          const CInifile::Sect& s = ini.r_section(section);
                                          for (const CInifile::Item& item : s.Data)
                                              visit(item.first, item.second);
                                      });
                }
            }
        }

        for (SMotionsSlot& ms : m_motions)
        {
            ms.bone_motions.resize(m_shared->bones->size());
            for (size_t i = 0; i < m_shared->bones->size(); ++i)
                ms.bone_motions[i] = ms.motions.bone_motions((*m_shared->bones)[i]->name);
        }
    }

    InitBlendInstances();
    InitBlendStartup();
}

void NullKinematicsAnimated::CopyFrom(const NullVisual& src, NullModelPool& pool)
{
    NullKinematics::CopyFrom(src, pool);
    const auto& from = static_cast<const NullKinematicsAnimated&>(src);
    m_motions = from.m_motions;
    m_partition = from.m_partition;
    m_update_last_time = 0;
    m_blend_destroy_callback = nullptr;
    m_update_tracks_callback = nullptr;
    InitBlendInstances();
    InitBlendStartup();
}

void NullKinematicsAnimated::Spawn()
{
    NullKinematics::Spawn();
    InitBlendInstances();
    InitBlendStartup();
    m_update_tracks_callback = nullptr;
    m_blend_destroy_callback = nullptr;
    m_update_last_time = CurrentTimeMs();
}

#ifdef DEBUG
std::pair<LPCSTR, LPCSTR> NullKinematicsAnimated::LL_MotionDefName_dbg(MotionID id)
{
    if (!id.valid() || id.slot >= m_motions.size())
        return {nullptr, nullptr};
    const shared_motions& sm = m_motions[id.slot].motions;
    for (const auto& it : *sm.motion_map())
    {
        if (it.second == id.idx)
            return {it.first.c_str(), sm.id().c_str()};
    }
    return {nullptr, nullptr};
}
#endif

u32 NullKinematicsAnimated::LL_PartBlendsCount(u32 bone_part_id)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    return bone_part_id < MAX_PARTS ? static_cast<u32>(m_blend_cycles[bone_part_id].size()) : 0u;
}

CBlend* NullKinematicsAnimated::LL_PartBlend(u32 bone_part_id, u32 n)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (bone_part_id >= MAX_PARTS || n >= m_blend_cycles[bone_part_id].size())
        return nullptr;
    return m_blend_cycles[bone_part_id][n];
}

void NullKinematicsAnimated::LL_IterateBlends(IterateBlendsCallback& callback)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    for (CBlend& it : m_blend_pool)
    {
        if (it.blend_state() != CBlend::eFREE_SLOT)
            callback(it);
    }
}

CMotionDef* NullKinematicsAnimated::LL_GetMotionDef(MotionID id)
{
    if (!id.valid() || id.slot >= m_motions.size())
        return nullptr;
    return m_motions[id.slot].motions.motion_def(id.idx);
}

CMotion* NullKinematicsAnimated::LL_GetRootMotion(MotionID id)
{
    return LL_GetMotion(id, m_root_bone);
}

CMotion* NullKinematicsAnimated::LL_GetMotion(MotionID id, u16 bone_id)
{
    if (!id.valid() || id.slot >= m_motions.size())
        return nullptr;
    auto& bm = m_motions[id.slot].bone_motions;
    if (bone_id >= bm.size() || !bm[bone_id] || id.idx >= bm[bone_id]->size())
        return nullptr;
    return &bm[bone_id]->at(id.idx);
}

MotionID NullKinematicsAnimated::LL_MotionID(LPCSTR b)
{
    MotionID id;
    if (!b)
        return id;
    for (int k = static_cast<int>(m_motions.size()) - 1; k >= 0; --k)
    {
        const shared_motions& sm = m_motions[static_cast<size_t>(k)].motions;
        const auto it = sm.motion_map()->find(shared_str(b));
        if (it != sm.motion_map()->end())
        {
            id.set(static_cast<u16>(k), it->second);
            break;
        }
    }
    return id;
}

u16 NullKinematicsAnimated::LL_PartID(LPCSTR b)
{
    if (!m_partition || !b)
        return BI_NONE;
    for (u16 id = 0; id < MAX_PARTS; ++id)
    {
        const CPartDef& p = (*m_partition)[id];
        if (p.Name && xr_stricmp(b, p.Name.c_str()) == 0)
            return id;
    }
    return BI_NONE;
}

void NullKinematicsAnimated::BlendAdd(u16 bone_id, CBlend* handle)
{
    if (!handle || bone_id >= m_blend_instances.size())
        return;
    auto& vec = m_blend_instances[bone_id];
    if (vec.size() >= MAX_BLENDED)
    {
        if (handle->fall_at_end)
            return;
        const auto min_it = std::min_element(vec.begin(), vec.end(),
                                             [](const CBlend* a, const CBlend* b)
                                             {
                                                 const float wa = a ? a->blendAmount : 0.f;
                                                 const float wb = b ? b->blendAmount : 0.f;
                                                 if (std::isnan(wa))
                                                     return !std::isnan(wb);
                                                 if (std::isnan(wb))
                                                     return false;
                                                 return wa < wb;
                                             });
        if (min_it != vec.end())
            vec.erase(min_it);
    }
    vec.push_back(handle);
}

void NullKinematicsAnimated::BoneMotionStart(CBoneData* bd, CBlend* handle)
{
    if (!bd || bd->GetSelfID() >= m_blend_instances.size())
        return;
    BlendAdd(bd->GetSelfID(), handle);
    for (CBoneData* child : bd->children)
        BoneMotionStart(child, handle);
}

void NullKinematicsAnimated::BoneMotionStop(CBoneData* bd, CBlend* handle)
{
    if (!bd || bd->GetSelfID() >= m_blend_instances.size())
        return;
    auto& vec = m_blend_instances[bd->GetSelfID()];
    vec.erase(std::remove(vec.begin(), vec.end(), handle), vec.end());
    for (CBoneData* child : bd->children)
        BoneMotionStop(child, handle);
}

void NullKinematicsAnimated::FadeCycle(u16 part, float falloff, u8 mask_channel)
{
    if (part >= MAX_PARTS)
        return;
    for (CBlend* bp : m_blend_cycles[part])
    {
        if (!(mask_channel & (1 << bp->channel)))
            continue;
        bp->set_falloff_state();
        bp->blendFalloff = falloff;
        if (bp->stop_at_end)
            bp->stop_at_end_callback = false;
    }
}

void NullKinematicsAnimated::LL_CloseCycle(u16 part, u8 mask_channel)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (part >= MAX_PARTS || !m_partition)
        return;
    auto& cycles = m_blend_cycles[part];
    for (auto it = cycles.begin(); it != cycles.end();)
    {
        CBlend* bp = *it;
        if (!(mask_channel & (1 << bp->channel)))
        {
            ++it;
            continue;
        }
        bp->set_free_state();
        if (bp->bone_or_part < MAX_PARTS)
        {
            const CPartDef& pd = (*m_partition)[bp->bone_or_part];
            for (u32 b_idx : pd.bones)
            {
                if (b_idx < m_blend_instances.size())
                {
                    auto& bv = m_blend_instances[b_idx];
                    bv.erase(std::remove(bv.begin(), bv.end(), bp), bv.end());
                }
            }
        }
        it = cycles.erase(it);
    }
}

void NullKinematicsAnimated::LL_SetChannelFactor(u16 channel, float factor)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (channel < MAX_CHANNELS)
        m_channel_factors[channel] = factor;
}

CBlend* NullKinematicsAnimated::CreateBlend()
{
    UpdateTracks();
    for (CBlend& it : m_blend_pool)
    {
        if (it.blend_state() == CBlend::eFREE_SLOT)
            return &it;
    }
    return nullptr;
}

CBlend* NullKinematicsAnimated::LL_PlayCycle(u16 partition, MotionID motion, BOOL bMixing, float blendAccrue,
                                             float blendFalloff, float Speed, BOOL noloop, PlayCallback Callback,
                                             LPVOID CallbackParam, u8 channel)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    if (!motion.valid() || !m_partition)
        return nullptr;

    if (partition == BI_NONE)
    {
        for (u16 i = 0; i < MAX_PARTS; ++i)
            LL_PlayCycle(i, motion, bMixing, blendAccrue, blendFalloff, Speed, noloop, Callback, CallbackParam,
                         channel);
        return nullptr;
    }
    if (partition >= MAX_PARTS || !m_partition->part(partition).Name)
        return nullptr;

    if (channel == 0)
    {
        if (bMixing)
            FadeCycle(partition, blendFalloff, static_cast<u8>(1 << channel));
        else
            LL_CloseCycle(partition, static_cast<u8>(1 << channel));
    }

    CBlend* b = CreateBlend();
    if (!b)
        return nullptr;

    b->set_accrue_state();
    b->blendAmount = bMixing ? EPS_S : 1.f;
    b->blendAccrue = blendAccrue;
    b->blendFalloff = 0.f;
    b->blendPower = 1.f;
    b->speed = Speed;
    b->motionID = motion;
    b->timeCurrent = 0.f;
    const CMotion* root_m = LL_GetRootMotion(motion);
    b->timeTotal = root_m ? root_m->GetLength() : 0.1f;
    b->bone_or_part = partition;
    b->stop_at_end = noloop != FALSE;
    b->playing = true;
    b->stop_at_end_callback = true;
    b->Callback = Callback;
    b->CallbackParam = CallbackParam;
    b->channel = channel < MAX_CHANNELS ? channel : 0;
    b->fall_at_end = b->stop_at_end && (b->channel > 1);

    const CPartDef& pd = (*m_partition)[partition];
    for (u32 b_idx : pd.bones)
    {
        if (b_idx < m_blend_instances.size())
            BlendAdd(static_cast<u16>(b_idx), b);
    }
    m_blend_cycles[partition].push_back(b);
    return b;
}

CBlend* NullKinematicsAnimated::LL_PlayCycle(u16 partition, MotionID motion, BOOL bMixIn, PlayCallback Callback,
                                             LPVOID CallbackParam, u8 channel)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    CMotionDef* def = LL_GetMotionDef(motion);
    if (!def)
        return nullptr;
    return LL_PlayCycle(partition, motion, bMixIn, def->Accrue(), def->Falloff(), def->Speed(), def->StopAtEnd(),
                        Callback, CallbackParam, channel);
}

void NullKinematicsAnimated::DestroyCycle(CBlend& b)
{
    if (m_blend_destroy_callback)
        m_blend_destroy_callback->BlendDestroy(b);
    b.set_free_state();
    if (!m_partition || b.bone_or_part >= MAX_PARTS)
        return;
    const CPartDef& pd = m_partition->part(b.bone_or_part);
    for (u32 b_idx : pd.bones)
    {
        if (b_idx < m_blend_instances.size())
        {
            auto& bv = m_blend_instances[b_idx];
            bv.erase(std::remove(bv.begin(), bv.end(), &b), bv.end());
        }
    }
}

void NullKinematicsAnimated::LL_UpdateTracks(float dt, bool b_force, bool leave_blends)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    const u32 cur_frame = (m_host_ptr && *m_host_ptr) ? (*m_host_ptr)->State().dwFrame : ++m_fallback_frame;

    for (u16 part = 0; part < MAX_PARTS; ++part)
    {
        if (!m_partition || !m_partition->part(part).Name)
            continue;
        auto& cycles = m_blend_cycles[part];
        for (auto it = cycles.begin(); it != cycles.end();)
        {
            CBlend* bp = *it;
            if (!b_force && bp->dwFrame == cur_frame)
            {
                ++it;
                continue;
            }
            bp->dwFrame = cur_frame;
            if (bp->update(dt, bp->Callback) && !leave_blends)
            {
                DestroyCycle(*bp);
                it = cycles.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    for (auto it = m_blend_fx.begin(); it != m_blend_fx.end();)
    {
        CBlend* bp = *it;
        if (!bp->stop_at_end_callback)
        {
            bp->playing = false;
            ++it;
            continue;
        }
        bp->update_time(dt);
        if (bp->blend_state() == CBlend::eAccrue)
        {
            bp->blendAmount += dt * bp->blendAccrue * bp->blendPower * bp->speed;
            if (bp->blendAmount >= bp->blendPower)
            {
                bp->blendAmount = bp->blendPower;
                bp->set_falloff_state();
            }
            ++it;
        }
        else if (bp->blend_state() == CBlend::eFalloff)
        {
            bp->blendAmount -= dt * bp->blendFalloff * bp->blendPower * bp->speed;
            if (bp->blendAmount <= 0.f)
            {
                bp->set_free_state();
                if (m_shared && m_shared->bones && bp->bone_or_part < m_shared->bones->size())
                    BoneMotionStop((*m_shared->bones)[bp->bone_or_part], bp);
                it = m_blend_fx.erase(it);
            }
            else
            {
                ++it;
            }
        }
        else
        {
            ++it;
        }
    }
}

void NullKinematicsAnimated::UpdateTracks()
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    const u32 now = (m_host_ptr && *m_host_ptr) ? (*m_host_ptr)->State().dwTimeGlobal : (m_fallback_time_ms += 33);
    if (m_update_last_time == now)
        return;

    const u32 elapsed_ms = std::min<u32>(now >= m_update_last_time ? (now - m_update_last_time) : 0u, 66u);
    const float dt = float(elapsed_ms) / 1000.f;

    if (m_update_tracks_callback)
    {
        const float full_dt = float(now >= m_update_last_time ? (now - m_update_last_time) : 0u) / 1000.f;
        if ((*m_update_tracks_callback)(full_dt, *this))
        {
            m_update_last_time = now;
            return;
        }
    }
    m_update_last_time = now;
    LL_UpdateTracks(dt, false, false);
}

MotionID NullKinematicsAnimated::ID_Cycle_Safe(LPCSTR n)
{
    MotionID id;
    if (!n)
        return id;
    for (int k = static_cast<int>(m_motions.size()) - 1; k >= 0; --k)
    {
        const shared_motions& sm = m_motions[static_cast<size_t>(k)].motions;
        const auto it = sm.cycle()->find(shared_str(n));
        if (it != sm.cycle()->end())
        {
            id.set(static_cast<u16>(k), it->second);
            break;
        }
    }
    return id;
}

MotionID NullKinematicsAnimated::ID_Cycle_Safe(shared_str n)
{
    MotionID id;
    for (int k = static_cast<int>(m_motions.size()) - 1; k >= 0; --k)
    {
        const shared_motions& sm = m_motions[static_cast<size_t>(k)].motions;
        const auto it = sm.cycle()->find(n);
        if (it != sm.cycle()->end())
        {
            id.set(static_cast<u16>(k), it->second);
            break;
        }
    }
    return id;
}

MotionID NullKinematicsAnimated::ID_Cycle(LPCSTR n)
{
    const MotionID id = ID_Cycle_Safe(n);
    if (!id.valid())
        Msg("! NullKinematicsAnimated: can't find cycle '%s'", n ? n : "");
    return id;
}

MotionID NullKinematicsAnimated::ID_Cycle(shared_str n)
{
    const MotionID id = ID_Cycle_Safe(n);
    if (!id.valid())
        Msg("! NullKinematicsAnimated: can't find cycle '%s'", n.c_str() ? n.c_str() : "");
    return id;
}

CBlend* NullKinematicsAnimated::PlayCycle(LPCSTR n, BOOL bMixIn, PlayCallback Callback, LPVOID CallbackParam,
                                          u8 channel)
{
    const MotionID id = ID_Cycle_Safe(n);
    if (!id.valid())
        return nullptr;
    return PlayCycle(id, bMixIn, Callback, CallbackParam, channel);
}

CBlend* NullKinematicsAnimated::PlayCycle(MotionID m, BOOL bMixIn, PlayCallback Callback, LPVOID CallbackParam,
                                          u8 channel)
{
    CMotionDef* def = LL_GetMotionDef(m);
    if (!def)
        return nullptr;
    return LL_PlayCycle(def->bone_or_part, m, bMixIn, def->Accrue(), def->Falloff(), def->Speed(), def->StopAtEnd(),
                        Callback, CallbackParam, channel);
}

CBlend* NullKinematicsAnimated::PlayCycle(u16 partition, MotionID m, BOOL bMixIn, PlayCallback Callback,
                                          LPVOID CallbackParam, u8 channel)
{
    CMotionDef* def = LL_GetMotionDef(m);
    if (!def)
        return nullptr;
    return LL_PlayCycle(partition, m, bMixIn, def->Accrue(), def->Falloff(), def->Speed(), def->StopAtEnd(), Callback,
                        CallbackParam, channel);
}

MotionID NullKinematicsAnimated::ID_FX_Safe(LPCSTR n)
{
    MotionID id;
    if (!n)
        return id;
    for (int k = static_cast<int>(m_motions.size()) - 1; k >= 0; --k)
    {
        const shared_motions& sm = m_motions[static_cast<size_t>(k)].motions;
        const auto it = sm.fx()->find(shared_str(n));
        if (it != sm.fx()->end())
        {
            id.set(static_cast<u16>(k), it->second);
            break;
        }
    }
    return id;
}

MotionID NullKinematicsAnimated::ID_FX(LPCSTR n)
{
    const MotionID id = ID_FX_Safe(n);
    if (!id.valid())
        Msg("! NullKinematicsAnimated: can't find FX '%s'", n ? n : "");
    return id;
}

CBlend* NullKinematicsAnimated::PlayFX(MotionID m, float power_scale)
{
    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    CMotionDef* def = LL_GetMotionDef(m);
    if (!def || !m.valid())
        return nullptr;
    if (m_blend_fx.size() >= MAX_BLENDED)
        return nullptr;
    u16 bone = def->bone_or_part;
    if (bone == BI_NONE)
        bone = m_root_bone;
    if (!m_shared || !m_shared->bones || bone >= m_shared->bones->size())
        return nullptr;

    CBlend* b = CreateBlend();
    if (!b)
        return nullptr;

    b->set_accrue_state();
    b->blendAmount = EPS_S;
    b->blendAccrue = def->Accrue();
    b->blendFalloff = def->Falloff();
    b->blendPower = def->Power() * power_scale;
    b->speed = def->Speed();
    b->motionID = m;
    b->timeCurrent = 0.f;
    const CMotion* bm = LL_GetMotion(m, bone);
    b->timeTotal = bm ? bm->GetLength() : 0.1f;
    b->bone_or_part = bone;
    b->playing = true;
    b->stop_at_end_callback = true;
    b->stop_at_end = false;
    b->Callback = nullptr;
    b->CallbackParam = nullptr;
    b->channel = 0;
    b->fall_at_end = false;

    BoneMotionStart((*m_shared->bones)[bone], b);
    m_blend_fx.push_back(b);
    return b;
}

CBlend* NullKinematicsAnimated::PlayFX(LPCSTR n, float power_scale)
{
    const MotionID id = ID_FX(n);
    return PlayFX(id, power_scale);
}

CBlend* NullKinematicsAnimated::PlayFX_Safe(cpcstr n, float power_scale)
{
    const MotionID id = ID_FX_Safe(n);
    return id.valid() ? PlayFX(id, power_scale) : nullptr;
}

const CPartition& NullKinematicsAnimated::partitions() const
{
    static const CPartition s_empty_partition{};
    return m_partition ? *m_partition : s_empty_partition;
}

float NullKinematicsAnimated::get_animation_length(MotionID motion_ID)
{
    if (!motion_ID.valid() || motion_ID.slot >= m_motions.size())
        return 0.1f;
    const CMotion* m = LL_GetRootMotion(motion_ID);
    const CMotionDef* def = LL_GetMotionDef(motion_ID);
    const float speed = (def && def->Speed() > EPS_S) ? def->Speed() : 1.f;
    return m ? (m->GetLength() / speed) : 0.1f;
}

void NullKinematicsAnimated::LL_BuldBoneMatrixDequatize(const CBoneData* bd, u8 channel_mask, SKeyTable& keys)
{
    if (!bd)
        return;

    std::scoped_lock<std::recursive_mutex> lock{m_ucalc_mutex};
    const u16 self_id = bd->GetSelfID();
    if (self_id >= m_blend_instances.size())
        return;

    for (CBlend* b : m_blend_instances[self_id])
    {
        if (!b || b->channel >= MAX_CHANNELS)
            continue;
        const u8 ch = b->channel;
        if (!(channel_mask & (1 << ch)))
            continue;

        int& b_count = keys.chanel_blend_conts[ch];
        if (b_count < 0 || b_count >= static_cast<int>(MAX_BLENDED))
            continue;

        keys.blends[ch][b_count] = b;
        CKey& dst = keys.keys[ch][b_count];
        if (const CMotion* m = LL_GetMotion(b->motionID, self_id))
        {
            DequantizeKey(dst, *b, *m);
        }
        else
        {
            dst.Q.identity();
            dst.T.set(0.f, 0.f, 0.f);
        }
        ++b_count;
    }
}

void NullKinematicsAnimated::LL_BoneMatrixBuild(CBoneInstance& bi, const Fmatrix* parent, const SKeyTable& keys)
{
    Fquaternion res_q{};
    Fvector res_t{};
    bool has_result = false;
    float total_ch_factor = 0.f;

    for (u32 ch = 0; ch < MAX_CHANNELS; ++ch)
    {
        const int count = std::min(keys.chanel_blend_conts[ch], static_cast<int>(MAX_BLENDED));
        if (count <= 0)
            continue;

        CKey ch_key = keys.keys[ch][0];
        float ch_w_sum = keys.blends[ch][0] ? std::max(0.f, keys.blends[ch][0]->blendAmount) : 0.f;
        for (int i = 1; i < count; ++i)
        {
            const float w = keys.blends[ch][i] ? std::max(0.f, keys.blends[ch][i]->blendAmount) : 0.f;
            ch_w_sum += w;
            const float t = (ch_w_sum > EPS_S) ? clampr(w / ch_w_sum, 0.f, 1.f) : 0.f;
            const Fquaternion prev_q = ch_key.Q;
            ch_key.Q.slerp(prev_q, keys.keys[ch][i].Q, t);
            const Fvector prev_t = ch_key.T;
            ch_key.T.lerp(prev_t, keys.keys[ch][i].T, t);
        }

        const float ch_factor = std::max(0.f, m_channel_factors[ch]);
        if (!has_result)
        {
            res_q = ch_key.Q;
            res_t = ch_key.T;
            total_ch_factor = ch_factor;
            has_result = true;
        }
        else
        {
            total_ch_factor += ch_factor;
            const float t = (total_ch_factor > EPS_S) ? clampr(ch_factor / total_ch_factor, 0.f, 1.f) : 0.f;
            const Fquaternion prev_q = res_q;
            res_q.slerp(prev_q, ch_key.Q, t);
            const Fvector prev_t = res_t;
            res_t.lerp(prev_t, ch_key.T, t);
        }
    }

    if (!has_result)
    {
        res_q.identity();
        res_t.set(0.f, 0.f, 0.f);
    }

    Fmatrix res;
    res.mk_xform(res_q, res_t);
    bi.mTransform.mul_43(parent ? *parent : Fidentity, res);
}

void NullKinematicsAnimated::BuildBoneMatrix(const CBoneData* bd, CBoneInstance& bi, const Fmatrix* parent,
                                             u8 channel_mask)
{
    SKeyTable keys;
    LL_BuldBoneMatrixDequatize(bd, channel_mask, keys);
    bool has_keys = false;
    for (u32 ch = 0; ch < MAX_CHANNELS; ++ch)
    {
        if (keys.chanel_blend_conts[ch] > 0)
        {
            has_keys = true;
            break;
        }
    }
    if (has_keys)
    {
        LL_BoneMatrixBuild(bi, parent, keys);
        CalculateBonesAdditionalTransforms(bd, bi);
        return;
    }
    NullKinematics::BuildBoneMatrix(bd, bi, parent, channel_mask);
}

// --- NullModelPool -----------------------------------------------------------------------------

NullModelPool::NullModelPool(IRenderEngineHost* const* host_ptr) : m_host_ptr(host_ptr)
{
    if (g_pMotionsContainer == nullptr)
    {
        g_pMotionsContainer = xr_new<motions_container>();
        m_owns_motions_container = true;
    }
}

NullModelPool::~NullModelPool()
{
    Destroy();
}

std::string NullModelPool::NormalizeModelName(pcstr name)
{
    if (!name)
        return {};
    std::string out(name);
    for (char& ch : out)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (const size_t dot = out.rfind('.'); dot != std::string::npos)
    {
        const size_t slash = out.find_last_of("\\/");
        if (slash == std::string::npos || dot > slash)
            out.resize(dot);
    }
    return out;
}

std::unique_ptr<NullVisual> NullModelPool::Instantiate(u32 type)
{
    switch (type)
    {
    case MT_SKELETON_ANIM:
        return std::make_unique<NullKinematicsAnimated>(m_host_ptr);
    case MT_SKELETON_RIGID:
        return std::make_unique<NullKinematics>(m_host_ptr);
    default:
    {
        auto vis = std::make_unique<NullVisual>();
        vis->SetType(type);
        return vis;
    }
    }
}

NullVisual* NullModelPool::FindBase(pcstr low_name) const
{
    const auto it = m_bases.find(low_name ? low_name : "");
    return it != m_bases.end() ? it->second.get() : nullptr;
}

NullVisual* NullModelPool::LoadBase(pcstr name, IReader* data, bool allow_register)
{
    std::unique_ptr<NullVisual> vis;
    if (data)
    {
        ogf_header hdr{};
        if (data->find_chunk(OGF_HEADER))
            data->r_chunk_safe(OGF_HEADER, &hdr, sizeof(hdr));
        else
            hdr.type = MT_NORMAL;
        vis = Instantiate(hdr.type);
        vis->Load(name, data, 0, *this);
    }
    else
    {
        string_path file_name{};
        if (!name || !name[0])
            return nullptr;
        if (strext(name) == nullptr)
            strconcat(sizeof(file_name), file_name, name, ".ogf");
        else
            xr_strcpy(file_name, sizeof(file_name), name);

        if (!xr_FS)
            return nullptr;
        string_path fn{};
        if (FS.exist(name))
            xr_strcpy(fn, sizeof(fn), name);
        else if (!FS.exist(fn, "$level$", file_name) && !FS.exist(fn, "$game_meshes$", file_name))
        {
            Msg("! NullRender: model '%s' not found", file_name);
            return nullptr;
        }

        IReader* reader = FS.r_open(fn);
        if (!reader)
            return nullptr;

        ogf_header hdr{};
        if (reader->find_chunk(OGF_HEADER))
            reader->r_chunk_safe(OGF_HEADER, &hdr, sizeof(hdr));
        else
            hdr.type = MT_NORMAL;
        vis = Instantiate(hdr.type);
        vis->Load(name, reader, 0, *this);
        FS.r_close(reader);
    }

    NullVisual* raw = vis.get();
    if (allow_register)
        m_bases.emplace(NormalizeModelName(name), std::move(vis));
    else
        m_children_owned.push_back(std::move(vis));
    return raw;
}

IRenderVisual* NullModelPool::Create(pcstr name, IReader* data)
{
    if (!name || !name[0])
        return nullptr;

    const std::string low_name = NormalizeModelName(name);
    if (!data)
    {
        const auto pit = m_pool.find(low_name);
        if (pit != m_pool.end() && !pit->second.empty())
        {
            NullVisual* recycled = pit->second.back();
            pit->second.pop_back();
            recycled->Spawn();
            return recycled;
        }
    }

    NullVisual* base = FindBase(low_name.c_str());
    if (!base)
    {
        m_allow_children_duplicate = false;
        base = LoadBase(name, data, true);
        m_allow_children_duplicate = true;
        if (!base)
            return nullptr;
    }

    IRenderVisual* clone = Duplicate(base);
    m_registry.emplace(clone, low_name);
    return clone;
}

IRenderVisual* NullModelPool::CreateChild(pcstr name, IReader* data)
{
    const std::string low_name = NormalizeModelName(name);
    NullVisual* base = FindBase(low_name.c_str());
    if (!base)
        base = LoadBase(name, data, false);
    if (!base)
        return nullptr;

    if (m_allow_children_duplicate)
        return Duplicate(base);

    // Detach from m_children_owned when parent NullVisual will own and delete it.
    for (auto it = m_children_owned.begin(); it != m_children_owned.end(); ++it)
    {
        if (it->get() == base)
        {
            NullVisual* raw = it->release();
            m_children_owned.erase(it);
            return raw;
        }
    }
    return base;
}

IRenderVisual* NullModelPool::Duplicate(IRenderVisual* visual)
{
    if (!visual)
        return nullptr;
    if (visual->getType() == MT_PARTICLE_EFFECT || visual->getType() == MT_PARTICLE_GROUP)
        return xr_new<NullParticleCustom>(static_cast<NullParticleCustom*>(visual)->Name().c_str());

    const auto* src = static_cast<const NullVisual*>(visual);
    std::unique_ptr<NullVisual> clone = Instantiate(src->getType());
    clone->CopyFrom(*src, *this);
    clone->Spawn();
    return clone.release();
}

IRenderVisual* NullModelPool::CreateParticles(pcstr name)
{
    return xr_new<NullParticleCustom>(name);
}

void NullModelPool::Delete(IRenderVisual*& visual, bool discard)
{
    if (!visual)
        return;

    if (visual->getType() == MT_PARTICLE_EFFECT || visual->getType() == MT_PARTICLE_GROUP)
    {
        auto* particle = static_cast<NullParticleCustom*>(visual);
        xr_delete(particle);
        visual = nullptr;
        return;
    }

    auto* nv = static_cast<NullVisual*>(visual);
    nv->Depart();

    const auto reg_it = m_registry.find(visual);
    if (reg_it != m_registry.end())
    {
        if (!discard && !m_force_discard)
        {
            m_pool[reg_it->second].push_back(nv);
            visual = nullptr;
            return;
        }
        m_registry.erase(reg_it);
    }

    xr_delete(nv);
    visual = nullptr;
}

void NullModelPool::Clear(bool complete)
{
    for (auto& [key, list] : m_pool)
    {
        for (NullVisual* nv : list)
        {
            m_registry.erase(nv);
            xr_delete(nv);
        }
        list.clear();
    }
    m_pool.clear();

    if (complete)
    {
        for (auto& [key, base] : m_bases)
            base->Release();
        m_bases.clear();
        for (auto& ch : m_children_owned)
            ch->Release();
        m_children_owned.clear();
        if (g_pMotionsContainer)
            g_pMotionsContainer->clean(false);
    }
}

void NullModelPool::Destroy()
{
    m_force_discard = true;
    Clear(false);

    while (!m_registry.empty())
    {
        IRenderVisual* vis = m_registry.begin()->first;
        Delete(vis, true);
    }

    Clear(true);
    m_force_discard = false;

    if (m_owns_motions_container && g_pMotionsContainer)
    {
        g_pMotionsContainer->clean(true);
        xr_delete(g_pMotionsContainer);
        m_owns_motions_container = false;
    }
}
} // namespace xray::render
