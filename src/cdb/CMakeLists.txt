add_library(xrCDB STATIC)

target_sources_grouped(
    TARGET xrCDB
    NAME "Kernel"
    FILES
    include/cdb/Frustum.h
    include/cdb/Intersect.hpp
    include/cdb/xrCDB.h
    src/Frustum.cpp
    src/xrCDB.cpp
    src/xrCDB_box.cpp
    src/xrCDB_Collector.cpp
    src/xrCDB_frustum.cpp
    src/xrCDB_ray.cpp
)

target_sources_grouped(
    TARGET xrCDB
    NAME "Spatial"
    FILES
    include/cdb/ICollisionForm.h
    include/cdb/ISpatial.h
    include/cdb/xr_area.h
    include/cdb/xr_collide_defs.h
    include/cdb/xrXRC.h
    src/ISpatial.cpp
    src/ISpatial_q_box.cpp
    src/ISpatial_q_frustum.cpp
    src/ISpatial_q_ray.cpp
    src/ISpatial_verify.cpp
    src/xr_area.cpp
    src/xr_area_query.cpp
    src/xr_area_raypick.cpp
    src/xrXRC.cpp
)

target_sources_grouped(
    TARGET xrCDB
    NAME "PCH"
    FILES
    src/StdAfx.cpp
    src/stdafx.h
)

target_include_directories(xrCDB
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${XRAY_SOURCE_DIR}/Externals"
)

target_link_libraries(xrCDB
    PUBLIC
    xrMiscMath
    xrCore
    xrVfs

    PRIVATE
    xrOPCODE
)

target_compile_features(xrCDB PUBLIC cxx_std_20)

target_compile_options(xrCDB PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrCDB PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrCDB
    PRIVATE
    src/stdafx.h
)
