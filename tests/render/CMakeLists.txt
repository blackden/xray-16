# L2 `render` (M3.3 #35): RenderFrontend + null IRenderBackend lifecycle and the `renderer_null`
# module, plus an xrParticles link check. No GL / SDL / shaders: runs on forge and CI headless.
xr_add_l0_test(render_null SOURCES render_null_test.cpp LIBS xrRenderNull xrParticles xrCDB xrVfs LABELS render LAYER l2)
# M3.4 #36: viewport colour grading uniforms (#214) and the context-after-wake policy (#168).
xr_add_l0_test(render_color_grading SOURCES render_color_grading_test.cpp LIBS xrRenderNull LABELS render LAYER l2)
