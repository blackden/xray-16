# L1 `platform` (M2.4 #26): OS window / input / GL context / system services
# behind `IPlatform`, `IWindow`, `IInput`. Backends: `macos`, `linux` (both on
# SDL3), `null` (headless). Depends only on L0 (`xrCore`, `xrMiscMath`) + SDL3.
add_library(xrPlatform STATIC)

target_sources(xrPlatform PRIVATE
    include/platform/AlertFormat.hpp
    include/platform/DisplayMath.hpp
    include/platform/IInput.hpp
    include/platform/InputActions.hpp
    include/platform/InputCodes.hpp
    include/platform/IPlatform.hpp
    include/platform/IWindow.hpp
    include/platform/Platform.hpp
    include/platform/TextInput.hpp

    src/AlertFormat.cpp
    src/DisplayMath.cpp
    src/Platform.cpp
    src/TextInput.cpp
    src/null/NullPlatform.cpp
    src/null/NullPlatform.hpp
    src/sdl/SdlInput.cpp
    src/sdl/SdlInput.hpp
    src/sdl/SdlPlatform.cpp
    src/sdl/SdlPlatform.hpp
    src/sdl/SdlWindow.cpp
    src/sdl/SdlWindow.hpp
)

if (APPLE)
    target_sources(xrPlatform PRIVATE src/macos/SdlPlatformMacOS.cpp)
    # CoreGraphics: display gamma transfer table (SDL3 dropped window gamma ramps).
    target_link_libraries(xrPlatform PRIVATE "-framework CoreGraphics")
else()
    target_sources(xrPlatform PRIVATE src/linux/SdlPlatformLinux.cpp)
endif()

target_include_directories(xrPlatform
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrPlatform
    PUBLIC
    xrCore
    xrMiscMath

    PRIVATE
    SDL3::SDL3
)

target_compile_features(xrPlatform PUBLIC cxx_std_20)

# Header-only view of the platform data headers (InputCodes / InputActions) for L2 modules
# that must not link the SDL backend (`ui_core`).
add_library(xrPlatformHeaders INTERFACE)
target_include_directories(xrPlatformHeaders
    INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_options(xrPlatform PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrPlatform PROPERTIES
    PREFIX ""
)
