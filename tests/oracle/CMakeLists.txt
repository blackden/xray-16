# Differential oracle probe (M5.0 S3 #73): deterministic physics/geometry/packing probe
# for Debug (-O0) vs Release (-O3) comparison via `xr-dev diff` / `xr-dev hal diff`.
add_executable(differential_oracle_probe differential_oracle_probe.cpp)

target_include_directories(differential_oracle_probe PRIVATE
    "${XRAY_SOURCE_DIR}/tests"
    "${XRAY_SOURCE_DIR}/Externals/ode/include"
)

target_link_libraries(differential_oracle_probe PRIVATE
    xrCore
    xrMiscMath
    xrCDB
    xrODE
)

target_compile_features(differential_oracle_probe PRIVATE cxx_std_20)
target_compile_options(differential_oracle_probe PRIVATE -Wall -Wextra -Werror -Wno-pessimizing-move)

set_target_properties(differential_oracle_probe PROPERTIES
    UNITY_BUILD OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)

add_test(NAME oracle_probe COMMAND differential_oracle_probe)
set_tests_properties(oracle_probe PROPERTIES
    LABELS "oracle"
    TIMEOUT 120
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
if (XRAY_TEST_SANITIZER_ENV)
    set_tests_properties(oracle_probe PROPERTIES ENVIRONMENT "${XRAY_TEST_SANITIZER_ENV}")
endif()

add_dependencies(oracle_tests differential_oracle_probe)

# Regression test (PR #88): CLevelGraph::Initialize(IReader&) on unaligned level.ai buffers.
add_executable(ai_level_graph level_graph_test.cpp)

target_include_directories(ai_level_graph PRIVATE
    "${XRAY_SOURCE_DIR}/tests"
)

target_link_libraries(ai_level_graph PRIVATE
    xrAICore
    xrEngine
    xrCore
    xrVfs
    xrMiscMath
    xrScriptEngine
)

target_compile_features(ai_level_graph PRIVATE cxx_std_20)
target_compile_options(ai_level_graph PRIVATE -Wall -Wextra -Werror -Wno-pessimizing-move)

set_target_properties(ai_level_graph PROPERTIES
    UNITY_BUILD OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)

add_test(NAME ai_level_graph COMMAND ai_level_graph)
set_tests_properties(ai_level_graph PROPERTIES
    LABELS "oracle"
    TIMEOUT 120
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
if (XRAY_TEST_SANITIZER_ENV)
    set_tests_properties(ai_level_graph PROPERTIES ENVIRONMENT "${XRAY_TEST_SANITIZER_ENV}")
endif()

add_dependencies(oracle_tests ai_level_graph)

# Regression test (Issue #90): CGameGraph & CGameLevelCrossTable on unaligned game.graph buffers.
add_executable(ai_game_graph game_graph_test.cpp)

target_include_directories(ai_game_graph PRIVATE
    "${XRAY_SOURCE_DIR}/tests"
)

target_link_libraries(ai_game_graph PRIVATE
    xrAICore
    xrEngine
    xrCore
    xrVfs
    xrMiscMath
    xrScriptEngine
)

target_compile_features(ai_game_graph PRIVATE cxx_std_20)
target_compile_options(ai_game_graph PRIVATE -Wall -Wextra -Werror -Wno-pessimizing-move)

set_target_properties(ai_game_graph PROPERTIES
    UNITY_BUILD OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)

add_test(NAME ai_game_graph COMMAND ai_game_graph)
set_tests_properties(ai_game_graph PROPERTIES
    LABELS "oracle"
    TIMEOUT 120
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
if (XRAY_TEST_SANITIZER_ENV)
    set_tests_properties(ai_game_graph PROPERTIES ENVIRONMENT "${XRAY_TEST_SANITIZER_ENV}")
endif()

add_dependencies(oracle_tests ai_game_graph)

