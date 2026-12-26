#include "stdafx.h"
#pragma hdrstop

#include "shared/r_constants.h"

#include <algorithm>

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
class cl_sampler final : public R_constant_setup
{
    void setup(CBackend& /*cmd_list*/, R_constant* /*C*/) override {}
};

cl_sampler binder_sampler;
} // namespace

BOOL R_constant_table::parse(void* _desc, u32 destination)
{
    const auto* stage = static_cast<const SdlGpuCompiledStage*>(_desc);
    if (!stage)
        return FALSE;

    for (const auto& samp : stage->metadata.samplers)
    {
        const u16 stage_index =
            static_cast<u16>(samp.slot + ((destination & RC_dest_pixel) ? 0u : CTexture::rstVertex));

        ref_constant C = get(samp.name.c_str());
        if (!C)
        {
            C = table.emplace_back(xr_new<R_constant>());
            C->name = samp.name.c_str();
            C->destination = RC_dest_sampler;
            C->type = RC_sampler;
            C->handler = &binder_sampler;
            R_constant_load& L = C->samp;
            L.index = stage_index;
            L.cls = RC_sampler;
            L.location = samp.slot;
        }
        else
        {
            R_ASSERT(C->destination == RC_dest_sampler);
            R_ASSERT(C->type == RC_sampler);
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

            ref_constant C = get(mc.name.c_str());
            if (!C)
            {
                C = table.emplace_back(xr_new<R_constant>());
                C->name = mc.name.c_str();
                C->destination = destination;
                C->type = type;
                R_constant_load& L = C->get_load(destination);
                L.index = static_cast<u16>(stride);
                L.cls = r_type;
                L.location = mc.offset;
            }
            else
            {
                C->destination |= destination;
                VERIFY(C->type == type);
                R_constant_load& L = C->get_load(destination);
                L.index = static_cast<u16>(stride);
                L.cls = r_type;
                L.location = mc.offset;
            }
        }
    }

    std::sort(table.begin(), table.end(),
              [](const ref_constant& C1, const ref_constant& C2) { return xr_strcmp(C1->name, C2->name) < 0; });

    return TRUE;
}
} // namespace xray::render::RENDER_NAMESPACE
