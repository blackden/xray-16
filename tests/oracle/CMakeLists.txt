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
