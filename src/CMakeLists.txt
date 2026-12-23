add_compile_definitions(
    $<$<CONFIG:ReleaseMasterGold>:MASTER_GOLD>
    $<$<CONFIG:ReleaseMasterGold>:XRAY_EXCEPTIONS=0>
    $<$<NOT:$<CONFIG:ReleaseMasterGold>>:XRAY_EXCEPTIONS=1>
)

add_compile_options(${XRAY_ENABLE_WARNINGS})

add_subdirectory(math)
add_subdirectory(core)
add_subdirectory(vfs)
add_subdirectory(materials)
add_subdirectory(cdb)
add_subdirectory(platform) # L1: after L0, before L2..L4
add_subdirectory(audio) # L2: target xrSound (alias xrAudio)
add_subdirectory(utils)
add_subdirectory(render) # L2 render: particles, frontend, backend_null, backend_opengl (M3.3 #35)
add_subdirectory(Layers)
add_subdirectory(xr_3da)
add_subdirectory(xrAICore)
add_subdirectory(ui_core)
add_subdirectory(xrEngine)
add_subdirectory(xrGame)
add_subdirectory(xrNetServer)
add_subdirectory(physics) # L2: target xrPhysics (M3.5 #37)
add_subdirectory(scripting)
add_subdirectory(devtools) # L2: xrDevTools (ImGui dev tools), xrCompress / xrUnpack (M3.6 #38)
