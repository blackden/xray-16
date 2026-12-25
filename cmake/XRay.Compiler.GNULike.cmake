include_guard()

if (APPLE)
    if (NOT CMAKE_OSX_DEPLOYMENT_TARGET)
        if (NOT "$ENV{MACOSX_DEPLOYMENT_TARGET}" STREQUAL "")
            set(CMAKE_OSX_DEPLOYMENT_TARGET "$ENV{MACOSX_DEPLOYMENT_TARGET}")
        else()
            # CMAKE_SYSTEM_VERSION on macOS is the Darwin kernel version (e.g. 25.5.0
            # on macOS 26.5), which Apple Clang rejects as a deployment target.
            # Ask sw_vers for the real macOS version and keep major.minor.
            execute_process(
                COMMAND sw_vers -productVersion
                OUTPUT_VARIABLE XRAY_MACOS_PRODUCT_VERSION
                OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE XRAY_SW_VERS_RESULT
                ERROR_QUIET
            )
            if (XRAY_SW_VERS_RESULT EQUAL 0 AND XRAY_MACOS_PRODUCT_VERSION MATCHES "^([0-9]+)(\\.([0-9]+))?")
                if ("${CMAKE_MATCH_3}" STREQUAL "")
                    set(CMAKE_OSX_DEPLOYMENT_TARGET "${CMAKE_MATCH_1}.0")
                else()
                    set(CMAKE_OSX_DEPLOYMENT_TARGET "${CMAKE_MATCH_1}.${CMAKE_MATCH_3}")
                endif()
                message(NOTICE "CMAKE_OSX_DEPLOYMENT_TARGET is not set, defaulting it to host macOS version: ${CMAKE_OSX_DEPLOYMENT_TARGET}")
            else()
                message(NOTICE "CMAKE_OSX_DEPLOYMENT_TARGET is not set and sw_vers failed; leaving it unset (SDK default)")
            endif()
        endif()
    endif()
    message(STATUS "CMAKE_OSX_DEPLOYMENT_TARGET: ${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()

# Redirecting the default installation path /usr/local to /usr no need to use -DCMAKE_INSTALL_PREFIX =/usr
if (CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "/usr")
endif()

include(GNUInstallDirs)

if (DISABLE_PORTABLE_MODE)
    add_compile_definitions(DISABLE_PORTABLE_MODE)
endif()

set(CMAKE_BUILD_RPATH_USE_ORIGIN TRUE)
set(CMAKE_MACOSX_RPATH TRUE)

find_program(CCACHE_FOUND ccache)
if (CCACHE_FOUND)
    set_property(GLOBAL PROPERTY RULE_LAUNCH_COMPILE ccache)
    set_property(GLOBAL PROPERTY RULE_LAUNCH_LINK ccache)
    set(ENV{CCACHE_SLOPPINESS} pch_defines,time_macros)
endif ()

if (CMAKE_CXX_COMPILER_ID MATCHES "GNU")
    if (CMAKE_CXX_COMPILER_VERSION VERSION_LESS 8.0)
        message(FATAL_ERROR "Building with a gcc version less than 8.0 is not supported.")
    endif()
elseif (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(
        -Wno-unused-command-line-argument
        -Wno-inconsistent-missing-override
    )
endif()

if (CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT XRAY_USE_DEFAULT_CXX_LIB)
    if (NOT XRAY_CXX_LIB)
        include(CheckCXXCompilerFlag)
        CHECK_CXX_COMPILER_FLAG("-stdlib=libc++" LIBCPP_AVAILABLE)
        CHECK_CXX_COMPILER_FLAG("-stdlib=libstdc++" LIBSTDCPP_AVAILABLE)

        if (LIBCPP_AVAILABLE)
            set(XRAY_CXX_LIB "libc++" CACHE STRING "" FORCE)
        elseif (LIBSTDCPP_AVAILABLE)
            set(XRAY_CXX_LIB "libstdc++" CACHE STRING "" FORCE)
        else()
            message("Neither libstdc++ nor libc++ are available. Hopefully, system has another custom stdlib?")
        endif()
    endif()

    if (XRAY_CXX_LIB STREQUAL "libstdc++")
        add_compile_options(-stdlib=libstdc++)
        add_link_options(-stdlib=libstdc++)
    elseif (XRAY_CXX_LIB STREQUAL "libc++")
        add_compile_options(-stdlib=libc++)
        add_link_options(-stdlib=libc++)
        add_compile_options(-lc++abi)
        add_link_options(-lc++abi)
    endif()
endif()

add_compile_options(-Wno-attributes)
# Canary on functions with local arrays / address-taken locals (#64): catches
# overruns of fixed `string_path`/`string512` buffers at return instead of silent corruption.
add_compile_options(-fstack-protector-strong)
if (APPLE)
    add_compile_options(-Wl,-undefined,error)
else()
    add_compile_options(-Wl,--no-undefined)
endif()

option(XRAY_USE_UBSAN_OPT "Use UBSan under -O2" OFF)
option(XRAY_USE_TSAN "Use ThreadSanitizer" OFF)
option(XRAY_USE_FUZZER "Use libFuzzer + ASan + UBSan" OFF)

# TODO test
if (XRAY_USE_ASAN)
    add_compile_definitions(XRAY_USE_ASAN=1)
    add_compile_options(
        -fsanitize=address
        -fsanitize=leak
        -fsanitize=undefined
        -fno-omit-frame-pointer
        -fno-optimize-sibling-calls
        -fno-sanitize=vptr
    )

    add_link_options(
        $<$<CXX_COMPILER_ID:Clang>:-shared-libasan>
        -fsanitize=address
        -fsanitize=leak
        -fsanitize=undefined
    )
endif()

if (XRAY_USE_UBSAN_OPT)
    add_compile_definitions(XRAY_USE_UBSAN_OPT=1)
    add_compile_options(
        -fsanitize=undefined
        -fno-sanitize-recover=undefined
        -fno-omit-frame-pointer
        -fno-sanitize=vptr
    )

    add_link_options(
        -fsanitize=undefined
        -fno-sanitize-recover=undefined
    )
endif()

if (XRAY_USE_TSAN)
    add_compile_definitions(XRAY_USE_TSAN=1)
    add_compile_options(
        -fsanitize=thread
        -fno-omit-frame-pointer
    )

    add_link_options(
        -fsanitize=thread
    )
endif()

if (XRAY_USE_FUZZER)
    add_compile_definitions(XRAY_USE_FUZZER=1)
    add_compile_options(
        -O1
        -g
        -fsanitize=fuzzer-no-link,address,undefined
        -fno-omit-frame-pointer
        -fno-sanitize=vptr
    )

    add_link_options(
        -fsanitize=address,undefined
    )
endif()

if (CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64" OR CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64")
    set(PROJECT_PLATFORM_ARM64 TRUE)
endif()

if (NOT PROJECT_PLATFORM_ARM64)
    add_compile_options(
        -mfpmath=sse
        -msse3
    )
endif()

if (XRAY_LINKER)
    add_link_options(-fuse-ld=${XRAY_LINKER})
endif()

if (CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_compile_options(-Og)
endif()

include(XRay.SDL3) # SDL3::SDL3: system >= 3.2 or pinned FetchContent fallback
find_package(OpenAL REQUIRED)
find_package(JPEG)
find_package(Ogg REQUIRED)
find_package(Vorbis REQUIRED)
find_package(Theora REQUIRED)
find_package(LZO REQUIRED)
find_package(mimalloc NAMES mimalloc2 mimalloc2.0 mimalloc)

# Memory allocator option (ASan/LSan/UBSan-opt/TSan/Fuzzer conflicts with mimalloc's custom heap hooks)
if (XRAY_USE_ASAN OR XRAY_USE_UBSAN_OPT OR XRAY_USE_TSAN OR XRAY_USE_FUZZER)
    if (DEFINED MEMORY_ALLOCATOR AND NOT MEMORY_ALLOCATOR STREQUAL "standard")
        message(STATUS "Sanitizer enabled: forcing MEMORY_ALLOCATOR=standard (was '${MEMORY_ALLOCATOR}')")
    endif()
    set(MEMORY_ALLOCATOR "standard" CACHE STRING "Use specific memory allocator (mimalloc/standard)" FORCE)
elseif (mimalloc_FOUND)
    set(MEMORY_ALLOCATOR "mimalloc" CACHE STRING "Use specific memory allocator (mimalloc/standard)")
else()
    set(MEMORY_ALLOCATOR "standard" CACHE STRING "Use specific memory allocator (mimalloc/standard)")
endif()
set_property(CACHE MEMORY_ALLOCATOR PROPERTY STRINGS "mimalloc" "standard")

if (MEMORY_ALLOCATOR STREQUAL "mimalloc" AND NOT mimalloc_FOUND)
    message(FATAL_ERROR "mimalloc allocator requested but not found. Please, install mimalloc package or select standard allocator.")
endif()

message(STATUS "Using ${MEMORY_ALLOCATOR} memory allocator")

get_property(LIB64 GLOBAL PROPERTY FIND_LIBRARY_USE_LIB64_PATHS)

if ("${LIB64}" STREQUAL "TRUE")
    set(LIBSUFFIX 64)
else()
    set(LIBSUFFIX "")
endif()

set(XRAY_ENABLE_WARNINGS
    -Wall
    #-Werror
    -Wextra
    #-pedantic
    -Wno-unknown-pragmas
    -Wno-parentheses
    -Wno-unused-label
    -Wno-unused-parameter
    -Wno-switch
    -Wno-trigraphs
    #-Wno-padded
    #-Wno-c++98-compat
    #-Wno-c++98-compat-pedantic
    #-Wno-c++11-compat
    #-Wno-c++11-compat-pedantic
    #-Wno-c++14-compat
    #-Wno-c++14-compat-pedantic
    #-Wno-newline-eof
    $<$<CXX_COMPILER_ID:GNU>:$<$<COMPILE_LANGUAGE:CXX>:-Wno-class-memaccess>>
    $<$<CXX_COMPILER_ID:GNU>:$<$<COMPILE_LANGUAGE:CXX>:-Wno-interference-size>>
)

set(XRAY_LEGACY_ALIASING_FLAGS
    -fno-strict-aliasing
    -Wno-strict-aliasing
)

set(XRAY_DISABLE_WARNINGS "-w")
