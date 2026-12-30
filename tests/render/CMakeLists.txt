# L2 `render` (M3.3 #35): RenderFrontend + null IRenderBackend lifecycle and the `renderer_null`
# module, plus an xrParticles link check. No GL / SDL / shaders: runs on forge and CI headless.
xr_add_l0_test(render_null SOURCES render_null_test.cpp LIBS xrRenderNull xrParticles xrCDB xrVfs LABELS render LAYER l2)
# M3.4 #36: viewport colour grading uniforms (#214) and the context-after-wake policy (#168).
xr_add_l0_test(render_color_grading SOURCES render_color_grading_test.cpp LIBS xrRenderNull LABELS render LAYER l2)
# M5.A-2 #98: xrShaderCompiler (glslang + SPIRV-Cross), variants.ltx, reflection, MSL 2.4, .xsgc cache.
xr_add_l0_test(shader_compiler_unit_test SOURCES shader_compiler_unit_test.cpp LIBS xrShaderCompiler xrVfs xrCore LABELS render LAYER l2)
# M5.A-4 #100: unified res/gamedata/shaders/gpu corpus parity, variants.ltx resolution, SPIR-V/MSL matrix.
xr_add_l0_test(shader_corpus_parity_test SOURCES shader_corpus_parity_test.cpp LIBS xrShaderCompiler xrVfs xrCore LABELS render LAYER l2)
# M5.A-6 #102: backend_sdl_gpu device, shader/PSO cache, D24S8 fallback, and headless Lavapipe draw + readback.
xr_add_l0_test(sdl_gpu_offscreen_test SOURCES sdl_gpu_offscreen_test.cpp sdl_gpu_test_stubs.cpp LIBS xrRender_SDLGPU xrShaderCompiler xrRenderFrontend xrCDB xrCore xrVfs xrMiscMath SDL3::SDL3 LABELS render LAYER l2)
xr_add_l0_test(shader_ab_oracle_test SOURCES shader_ab_oracle_test.cpp sdl_gpu_test_stubs.cpp LIBS xrRender_SDLGPU xrShaderCompiler xrRenderFrontend xrCDB xrCore xrVfs xrMiscMath SDL3::SDL3 LABELS render LAYER l2)
# Wave 3 (#173): parallel DDS deferred upload, multi-chunk upload batching, shader cache timings, parallel model prefetch.
xr_add_l0_test(render_load_accel SOURCES render_load_accel_test.cpp sdl_gpu_test_stubs.cpp LIBS xrRender_SDLGPU xrShaderCompiler xrRenderFrontend xrCDB xrCore xrVfs xrMiscMath SDL3::SDL3 LABELS render LAYER l2)
# Regression test: R_constant_table::parse / get / merge sorted-table invariant under _GLIBCXX_DEBUG.
xr_add_l0_test(sdl_gpu_constants_test SOURCES sdl_gpu_constants_test.cpp sdl_gpu_test_stubs.cpp LIBS xrRender_SDLGPU xrShaderCompiler xrRenderFrontend xrCDB xrCore xrVfs xrMiscMath SDL3::SDL3 LABELS render LAYER l2)
# Wave B2-L2 regression test: NaN-safe sort comparators, pointer std::less, member-init destructors.
xr_add_l0_test(l2_audit_test SOURCES l2_audit_test.cpp sdl_gpu_test_stubs.cpp LIBS xrRender_SDLGPU xrShaderCompiler xrRenderFrontend xrCDB xrCore xrVfs xrMiscMath SDL3::SDL3 LABELS render LAYER l2)
