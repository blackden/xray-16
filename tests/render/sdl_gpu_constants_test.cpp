// CTest `sdl_gpu_constants_test` (L2 `render`):
// 1-to-1 regression test for R_constant_table::parse / get / merge sorted-table invariant
// under `_GLIBCXX_DEBUG` (`__glibcxx_requires_partitioned_lower` in `std::lower_bound`) and ASan+UBSan.

#include "common/xr_test.hpp"

#include "render/backend_sdl_gpu/SdlGpuShaderCache.hpp"
#include "render/shader_compiler/ShaderCompiler.hpp"

namespace xray::render::render_sdlgpu
{
// Defined in src/render/backend_sdl_gpu/SdlGpuConstants.cpp (shared/r_constants.h is PRIVATE to xrRender_SDLGPU).
[[nodiscard]] bool VerifyConstantTableFromStages(const SdlGpuCompiledStage& vs_stage,
                                                 const SdlGpuCompiledStage& ps_stage);
[[nodiscard]] bool VerifyMultiStageConstantTableMerge(const SdlGpuCompiledStage& initial_vs_stage,
                                                      const SdlGpuCompiledStage& vs_stage,
                                                      const SdlGpuCompiledStage& ps_stage);
} // namespace xray::render::render_sdlgpu

namespace
{
using xray::render::SdlGpuCompiledStage;
using xray::render::shader_compiler::ReflectedConstant;
using xray::render::shader_compiler::ReflectedSampler;
using xray::render::shader_compiler::ReflectedTextureType;
using xray::render::shader_compiler::ShaderStage;
using xray::render::shader_compiler::TargetFormat;

void test_unsorted_samplers_and_uniforms_keep_sorted_invariant()
{
    SdlGpuCompiledStage vs_stage;
    vs_stage.logical_name = "test_vs";
    vs_stage.metadata.format = TargetFormat::SPIRV;
    vs_stage.metadata.stage = ShaderStage::Vertex;
    vs_stage.metadata.has_uniform_buffer = true;
    vs_stage.metadata.samplers = {
        ReflectedSampler{"s_vs_zebra", 2, 0, ReflectedTextureType::Texture2D, false},
        ReflectedSampler{"s_vs_alpha", 0, 0, ReflectedTextureType::Texture2D, false},
        ReflectedSampler{"s_vs_middle", 1, 0, ReflectedTextureType::Texture2D, false},
        ReflectedSampler{"s_vs_beta", 3, 0, ReflectedTextureType::TextureCube, false},
        ReflectedSampler{"s_vs_alpha", 0, 0, ReflectedTextureType::Texture2D, false},
    };
    vs_stage.metadata.uniform_buffer.constants = {
        ReflectedConstant{"u_zeta", 0, 64, 1, 0, 4, 4, 16, false, false},
        ReflectedConstant{"u_alpha", 64, 16, 1, 0, 1, 4, 0, false, false},
        ReflectedConstant{"u_shared", 80, 16, 1, 0, 1, 4, 0, false, false},
        ReflectedConstant{"u_beta", 96, 48, 1, 0, 4, 3, 16, false, false},
        ReflectedConstant{"u_gamma", 144, 32, 1, 0, 4, 2, 16, false, false},
        ReflectedConstant{"u_int_flag", 176, 4, 1, 0, 1, 1, 0, false, true},
        ReflectedConstant{"u_arr", 192, 64, 4, 16, 1, 4, 0, false, false},
        ReflectedConstant{"u_delta_vec2", 256, 8, 1, 0, 1, 2, 0, false, false},
        ReflectedConstant{"u_epsilon_vec3", 272, 12, 1, 0, 1, 3, 0, false, false},
        ReflectedConstant{"u_bad_2x2", 288, 16, 1, 0, 2, 2, 8, false, false},
    };

    SdlGpuCompiledStage ps_stage;
    ps_stage.logical_name = "test_ps";
    ps_stage.metadata.format = TargetFormat::SPIRV;
    ps_stage.metadata.stage = ShaderStage::Pixel;
    ps_stage.metadata.has_uniform_buffer = true;
    ps_stage.metadata.samplers = {
        ReflectedSampler{"s_ps_omega", 3, 0, ReflectedTextureType::Texture2D, false},
        ReflectedSampler{"s_ps_gamma", 1, 0, ReflectedTextureType::Texture2D, true},
        ReflectedSampler{"s_ps_delta", 0, 0, ReflectedTextureType::Texture2D, false},
        ReflectedSampler{"s_ps_aardvark", 2, 0, ReflectedTextureType::Texture3D, false},
    };
    ps_stage.metadata.uniform_buffer.constants = {
        ReflectedConstant{"u_psi", 0, 16, 1, 0, 1, 4, 0, false, false},
        ReflectedConstant{"u_shared", 16, 16, 1, 0, 1, 4, 0, false, false},
        ReflectedConstant{"u_aardvark", 32, 64, 1, 0, 4, 4, 16, false, false},
        ReflectedConstant{"u_chi", 96, 4, 1, 0, 1, 1, 0, false, false},
    };

    CHECK(xray::render::render_sdlgpu::VerifyConstantTableFromStages(vs_stage, ps_stage));
}

void test_shared_sampler_parse_vs_merge_parity()
{
    SdlGpuCompiledStage vs_stage;
    vs_stage.logical_name = "shared_sampler_vs";
    vs_stage.metadata.format = TargetFormat::SPIRV;
    vs_stage.metadata.stage = ShaderStage::Vertex;
    vs_stage.metadata.samplers = {
        ReflectedSampler{"s_shared", 0, 0, ReflectedTextureType::Texture2D, false},
    };

    SdlGpuCompiledStage ps_stage;
    ps_stage.logical_name = "shared_sampler_ps";
    ps_stage.metadata.format = TargetFormat::SPIRV;
    ps_stage.metadata.stage = ShaderStage::Pixel;
    ps_stage.metadata.samplers = {
        ReflectedSampler{"s_shared", 0, 0, ReflectedTextureType::Texture2D, false},
    };

    CHECK(xray::render::render_sdlgpu::VerifyConstantTableFromStages(vs_stage, ps_stage));
}

void test_merge_multistage_combined_table()
{
    SdlGpuCompiledStage initial_vs_stage;
    initial_vs_stage.logical_name = "multistage_initial_vs";
    initial_vs_stage.metadata.format = TargetFormat::SPIRV;
    initial_vs_stage.metadata.stage = ShaderStage::Vertex;
    initial_vs_stage.metadata.has_uniform_buffer = true;
    initial_vs_stage.metadata.samplers = {
        ReflectedSampler{"s_shared", 2, 0, ReflectedTextureType::Texture2D, false},
    };
    initial_vs_stage.metadata.uniform_buffer.constants = {
        ReflectedConstant{"u_shared", 64, 16, 1, 0, 1, 4, 0, false, false},
    };

    SdlGpuCompiledStage vs_stage;
    vs_stage.logical_name = "multistage_vs";
    vs_stage.metadata.format = TargetFormat::SPIRV;
    vs_stage.metadata.stage = ShaderStage::Vertex;
    vs_stage.metadata.has_uniform_buffer = true;
    vs_stage.metadata.samplers = {
        ReflectedSampler{"s_shared", 0, 0, ReflectedTextureType::Texture2D, false},
        ReflectedSampler{"s_vs_only", 1, 0, ReflectedTextureType::Texture2D, false},
    };
    vs_stage.metadata.uniform_buffer.constants = {
        ReflectedConstant{"u_shared", 80, 16, 1, 0, 1, 4, 0, false, false},
        ReflectedConstant{"u_vs_only", 16, 64, 1, 0, 4, 4, 16, false, false},
    };

    SdlGpuCompiledStage ps_stage;
    ps_stage.logical_name = "multistage_ps";
    ps_stage.metadata.format = TargetFormat::SPIRV;
    ps_stage.metadata.stage = ShaderStage::Pixel;
    ps_stage.metadata.has_uniform_buffer = true;
    ps_stage.metadata.samplers = {
        ReflectedSampler{"s_shared", 3, 0, ReflectedTextureType::Texture2D, false},
        ReflectedSampler{"s_ps_only", 0, 0, ReflectedTextureType::Texture2D, false},
    };
    ps_stage.metadata.uniform_buffer.constants = {
        ReflectedConstant{"u_shared", 32, 16, 1, 0, 1, 4, 0, false, false},
        ReflectedConstant{"u_ps_only", 48, 16, 1, 0, 1, 4, 0, false, false},
    };

    CHECK(xray::render::render_sdlgpu::VerifyMultiStageConstantTableMerge(initial_vs_stage, vs_stage, ps_stage));
}
} // namespace

int main()
{
    test_unsorted_samplers_and_uniforms_keep_sorted_invariant();
    test_shared_sampler_parse_vs_merge_parity();
    test_merge_multistage_combined_table();
    return xr_test::finish("sdl_gpu_constants_test");
}
