# L0 CTest suite (M2.3 #25): self-contained test binaries linking the L0 STATIC libraries directly
# (xrCore, xrVfs, xrMiscMath, xrCDB). No gtest/catch2 download: tests/common/xr_test.hpp is the harness.
#
#   xr-dev build linux-headless-debug --target l0_tests --jobs 2
#   xr-dev build linux-headless-debug --target l1_tests --jobs 2   # tests/platform (xrPlatform)
#   xr-dev build linux-headless-debug --target l2_tests --jobs 2   # tests/audio (xrSound), tests/render (xrRenderNull, xrParticles),
#                                                                   # tests/scripting (xrScriptEngine), tests/physics (xrPhysics),
#                                                                   # tests/ui_core (xrUICore), tests/devtools (xrDevTools)
#   xr-dev build linux-headless-debug --target l3_tests --jobs 2   # tests/engine (xrEngine)
#   xr-dev test                # or: xr-dev test --asan (linux-asan-ubsan preset)

# Same warning baseline as src/ (its -Wno-* set covers legacy MSVC pragmas / unused parameters in
# public L0 headers); xr_add_l0_test() adds -Wall -Wextra -Werror on top, like the L0 modules do.
add_compile_options(${XRAY_ENABLE_WARNINGS})

# Builds every L0 / L1 / L2 / L3 / oracle test binary (and only the libraries they need).
add_custom_target(l0_tests)
add_custom_target(l1_tests)
add_custom_target(l2_tests)
add_custom_target(l3_tests)
add_custom_target(oracle_tests)

# Sanitizer runtime knobs for `linux-asan-ubsan` (XRAY_USE_ASAN) and `linux-ubsan-opt`
# (XRAY_USE_UBSAN_OPT): fail the test on the first UB report and on any leak.
set(XRAY_TEST_SANITIZER_ENV "")
if (XRAY_USE_ASAN)
    list(APPEND XRAY_TEST_SANITIZER_ENV
        "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=0:detect_stack_use_after_return=1:strict_string_checks=1"
        "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1"
        "LSAN_OPTIONS=report_objects=1"
    )
    # Clang links the shared ASan runtime (-shared-libasan); make it loadable without a system path.
    if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND NOT APPLE)
        execute_process(
            COMMAND ${CMAKE_CXX_COMPILER} -print-file-name=libclang_rt.asan-${CMAKE_SYSTEM_PROCESSOR}.so
            OUTPUT_VARIABLE XRAY_ASAN_RUNTIME
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if (XRAY_ASAN_RUNTIME AND EXISTS "${XRAY_ASAN_RUNTIME}")
            get_filename_component(XRAY_ASAN_RUNTIME_DIR "${XRAY_ASAN_RUNTIME}" DIRECTORY)
            list(APPEND XRAY_TEST_SANITIZER_ENV "LD_LIBRARY_PATH=${XRAY_ASAN_RUNTIME_DIR}")
        endif()
    endif()
elseif (XRAY_USE_UBSAN_OPT)
    list(APPEND XRAY_TEST_SANITIZER_ENV
        "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1"
    )
elseif (XRAY_USE_TSAN)
    list(APPEND XRAY_TEST_SANITIZER_ENV
        "TSAN_OPTIONS=suppressions=${XRAY_SOURCE_DIR}/tools/tsan_suppressions.txt:halt_on_error=1"
    )
elseif (XRAY_USE_FUZZER)
    list(APPEND XRAY_TEST_SANITIZER_ENV
        "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=0:detect_stack_use_after_return=1:strict_string_checks=1"
        "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1"
        "LSAN_OPTIONS=report_objects=1"
    )
endif()

# xr_add_l0_test(<name> SOURCES <src...> LIBS <targets...> [LABELS <label...>] [ICONV] [LAYER l0|l1|l2|l3])
# Creates executable + CTest entry <name>: C++20, -Wall -Wextra -Werror, no unity build,
# `tests/` on the include path for common/*.hpp. LAYER (default l0) picks the CTest label and
# the aggregate target (`l0_tests` / `l1_tests` / `l2_tests` / `l3_tests`).
function(xr_add_l0_test name)
    cmake_parse_arguments(T "ICONV" "LAYER" "SOURCES;LIBS;LABELS" ${ARGN})
    if (NOT T_LAYER)
        set(T_LAYER l0)
    endif()
    if (NOT T_LAYER MATCHES "^l[0123]$")
        message(FATAL_ERROR "xr_add_l0_test(${name}): LAYER must be l0, l1, l2 or l3, got '${T_LAYER}'")
    endif()

    add_executable(${name} ${T_SOURCES})
    target_include_directories(${name} PRIVATE "${XRAY_SOURCE_DIR}/tests")
    target_link_libraries(${name} PRIVATE ${T_LIBS})
    if (T_ICONV AND APPLE)
        target_link_libraries(${name} PRIVATE iconv) # glibc ships iconv in libc
    endif()
    target_compile_features(${name} PRIVATE cxx_std_20)
    # -Wno-pessimizing-move: src/core/include/core/Threading/ThreadUtil.h (RunThread) returns
    # std::move(std::thread{...}); fires in every TU that includes core/xrCore.h. Drop once fixed in core.
    target_compile_options(${name} PRIVATE -Wall -Wextra -Werror -Wno-pessimizing-move)
    set_target_properties(${name} PROPERTIES
        UNITY_BUILD OFF
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    )

    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        LABELS "${T_LAYER};${T_LABELS}"
        TIMEOUT 120
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    )
    if (XRAY_TEST_SANITIZER_ENV)
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "${XRAY_TEST_SANITIZER_ENV}")
    endif()

    add_dependencies(${T_LAYER}_tests ${name})
endfunction()

add_subdirectory(core)
add_subdirectory(vfs)
add_subdirectory(math)
add_subdirectory(cdb)
add_subdirectory(platform)
add_subdirectory(audio)
add_subdirectory(render)
add_subdirectory(scripting)
add_subdirectory(physics)
add_subdirectory(ui_core)
add_subdirectory(devtools)
add_subdirectory(engine)
add_subdirectory(oracle)
add_subdirectory(fuzz)
