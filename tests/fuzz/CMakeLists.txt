# Autonomous CTest replay of all fuzz seed corpora (runs under linux-headless-debug,
# linux-asan-ubsan, linux-ubsan-opt, and linux-fuzzer) + optional libFuzzer binaries.
add_executable(fuzz_corpus_replay
    corpus_replay.cpp
    fuzz_inifile.cpp
    fuzz_xml_encoding.cpp
    fuzz_level_node.cpp
    fuzz_vfs_header.cpp
)
target_compile_definitions(fuzz_corpus_replay PRIVATE XRAY_CORPUS_REPLAY=1)
target_include_directories(fuzz_corpus_replay PRIVATE "${XRAY_SOURCE_DIR}/tests")
target_link_libraries(fuzz_corpus_replay PRIVATE xrVfs xrCore xrMiscMath)
if (APPLE)
    target_link_libraries(fuzz_corpus_replay PRIVATE iconv)
endif()
target_compile_features(fuzz_corpus_replay PRIVATE cxx_std_20)
target_compile_options(fuzz_corpus_replay PRIVATE -Wall -Wextra -Werror -Wno-pessimizing-move)
set_target_properties(fuzz_corpus_replay PROPERTIES
    UNITY_BUILD OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)

add_test(NAME fuzz_corpus_replay
    COMMAND fuzz_corpus_replay "${CMAKE_CURRENT_SOURCE_DIR}/seed_corpus"
)
set_tests_properties(fuzz_corpus_replay PROPERTIES
    LABELS "l0;fuzz"
    TIMEOUT 120
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
if (XRAY_TEST_SANITIZER_ENV)
    set_tests_properties(fuzz_corpus_replay PROPERTIES ENVIRONMENT "${XRAY_TEST_SANITIZER_ENV}")
endif()
add_dependencies(l0_tests fuzz_corpus_replay)

if (XRAY_USE_FUZZER)
    function(xr_add_fuzzer_target name)
        cmake_parse_arguments(F "" "" "SOURCES;LIBS" ${ARGN})
        add_executable(${name} ${F_SOURCES})
        target_link_libraries(${name} PRIVATE ${F_LIBS})
        if (APPLE)
            target_link_libraries(${name} PRIVATE iconv)
        endif()
        target_compile_features(${name} PRIVATE cxx_std_20)
        target_compile_options(${name} PRIVATE -Wall -Wextra -Werror -Wno-pessimizing-move)
        target_link_options(${name} PRIVATE -fsanitize=fuzzer)
        set_target_properties(${name} PROPERTIES
            UNITY_BUILD OFF
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        )
    endfunction()

    xr_add_fuzzer_target(fuzz_inifile      SOURCES fuzz_inifile.cpp      LIBS xrVfs xrCore xrMiscMath)
    xr_add_fuzzer_target(fuzz_xml_encoding SOURCES fuzz_xml_encoding.cpp LIBS xrVfs xrCore xrMiscMath)
    xr_add_fuzzer_target(fuzz_level_node   SOURCES fuzz_level_node.cpp   LIBS xrCore xrMiscMath)
    xr_add_fuzzer_target(fuzz_vfs_header   SOURCES fuzz_vfs_header.cpp   LIBS xrVfs xrCore xrMiscMath)

    add_custom_target(fuzz_targets DEPENDS
        fuzz_inifile
        fuzz_xml_encoding
        fuzz_level_node
        fuzz_vfs_header
    )
endif()
