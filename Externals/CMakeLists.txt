if (XRAY_USE_LUAJIT)
    add_subdirectory(LuaJIT-proj)
else()
    find_package(Lua51 REQUIRED)
endif()

add_subdirectory(luabind)
add_subdirectory(xrLuaFix)
add_subdirectory(OPCODE)
add_subdirectory(ode)

# Silence all warnings for external libraries
add_compile_options(${XRAY_DISABLE_WARNINGS})

add_subdirectory(GameSpy)
if (APPLE)
    # Debug configs define _DEBUG; on macOS GameSpy's gsiInterlockedIncrement then hits
    # GS_ASSERT_STR(gsi_false) -> infinite loop in _gsDebugAssert during CMainMenu init.
    target_compile_options(GameSpy-oxr PRIVATE -U_DEBUG)

    # gsThreadMacOSX.c stubs gsiInterlockedIncrement/Decrement (always return 1,
    # never update *value), so gsCore's refcount stays 0 and scInitialize fails
    # with SCResult_CORE_NOT_INITIALIZED. Build our wrapper with real atomics
    # instead of gsPlatformThread.c; the submodule stays untouched.
    # nonport.c is a legacy wrapper that #includes all common/gsPlatform*.c files
    # (incl. gsPlatformThread.c) which are already compiled individually; left in,
    # its stub interlocked ops win at link time over our wrapper.
    set_property(SOURCE
        "${CMAKE_CURRENT_SOURCE_DIR}/GameSpy/src/GameSpy/common/gsPlatformThread.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/GameSpy/src/GameSpy/nonport.c"
        TARGET_DIRECTORY GameSpy-oxr
        PROPERTY HEADER_FILE_ONLY TRUE
    )
    target_sources(GameSpy-oxr PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/GameSpy_apple_thread.c"
    )
    set_property(SOURCE
        "${CMAKE_CURRENT_SOURCE_DIR}/GameSpy_apple_thread.c"
        TARGET_DIRECTORY GameSpy-oxr
        PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/GameSpy/src/GameSpy/common"
    )
endif()
add_subdirectory(imgui-proj)

if (NOT TARGET xrLuabind)
    message(FATAL_ERROR
        "You probably have downloaded OpenXRay sources as ZIP archive, you can't do that. Use git to clone the repository.\n"
        "Read the build instructions: https://github.com/OpenXRay/xray-16/wiki"
    )
endif()
