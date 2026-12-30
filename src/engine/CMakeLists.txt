# L3 `engine` (M3.7 #39): application lifecycle, main loop, event bus (`CEventAPI`),
# scheduler, console, environment, `EngineContext` / `EngineRuntime` (zero L0–L3 globals),
# and `net/` (`xrNetServer`). Public headers live in `include/` (`xrEngine/*`, `xrNetServer/*`);
# private implementation lives in `src/` and `net/src/`. No root `src/` include.
add_subdirectory(net)

add_library(xrEngine STATIC)

target_sources(xrEngine PRIVATE
    # Public: service & runtime contracts
    include/xrEngine/EngineContext.hpp
    include/xrEngine/EngineRuntime.hpp
    include/xrEngine/GameModule.hpp

    # Public: L3 interfaces & transitional headers (`xrEngine/*`)
    include/xrEngine/CameraBase.h
    include/xrEngine/CameraDefs.h
    include/xrEngine/CameraManager.h
    include/xrEngine/CustomHUD.h
    include/xrEngine/DevToolsHost.h
    include/xrEngine/Effector.h
    include/xrEngine/EffectorPP.h
    include/xrEngine/Engine.h
    include/xrEngine/EngineAPI.h
    include/xrEngine/EnnumerateVertices.h
    include/xrEngine/Environment.h
    include/xrEngine/EventAPI.h
    include/xrEngine/FDemoPlay.h
    include/xrEngine/FDemoRecord.h
    include/xrEngine/Feel_Sound.h
    include/xrEngine/Feel_Touch.h
    include/xrEngine/Feel_Vision.h
    include/xrEngine/GameFont.h
    include/xrEngine/GameTypeIds.h
    include/xrEngine/ICollidable.h
    include/xrEngine/IGameFont.hpp
    include/xrEngine/IGame_Level.h
    include/xrEngine/IGame_ObjectPool.h
    include/xrEngine/IGame_Persistent.h
    include/xrEngine/IInputReceiver.h
    include/xrEngine/ILoadingScreen.h
    include/xrEngine/IObjectPhysicsCollision.h
    include/xrEngine/IPHdebug.h
    include/xrEngine/IPerformanceAlert.hpp
    include/xrEngine/IPhysicsGeometry.h
    include/xrEngine/IPhysicsShell.h
    include/xrEngine/IRenderable.h
    include/xrEngine/ISheduled.h
    include/xrEngine/LightAnimLibrary.h
    include/xrEngine/LoadStats.hpp
    include/xrEngine/ObjectAnimator.h
    include/xrEngine/ObjectDump.h
    include/xrEngine/ObjectSpaceDefs.hpp
    include/xrEngine/PS_instance.h
    include/xrEngine/PerformanceAlert.hpp
    include/xrEngine/Rain.h
    include/xrEngine/Render.h
    include/xrEngine/SdlEventStorm.hpp
    include/xrEngine/ShadersExternalData.h
    include/xrEngine/StatGraph.h
    include/xrEngine/Stats.h
    include/xrEngine/StringTable/StringTable.h
    include/xrEngine/WaveForm.h
    include/xrEngine/XR_IOConsole.h
    include/xrEngine/cf_dynamic_mesh.h
    include/xrEngine/defines.h
    include/xrEngine/device.h
    include/xrEngine/mp_logging.h
    include/xrEngine/profiler.h
    include/xrEngine/profiler_inline.h
    include/xrEngine/pure.h
    include/xrEngine/pure_relcase.h
    include/xrEngine/x_ray.h
    include/xrEngine/xrSheduler.h
    include/xrEngine/xr_collide_form.h
    include/xrEngine/xr_input.h
    include/xrEngine/xr_ioc_cmd.h
    include/xrEngine/xr_level_controller.h
    include/xrEngine/xr_object.h
    include/xrEngine/xr_object_list.h

    # Implementation
    src/CameraBase.cpp
    src/CameraManager.cpp
    src/CustomHUD.cpp
    src/DevToolsHost.cpp
    src/Device_Initialize.cpp
    src/Device_create.cpp
    src/Device_destroy.cpp
    src/Device_mode.cpp
    src/Device_overdraw.cpp
    src/Effector.cpp
    src/EffectorPP.cpp
    src/Engine.cpp
    src/EngineAPI.cpp
    src/EngineRuntime.cpp
    src/Environment.cpp
    src/Environment_editor.cpp
    src/Environment_misc.cpp
    src/Environment_render.cpp
    src/EventAPI.cpp
    src/FDemoPlay.cpp
    src/FDemoRecord.cpp
    src/Feel_Touch.cpp
    src/Feel_Vision.cpp
    src/GameFont.cpp
    src/ICollidable.cpp
    src/IGame_Level.cpp
    src/IGame_Level_check_textures.cpp
    src/IGame_ObjectPool.cpp
    src/IGame_Persistent.cpp
    src/IInputReceiver.cpp
    src/IRenderable.cpp
    src/ISheduled.cpp
    src/LightAnimLibrary.cpp
    src/ObjectAnimator.cpp
    src/ObjectDump.cpp
    src/PS_instance.cpp
    src/PerformanceAlert.cpp
    src/PhysicsHost.cpp
    src/PhysicsHost.h
    src/Rain.cpp
    src/Render.cpp
    src/RenderEngineHost.cpp
    src/RenderEngineHost.h
    src/SdlEventStorm.cpp
    src/StatGraph.cpp
    src/Stats.cpp
    src/StringTable/StringTable.cpp
    src/UIHost.cpp
    src/UIHost.h
    src/XR_IOConsole.cpp
    src/XR_IOConsole_callback.cpp
    src/XR_IOConsole_control.cpp
    src/XR_IOConsole_get.cpp
    src/XR_IOConsole_script.cpp
    src/cf_dynamic_mesh.cpp
    src/defines.cpp
    src/device.cpp
    src/edit_actions.cpp
    src/edit_actions.h
    src/embedded_resources_management.h
    src/key_binding_registrator_script.cpp
    src/line_edit_control.cpp
    src/line_edit_control.h
    src/perlin.cpp
    src/perlin.h
    src/phdebug.cpp
    src/profiler.cpp
    src/pure.cpp
    src/pure_relcase.cpp
    src/stdafx.cpp
    src/stdafx.h
    src/thunderbolt.cpp
    src/thunderbolt.h
    src/x_ray.cpp
    src/xrHemisphere.cpp
    src/xrHemisphere.h
    src/xrSheduler.cpp
    src/xrTheora_Stream.cpp
    src/xrTheora_Stream.h
    src/xrTheora_Surface.cpp
    src/xrTheora_Surface.h
    src/xr_collide_form.cpp
    src/xr_efflensflare.cpp
    src/xr_efflensflare.h
    src/xr_input.cpp
    src/xr_ioc_cmd.cpp
    src/xr_level_controller.cpp
    src/xr_object_list.cpp

    ClientServer.txt
    "Effects description.txt"
    features.txt
    TODO.txt
)

