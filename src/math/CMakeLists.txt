add_library(xrMiscMath STATIC)

target_sources(xrMiscMath PRIVATE
    include/math/math_types.h
    include/math/math_constants.h
    include/math/math_funcs_inline.h
    include/math/_bitwise.h
    include/math/_color.h
    include/math/_fbox.h
    include/math/_fbox2.h
    include/math/_matrix.h
    include/math/_matrix33.h
    include/math/_obb.h
    include/math/_plane.h
    include/math/_plane2.h
    include/math/_quaternion.h
    include/math/_random.h
    include/math/_rect.h
    include/math/_vector2.h
    include/math/_vector3d.h
    include/math/_vector3d_ext.h
    include/math/_vector4.h
    include/math/fast_lc16.hpp
    include/math/Random32.hpp

    src/fast_lc16.cpp
    src/matrix.cpp
    src/quaternion.cpp
    src/vector.cpp
    src/vector3d_ext.cpp
    src/xrMiscMath.cpp
    src/pch.hpp
    src/pch.cpp
)

target_include_directories(xrMiscMath
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_features(xrMiscMath PUBLIC cxx_std_20)

target_compile_options(xrMiscMath PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrMiscMath PROPERTIES
    POSITION_INDEPENDENT_CODE ${BUILD_SHARED_LIBS}
)

target_precompile_headers(xrMiscMath
    PRIVATE
    src/pch.hpp
)
