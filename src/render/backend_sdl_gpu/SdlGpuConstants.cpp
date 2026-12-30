#include "stdafx.h"
#pragma hdrstop

#include "shared/r_constants.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
class cl_sampler final : public R_constant_setup
{
    void setup(CBackend& /*cmd_list*/, R_constant* /*C*/) override {}
};

cl_sampler binder_sampler;

[[nodiscard]] int safe_strcmp(pcstr a, pcstr b) noexcept
{
    if (a == b)
        return 0;
    if (!a)
        return -1;
    if (!b)
        return 1;
    return std::strcmp(a, b);
}

[[nodiscard]] bool constant_name_less(const ref_constant& C1, const ref_constant& C2) noexcept
{
    return safe_strcmp(C1->name.c_str(), C2->name.c_str()) < 0;
}

[[nodiscard]] bool constant_name_less_key(const ref_constant& C, pcstr name) noexcept
{
    return safe_strcmp(C->name.c_str(), name) < 0;
}
} // namespace

BOOL R_constant_table::parse(void* _desc, u32 destination)
{
    const auto* stage = static_cast<const SdlGpuCompiledStage*>(_desc);
    if (!stage)
        return FALSE;

    if (!std::is_sorted(table.begin(), table.end(), constant_name_less))
        std::sort(table.begin(), table.end(), constant_name_less);

    for (const auto& samp : stage->metadata.samplers)
    {
        const u16 stage_index =
            static_cast<u16>(samp.slot + ((destination & RC_dest_pixel) ? 0u : CTexture::rstVertex));

        pcstr name = samp.name.c_str();
        auto it = std::lower_bound(table.begin(), table.end(), name, constant_name_less_key);
        if (it == table.end() || safe_strcmp((*it)->name.c_str(), name) != 0)
        {
            ref_constant C = xr_new<R_constant>();
            C->name = name;
            C->destination = RC_dest_sampler;
            C->type = RC_sampler;
            C->handler = &binder_sampler;
            R_constant_load& L = C->samp;
            L.index = stage_index;
            L.cls = RC_sampler;
            L.location = samp.slot;
            table.insert(it, std::move(C));
        }
        else
        {
            const ref_constant& C = *it;
            R_ASSERT(C->destination == RC_dest_sampler);
            R_ASSERT(C->type == RC_sampler);
            // A shared sampler across VS+PS has a single R_constant_load::samp slot;
            // prefer the pixel stage (< rstVertex) deterministically regardless of parse/merge order,
            // while still allowing same-stage or vertex-only updates.
            if ((destination & RC_dest_pixel) != 0 || C->samp.index >= CTexture::rstVertex)
            {
                R_constant_load& L = C->samp;
                L.index = stage_index;
                L.cls = RC_sampler;
                L.location = samp.slot;
            }
        }
    }

    if (stage->metadata.has_uniform_buffer)
    {
        for (const auto& mc : stage->metadata.uniform_buffer.constants)
        {
            u16 r_type = u16(-1);
            if (mc.matrix_columns == 4 && mc.matrix_rows == 2)
                r_type = RC_2x4;
            else if (mc.matrix_columns == 4 && mc.matrix_rows == 3)
                r_type = RC_3x4;
            else if (mc.matrix_columns == 4 && mc.matrix_rows == 4)
                r_type = RC_4x4;
            else if (mc.matrix_columns == 1 && mc.matrix_rows == 1)
                r_type = RC_1x1;
            else if (mc.matrix_columns == 1 && mc.matrix_rows == 2)
                r_type = RC_1x2;
            else if (mc.matrix_columns == 1 && mc.matrix_rows == 3)
                r_type = RC_1x3;
            else if (mc.matrix_columns == 1 && mc.matrix_rows == 4)
                r_type = RC_1x4;
            else
            {
                Msg("! [sdl][gpu][const]: unsupported uniform '%s' (%ux%u) in '%s'", mc.name.c_str(), mc.matrix_columns,
                    mc.matrix_rows, stage->logical_name.c_str());
                continue;
            }

            const u16 type = mc.is_integer ? RC_int : RC_float;
            const u32 stride = (mc.array_elements > 1)
                                   ? (mc.array_stride ? mc.array_stride : (mc.size / std::max(1u, mc.array_elements)))
                                   : 0u;

            pcstr name = mc.name.c_str();
            auto it = std::lower_bound(table.begin(), table.end(), name, constant_name_less_key);
            if (it == table.end() || safe_strcmp((*it)->name.c_str(), name) != 0)
            {
                ref_constant C = xr_new<R_constant>();
                C->name = name;
                C->destination = destination;
                C->type = type;
                R_constant_load& L = C->get_load(destination);
                L.index = static_cast<u16>(stride);
                L.cls = r_type;
                L.location = mc.offset;
                table.insert(it, std::move(C));
            }
            else
            {
                const ref_constant& C = *it;
                C->destination |= destination;
                VERIFY(C->type == type);
                R_constant_load& L = C->get_load(destination);
                L.index = static_cast<u16>(stride);
                L.cls = r_type;
                L.location = mc.offset;
            }
        }
    }

    VERIFY(std::is_sorted(table.begin(), table.end(), constant_name_less));

    return TRUE;
}

