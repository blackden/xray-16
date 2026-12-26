# L2 `render` (M3.3 #35, ADR-0003): RenderFrontend + IRenderBackend.
#
#   include/render/          canonical contracts (IRenderFrontend, IRenderBackend, RenderTypes, ...)
#   include/Include/xrRender legacy render interface headers for L3/L4 (until M4.1)
#   particles/               xrParticles      — particle simulation, L0 only
#   frontend/                xrRenderFrontend — engine-free scene/frame orchestration
#   backend_null/            xrRenderNull     — headless IRenderBackend (tests, CI, smoke)
#   backend_opengl/          xrRender_GL      — OpenGL 4.1 backend (renderer_r3), legacy until #36
#   shader_compiler/         xrShaderCompiler — #version 450 GLSL -> SPIR-V / MSL 2.4 + .xsgc cache
add_subdirectory(particles)
add_subdirectory(frontend)
add_subdirectory(backend_null)
add_subdirectory(backend_opengl)
add_subdirectory(shader_compiler)
