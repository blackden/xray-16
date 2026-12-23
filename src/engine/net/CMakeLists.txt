# L3 `engine/net` (M3.7 #39): in-process single-player loopback client/server (`xrNetServer`).
# Public headers stay in `../include/xrNetServer/` (the `engine` public include tree);
# private sources live in `src/`. No root `src/` include.
add_library(xrNetServer STATIC)

target_sources(xrNetServer PRIVATE
    # Public: transitional legacy API (L4 includes `xrNetServer/*`)
    ../include/xrNetServer/NET_Common.h
    ../include/xrNetServer/NET_Messages.h
    ../include/xrNetServer/NET_PlayersMonitor.h
    ../include/xrNetServer/NET_Shared.h
    ../include/xrNetServer/empty/NET_Client.h
    ../include/xrNetServer/empty/NET_Server.h

    # Implementation
    src/NET_Common.cpp
    src/empty/NET_Client.cpp
    src/empty/NET_Server.cpp
    src/stdafx.cpp
    src/stdafx.h
)

target_include_directories(xrNetServer
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrNetServer
    PRIVATE
    xrCore
    xrVfs
)

target_compile_features(xrNetServer PUBLIC cxx_std_20)

target_compile_options(xrNetServer PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrNetServer PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrNetServer
    PRIVATE
    src/stdafx.h
)