bool VerifyConstantTableFromStages(const SdlGpuCompiledStage& vs_stage, const SdlGpuCompiledStage& ps_stage)
{
    std::unique_ptr<str_container> owned_str_container;
    if (!g_pStringContainer)
    {
        owned_str_container = std::make_unique<str_container>();
        g_pStringContainer = owned_str_container.get();
    }
    struct ScopedStrReset
    {
        bool active{};
        ~ScopedStrReset()
        {
            if (active)
                g_pStringContainer = nullptr;
        }
    } str_reset{owned_str_container != nullptr};

    struct ScopedNullResources
    {
        CResourceManager* saved{nullptr};
        ScopedNullResources() : saved(RImplementation.Resources) { RImplementation.Resources = nullptr; }
        ~ScopedNullResources() { RImplementation.Resources = saved; }
    } res_guard;

    const auto check_sorted = [](const R_constant_table& ct) -> bool
    { return std::is_sorted(ct.table.begin(), ct.table.end(), constant_name_less); };

    // 1. Null stage descriptor returns FALSE cleanly.
    {
        ref_ctable null_ct = xr_new<R_constant_table>();
        if (null_ct->parse(nullptr, RC_dest_vertex) != FALSE || !null_ct->empty())
            return false;
    }

    // 2. Single-stage parse with unsorted samplers and unsorted UBO constants.
    ref_ctable vs_ct = xr_new<R_constant_table>();
    if (!vs_ct->parse(const_cast<SdlGpuCompiledStage*>(&vs_stage), RC_dest_vertex))
        return false;
    if (!check_sorted(*vs_ct))
        return false;

    for (const auto& s : vs_stage.metadata.samplers)
    {
        ref_constant c = vs_ct->get(s.name.c_str());
        if (!c || c->type != RC_sampler || c->destination != RC_dest_sampler ||
            c->samp.index != static_cast<u16>(s.slot + CTexture::rstVertex) || c->samp.location != s.slot)
            return false;
        if (vs_ct->get(shared_str(s.name.c_str())) != c)
            return false;
    }
    for (const auto& u : vs_stage.metadata.uniform_buffer.constants)
    {
        // Unsupported matrix shape (e.g., 2x2) is expected to be skipped.
        const bool supported =
            (u.matrix_columns == 4 && (u.matrix_rows == 2 || u.matrix_rows == 3 || u.matrix_rows == 4)) ||
            (u.matrix_columns == 1 &&
             (u.matrix_rows == 1 || u.matrix_rows == 2 || u.matrix_rows == 3 || u.matrix_rows == 4));
        ref_constant c = vs_ct->get(u.name.c_str());
        if (!supported)
        {
            if (c)
                return false;
            continue;
        }
        if (!c || (c->destination & RC_dest_vertex) == 0 || c->vs.location != u.offset)
            return false;
        if (vs_ct->get(shared_str(u.name.c_str()), c->type) != c)
            return false;
    }
    if (vs_ct->get(nullptr) != nullptr || vs_ct->get("__missing_constant__") != nullptr)
        return false;

    // 3. Pixel stage parse with unsorted samplers and unsorted UBO constants.
    ref_ctable ps_ct = xr_new<R_constant_table>();
    if (!ps_ct->parse(const_cast<SdlGpuCompiledStage*>(&ps_stage), RC_dest_pixel))
        return false;
    if (!check_sorted(*ps_ct))
        return false;

    for (const auto& s : ps_stage.metadata.samplers)
    {
        ref_constant c = ps_ct->get(s.name.c_str());
        if (!c || c->type != RC_sampler || c->destination != RC_dest_sampler || c->samp.index != s.slot ||
            c->samp.location != s.slot)
            return false;
    }

    // 4. Multi-stage parse directly into one R_constant_table, plus merge() equivalence.
    ref_ctable combined_parse = xr_new<R_constant_table>();
    if (!combined_parse->parse(const_cast<SdlGpuCompiledStage*>(&vs_stage), RC_dest_vertex))
        return false;
    if (!combined_parse->parse(const_cast<SdlGpuCompiledStage*>(&ps_stage), RC_dest_pixel))
        return false;
    if (!check_sorted(*combined_parse))
        return false;

    ref_ctable combined_merge = xr_new<R_constant_table>();
    combined_merge->merge(nullptr);
    combined_merge->merge(vs_ct._get());
    combined_merge->merge(ps_ct._get());
    if (!check_sorted(*combined_merge))
        return false;

    if (!combined_parse->equal(*combined_merge))
        return false;

    // 4b. Reverse stage order (PS then VS) must also agree between parse(), merge(), and forward order.
    ref_ctable combined_parse_rev = xr_new<R_constant_table>();
    if (!combined_parse_rev->parse(const_cast<SdlGpuCompiledStage*>(&ps_stage), RC_dest_pixel))
        return false;
    if (!combined_parse_rev->parse(const_cast<SdlGpuCompiledStage*>(&vs_stage), RC_dest_vertex))
        return false;
    if (!check_sorted(*combined_parse_rev))
        return false;

    ref_ctable combined_merge_rev = xr_new<R_constant_table>();
    combined_merge_rev->merge(ps_ct._get());
    combined_merge_rev->merge(vs_ct._get());
    if (!check_sorted(*combined_merge_rev))
        return false;

    if (!combined_parse_rev->equal(*combined_merge_rev) || !combined_parse_rev->equal(*combined_parse))
        return false;

    // 5. Verify shared uniform between VS and PS has both destination bits and distinct offsets,
    //    and shared samplers resolve deterministically to the pixel stage slot.
    for (const auto& vu : vs_stage.metadata.uniform_buffer.constants)
    {
        for (const auto& pu : ps_stage.metadata.uniform_buffer.constants)
        {
            if (vu.name == pu.name)
            {
                ref_constant c = combined_merge->get(vu.name.c_str());
                if (!c || c->destination != (RC_dest_vertex | RC_dest_pixel) || c->vs.location != vu.offset ||
                    c->ps.location != pu.offset)
                    return false;
            }
        }
    }
    for (const auto& vsamp : vs_stage.metadata.samplers)
    {
        for (const auto& psamp : ps_stage.metadata.samplers)
        {
            if (vsamp.name == psamp.name)
            {
                ref_constant c = combined_merge->get(vsamp.name.c_str());
                if (!c || c->destination != RC_dest_sampler || c->samp.index != psamp.slot ||
                    c->samp.location != psamp.slot)
                    return false;
            }
        }
    }

    // 6. Verify merge() handles pre-existing unsorted table and dx9compatibility multi-type entries cleanly.
    ref_ctable dx9_a = xr_new<R_constant_table>();
    ref_ctable dx9_b = xr_new<R_constant_table>();
    dx9_b->dx9compatibility = true;

    ref_constant a_z = xr_new<R_constant>();
    a_z->name = "z_shared";
    a_z->type = RC_float;
    a_z->destination = RC_dest_vertex;
    a_z->vs.location = 16;

    ref_constant a_a = xr_new<R_constant>();
    a_a->name = "a_first";
    a_a->type = RC_float;
    a_a->destination = RC_dest_vertex;
    a_a->vs.location = 0;

    // Deliberately unsorted push_back before merge() to test merge()'s pre-sort guard.
    dx9_a->table.push_back(a_z);
    dx9_a->table.push_back(a_a);

    ref_constant b_z_int = xr_new<R_constant>();
    b_z_int->name = "z_shared";
    b_z_int->type = RC_int;
    b_z_int->destination = RC_dest_pixel;
    b_z_int->ps.location = 32;
    dx9_b->table.push_back(b_z_int);

    dx9_a->merge(dx9_b._get());
    if (!check_sorted(*dx9_a))
        return false;
    ref_constant got_float = dx9_a->get("z_shared", RC_float);
    ref_constant got_int = dx9_a->get("z_shared", RC_int);
    if (!got_float || !got_int || got_float == got_int || got_float->vs.location != 16 || got_int->ps.location != 32)
        return false;

    dx9_a->clear();
    if (!dx9_a->empty())
        return false;

    return true;
}