target_include_directories(xrEngine
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    # L2 render contracts + legacy Include/xrRender (M3.3 #35). PUBLIC: Engine.h/Render.h
    # include them, so every target that reads xrEngine headers needs it.
    "${XRAY_SOURCE_DIR}/src/render/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include/xrEngine"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${XRAY_SOURCE_DIR}/Externals/imgui"
)

target_link_libraries(xrEngine
    PUBLIC
    xrMiscMath
    xrCDB
    xrVfs
    # L1 platform + SDL3 (legacy SDL callers in L2–L4 reach SDL3 through xrEngine until M3).
    xrPlatform
    SDL3::SDL3
    # L2 audio: PUBLIC so targets that include xrEngine headers (Engine.h → audio/IAudio.hpp,
    # xrSound/Sound.h) get `src/audio/include` until they link the service themselves.
    xrSound
    # L2 ui_core: PUBLIC so targets that include xrEngine headers (GameFont.h → IGameFont.hpp →
    # ui_core/IUIFont.hpp) get `src/ui_core/include`; CEngine installs the host (M3.5 #37, UIHost.cpp).
    xrUICore

    PRIVATE
    xrPhysics # L2 physics: CEngine installs the host services (M3.5 #37, PhysicsHost.cpp)
    xrRenderFrontend # CEngine owns the IRenderFrontend and ticks it per frame (M3.3 #35)
    xrMaterialSystem
    xrCore
    xrScriptEngine
    xrNetServer
    xrImGui
    xrDevTools # L2 devtools service, owned by DevToolsHost (M3.6 #38)
    OpenAL::OpenAL
    Ogg::Ogg
    Theora::Theora
)

target_compile_features(xrEngine PUBLIC cxx_std_20)

target_compile_options(xrEngine PRIVATE -Wall -Wextra -Werror)

target_compile_definitions(xrEngine
    PRIVATE
    PURE_DYNAMIC_CAST
)

set_target_properties(xrEngine PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrEngine
    PRIVATE
    src/stdafx.h
)
