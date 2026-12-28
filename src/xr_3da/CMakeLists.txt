add_executable(xr_3da)

target_sources(xr_3da PRIVATE
    entry_point.cpp
    stdafx.h

    resource.h
    resource.rc

    splash_oxr.bmp
    stalker_cop.ico
    stalker_cs.ico
    stalker_soc.ico
)

set_property(
    DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    PROPERTY
    VS_STARTUP_PROJECT xr_3da
)

target_compile_features(xr_3da PRIVATE cxx_std_20)

target_compile_options(xr_3da PRIVATE -Wall -Wextra -Werror)

target_link_libraries(xr_3da
    PRIVATE
    xrCore
    xrVfs
    xrEngine
    xrRender_SDLGPU
    xrRenderNull # `renderer_null` for `-platform null -nogame` (M3.7 #39)
    xrGame
)

if (APPLE)
    target_link_options(xr_3da PRIVATE
        "$<$<CONFIG:Release,RelWithDebInfo,ReleaseMasterGold>:-Wl,-object_path_lto,${CMAKE_CURRENT_BINARY_DIR}/xr_3da_lto>"
    )
endif()

set_target_properties(xr_3da PROPERTIES
    PREFIX ""
)

install(TARGETS xr_3da RUNTIME
    DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
