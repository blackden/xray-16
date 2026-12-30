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

# Regression test (Issue #91): secure_messaging on unaligned buffers.
add_executable(game_secure_messaging
    secure_messaging_test.cpp
    "${XRAY_SOURCE_DIR}/src/xrGame/secure_messaging.cpp"
)

target_include_directories(game_secure_messaging PRIVATE
    "${XRAY_SOURCE_DIR}/tests"
    "${XRAY_SOURCE_DIR}/src/xrGame"
)

target_link_libraries(game_secure_messaging PRIVATE
    xrCore
)

target_compile_features(game_secure_messaging PRIVATE cxx_std_20)
target_compile_options(game_secure_messaging PRIVATE -Wall -Wextra -Werror -Wno-pessimizing-move)

set_target_properties(game_secure_messaging PROPERTIES
    UNITY_BUILD OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)

add_test(NAME game_secure_messaging COMMAND game_secure_messaging)
set_tests_properties(game_secure_messaging PROPERTIES
    LABELS "oracle"
    TIMEOUT 120
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
if (XRAY_TEST_SANITIZER_ENV)
    set_tests_properties(game_secure_messaging PROPERTIES ENVIRONMENT "${XRAY_TEST_SANITIZER_ENV}")
endif()

add_dependencies(oracle_tests game_secure_messaging)

# Regression test (Wave B B2-L4): CGraphAbstractSerialize, CConditionState::property, hash_fixed_vertex_manager.
add_executable(ai_l4_regression l4_regression_test.cpp)

target_include_directories(ai_l4_regression PRIVATE
    "${XRAY_SOURCE_DIR}/tests"
    "${XRAY_SOURCE_DIR}/sdk/include"
)

target_link_libraries(ai_l4_regression PRIVATE
    xrAICore
    xrEngine
    xrCore
    xrVfs
    xrMiscMath
    xrScriptEngine
)

target_compile_features(ai_l4_regression PRIVATE cxx_std_20)
target_compile_options(ai_l4_regression PRIVATE -Wall -Wextra -Werror -Wno-pessimizing-move)

set_target_properties(ai_l4_regression PROPERTIES
    UNITY_BUILD OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)

add_test(NAME ai_l4_regression COMMAND ai_l4_regression)
set_tests_properties(ai_l4_regression PROPERTIES
    LABELS "oracle"
    TIMEOUT 120
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
if (XRAY_TEST_SANITIZER_ENV)
    set_tests_properties(ai_l4_regression PROPERTIES ENVIRONMENT "${XRAY_TEST_SANITIZER_ENV}")
endif()

add_dependencies(oracle_tests ai_l4_regression)
