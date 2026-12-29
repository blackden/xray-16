include_guard(GLOBAL)

# Pinned SDL3 (M2.4 #26, ROADMAP §2.2): a system/Homebrew SDL3 >= 3.2 is used
# when present; otherwise the pinned upstream release is fetched and built as a
# static library so forge, air15 and CI all get the same SDL3.
#
# Exposes `SDL3::SDL3`. Link it only from L1 `xrPlatform` and legacy L2–L4
# callers still migrating in M3 — never from L0 (core, vfs, math, cdb, materials).

set(XRAY_SDL3_VERSION "3.4.22") # pinned together with URL_HASH below
option(XRAY_SDL3_FORCE_FETCH "Always build the pinned SDL3 instead of a system package" OFF)
option(XRAY_SDL3_SHARED "Build fetched SDL3 as a shared library (libSDL3.so.0)" OFF)

if (NOT XRAY_SDL3_FORCE_FETCH AND NOT XRAY_SDL3_SHARED)
    find_package(SDL3 3.2 QUIET CONFIG COMPONENTS SDL3)
endif()

if (NOT XRAY_SDL3_SHARED AND SDL3_FOUND AND TARGET SDL3::SDL3)
    message(STATUS "SDL3: system package ${SDL3_VERSION}")
    set(XRAY_SDL3_SOURCE "system")
else()
    include(FetchContent)
    if (XRAY_SDL3_SHARED)
        message(STATUS "SDL3: fetching pinned release-${XRAY_SDL3_VERSION} (shared)")
        set(SDL_SHARED ON CACHE BOOL "" FORCE)
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    else()
        message(STATUS "SDL3: system package not found, fetching pinned release-${XRAY_SDL3_VERSION}")
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
        set(SDL_STATIC_PIC ON CACHE BOOL "" FORCE)
    endif()
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)

    # SDL3 hard-fails on Linux when an enabled optional X11 extension has no
    # headers. Turn off only the missing ones (forge lacks Xtst/Xcursor dev
    # packages); CI and full desktops keep every extension.
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(_xray_sdl3_x11_ext
            SDL_X11_XCURSOR    "X11/Xcursor/Xcursor.h"
            SDL_X11_XDBE       "X11/extensions/Xdbe.h"
            SDL_X11_XINPUT     "X11/extensions/XInput2.h"
            SDL_X11_XFIXES     "X11/extensions/Xfixes.h"
            SDL_X11_XSYNC      "X11/extensions/sync.h"
            SDL_X11_XRANDR     "X11/extensions/Xrandr.h"
            SDL_X11_XSCRNSAVER "X11/extensions/scrnsaver.h"
            SDL_X11_XSHAPE     "X11/extensions/shape.h"
            SDL_X11_XTEST      "X11/extensions/XTest.h"
        )
        while (_xray_sdl3_x11_ext)
            list(POP_FRONT _xray_sdl3_x11_ext _opt _hdr)
            if (NOT DEFINED ${_opt})
                find_file(_xray_sdl3_hdr_${_opt} NAMES "${_hdr}")
                if (NOT _xray_sdl3_hdr_${_opt})
                    message(STATUS "SDL3: ${_hdr} not found, ${_opt}=OFF")
                    set(${_opt} OFF CACHE BOOL "Disabled by XRay.SDL3: ${_hdr} not found")
                endif()
            endif()
        endwhile()
    endif()

    set(_xray_sdl3_extra_args "")
    if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.25)
        list(APPEND _xray_sdl3_extra_args SYSTEM) # SDL headers: no project warnings
    endif()
    if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
        list(APPEND _xray_sdl3_extra_args EXCLUDE_FROM_ALL)
    endif()

    # The hash pins the exact tarball; bump both together.
    FetchContent_Declare(SDL3
        URL "https://github.com/libsdl-org/SDL/releases/download/release-${XRAY_SDL3_VERSION}/SDL3-${XRAY_SDL3_VERSION}.tar.gz"
        URL_HASH SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        ${_xray_sdl3_extra_args}
    )
    FetchContent_MakeAvailable(SDL3)

    if (NOT TARGET SDL3::SDL3)
        if (XRAY_SDL3_SHARED)
            if (TARGET SDL3-shared)
                add_library(SDL3::SDL3 ALIAS SDL3-shared)
            elseif (TARGET SDL3::SDL3-shared)
                add_library(SDL3::SDL3 ALIAS SDL3::SDL3-shared)
            else()
                message(FATAL_ERROR "SDL3 FetchContent did not provide SDL3::SDL3 or SDL3-shared")
            endif()
        else()
            if (TARGET SDL3::SDL3-static)
                add_library(SDL3::SDL3 ALIAS SDL3-static)
            else()
                message(FATAL_ERROR "SDL3 FetchContent did not provide SDL3::SDL3 or SDL3::SDL3-static")
            endif()
        endif()
    endif()
    if (XRAY_SDL3_SHARED)
        set(XRAY_SDL3_SOURCE "fetched ${XRAY_SDL3_VERSION} (shared)")
    else()
        set(XRAY_SDL3_SOURCE "fetched ${XRAY_SDL3_VERSION}")
    endif()
endif()

message(STATUS "SDL3 source:           ${XRAY_SDL3_SOURCE}")
