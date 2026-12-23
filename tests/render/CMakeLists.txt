# L2 `render` (M3.3 #35): RenderFrontend + null IRenderBackend lifecycle and the `renderer_null`
# module, plus an xrParticles link check. No GL / SDL / shaders: runs on forge and CI headless.
xr_add_l0_test(render_null SOURCES render_null_test.cpp LIBS xrRenderNull xrParticles LABELS render LAYER l2)