bool VerifyMultiStageConstantTableMerge(const SdlGpuCompiledStage& initial_vs_stage,
                                        const SdlGpuCompiledStage& vs_stage, const SdlGpuCompiledStage& ps_stage)
{
    std::unique_ptr<str_container> owned_str_container;
    if (!g_pStringContainer)
    {
        owned_str_container = std::make_unique<str_container>();
        g_pStringContainer = owned_str_container.get();
    }
    struct ScopedStrReset
    {
        bool active{};
        ~ScopedStrReset()
        {
            if (active)
                g_pStringContainer = nullptr;
        }
    } str_reset{owned_str_container != nullptr};

    struct ScopedNullResources
    {
        CResourceManager* saved{nullptr};
        ScopedNullResources() : saved(RImplementation.Resources) { RImplementation.Resources = nullptr; }
        ~ScopedNullResources() { RImplementation.Resources = saved; }
    } res_guard;

    const auto check_sorted = [](const R_constant_table& ct) -> bool
    { return std::is_sorted(ct.table.begin(), ct.table.end(), constant_name_less); };

    ref_ctable combined = xr_new<R_constant_table>();
    if (!combined->parse(const_cast<SdlGpuCompiledStage*>(&vs_stage), RC_dest_vertex))
        return false;
    if (!combined->parse(const_cast<SdlGpuCompiledStage*>(&ps_stage), RC_dest_pixel))
        return false;
    if (!check_sorted(*combined))
        return false;

    // Target already contains overlapping constants from VS; merging a combined (RC_dest_vertex | RC_dest_pixel)
    // table must copy per-stage loads without hitting FATAL("invalid enumeration for shader").
    ref_ctable target_from_vs = xr_new<R_constant_table>();
    if (!target_from_vs->parse(const_cast<SdlGpuCompiledStage*>(&initial_vs_stage), RC_dest_vertex))
        return false;
    target_from_vs->merge(combined._get());
    if (!check_sorted(*target_from_vs) || !target_from_vs->equal(*combined))
        return false;

    // Also verify merging combined (RC_dest_vertex | RC_dest_pixel) into a table initialized from PS.
    ref_ctable target_from_ps = xr_new<R_constant_table>();
    if (!target_from_ps->parse(const_cast<SdlGpuCompiledStage*>(&ps_stage), RC_dest_pixel))
        return false;
    target_from_ps->merge(combined._get());
    if (!check_sorted(*target_from_ps) || !target_from_ps->equal(*combined))
        return false;

    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
