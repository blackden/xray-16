# L0 `core` (M2.2 #24): kernel, memory, strings, debug, logging, streams, threading.
# Public headers: include/core/ (canonical), include/Common/, include/xrCommon/,
# include/xrCore/ (legacy one-line forwarders). No VFS here: see src/vfs and core/VfsHooks.h.
add_library(xrCore STATIC)

target_sources(xrCore PRIVATE
    include/Common/Common.hpp
    include/Common/Compiler.inl
    include/Common/Config.hpp
    include/Common/FSMacros.hpp
    include/Common/GUID.hpp
    include/Common/LevelGameDef.h
    include/Common/LevelStructure.hpp
    include/Common/Noncopyable.hpp
    include/Common/OGF_GContainer_Vertices.hpp
    include/Common/Platform.hpp
    include/Common/PlatformApple.inl
    include/Common/PlatformLinux.inl
    include/Common/Util.hpp
    include/Common/_d3d_extensions.h
    include/Common/d3d9compat.hpp
    include/Common/face_smoth_flags.h
    include/Common/object_broker.h
    include/Common/object_cloner.h
    include/Common/object_comparer.h
    include/Common/object_destroyer.h
    include/Common/object_interfaces.h
    include/Common/object_loader.h
    include/Common/object_saver.h
    include/Common/object_type_traits.h
    include/core/Animation/Bone.hpp
    include/core/Animation/Envelope.hpp
    include/core/Animation/Motion.hpp
    include/core/Animation/SkeletonMotionDefs.hpp
    include/core/Animation/SkeletonMotions.hpp
    include/core/ChooseTypes.H
    include/core/Compression/Coder.hpp
    include/core/Compression/PPMd.h
    include/core/Compression/PPMdType.h
    include/core/Compression/SubAlloc.hpp
    include/core/Compression/compression_ppmd_stream.h
    include/core/Compression/compression_ppmd_stream_inline.h
    include/core/Compression/lzo_compressor.h
    include/core/Compression/ppmd_compressor.h
    include/core/Compression/rt_compressor.h
    include/core/Containers/AssociativeVector.hpp
    include/core/Containers/AssociativeVectorComparer.hpp
    include/core/Containers/FixedMap.h
    include/core/Crypto/trivial_encryptor.h
    include/core/Crypto/xr_dsa.h
    include/core/Crypto/xr_dsa_signer.h
    include/core/Crypto/xr_dsa_verifyer.h
    include/core/Crypto/xr_sha.h
    include/core/Debug/FlightRecorder.h
    include/core/Debug/StackTrace.h
    include/core/Events/Notifier.h
    include/core/FMesh.hpp
    include/core/FS.h
    include/core/FS_impl.h
    include/core/FTimer.h
    include/core/FixedVector.h
    include/core/Media/Image.hpp
    include/core/Memory/xalloc.h
    include/core/Memory/xrMemory_align.h
    include/core/PostProcess/PPInfo.hpp
    include/core/PostProcess/PostProcess.hpp
    include/core/Text/StringConversion.hpp
    include/core/Threading/Event.hpp
    include/core/Threading/Lock.hpp
    include/core/Threading/ParallelFor.hpp
    include/core/Threading/ParallelForEach.hpp
    include/core/Threading/ScopeLock.hpp
    include/core/Threading/Task.hpp
    include/core/Threading/TaskManager.hpp
    include/core/Threading/ThreadUtil.h
    include/core/OsPaths.h
    include/core/PlatformHooks.h
    include/core/VfsHooks.h
    include/core/_compressed_normal.h
    include/core/_cylinder.h
    include/core/_flags.h
    include/core/_math.h
    include/core/_sphere.h
    include/core/_std_extensions.h
    include/core/_stl_extensions.h
    include/core/buffer_vector.h
    include/core/buffer_vector_inline.h
    include/core/cdecl_cast.hpp
    include/core/client_id.h
    include/core/clsid.h
    include/core/dump_string.h
    include/core/fastdelegate.h
    include/core/intrusive_ptr.h
    include/core/log.h
    include/core/lzhuf.h
    include/core/net_utils.h
    include/core/os_clipboard.h
    include/core/string_concatenations.h
    include/core/string_concatenations_inline.h
    include/core/vector.h
    include/core/xrCore.h
    include/core/xrDebug.h
    include/core/xrDebug_macros.h
    include/core/xrMemory.h
    include/core/xrPool.h
    include/core/xr_resource.h
    include/core/xr_shared.h
    include/core/xr_shortcut.h
    include/core/xr_token.h
    include/core/xr_trims.h
    include/core/xr_types.h
    include/core/xrsharedmem.h
    include/core/xrstring.h
    include/xrCommon/math_funcs.h
    include/xrCommon/math_funcs_inline.h
    include/xrCommon/misc_math_types.h
    include/xrCommon/predicates.h
    include/xrCommon/xr_allocator.h
    include/xrCommon/xr_array.h
    include/xrCommon/xr_deque.h
    include/xrCommon/xr_list.h
    include/xrCommon/xr_map.h
    include/xrCommon/xr_set.h
    include/xrCommon/xr_smart_pointers.h
    include/xrCommon/xr_stack.h
    include/xrCommon/xr_string.h
    include/xrCommon/xr_unordered_map.h
    include/xrCommon/xr_vector.h
    include/xrCore/Animation/Bone.hpp
    include/xrCore/Animation/Envelope.hpp
    include/xrCore/Animation/Motion.hpp
    include/xrCore/Animation/SkeletonMotionDefs.hpp
    include/xrCore/Animation/SkeletonMotions.hpp
    include/xrCore/ChooseTypes.H
    include/xrCore/Compression/Coder.hpp
    include/xrCore/Compression/PPMd.h
    include/xrCore/Compression/PPMdType.h
    include/xrCore/Compression/SubAlloc.hpp
    include/xrCore/Compression/compression_ppmd_stream.h
    include/xrCore/Compression/compression_ppmd_stream_inline.h
    include/xrCore/Compression/lzo_compressor.h
    include/xrCore/Compression/ppmd_compressor.h
    include/xrCore/Compression/rt_compressor.h
    include/xrCore/Containers/AssociativeVector.hpp
    include/xrCore/Containers/AssociativeVectorComparer.hpp
    include/xrCore/Containers/FixedMap.h
    include/xrCore/Crypto/trivial_encryptor.h
    include/xrCore/Crypto/xr_dsa.h
    include/xrCore/Crypto/xr_dsa_signer.h
    include/xrCore/Crypto/xr_dsa_verifyer.h
    include/xrCore/Crypto/xr_sha.h
    include/xrCore/Debug/StackTrace.h
    include/xrCore/Events/Notifier.h
    include/xrCore/FMesh.hpp
    include/xrCore/FS.h
    include/xrCore/FS_impl.h
    include/xrCore/FTimer.h
    include/xrCore/FixedVector.h
    include/xrCore/Media/Image.hpp
    include/xrCore/Memory/xalloc.h
    include/xrCore/Memory/xrMemory_align.h
    include/xrCore/PostProcess/PPInfo.hpp
    include/xrCore/PostProcess/PostProcess.hpp
    include/xrCore/Text/StringConversion.hpp
    include/xrCore/Threading/Event.hpp
    include/xrCore/Threading/Lock.hpp
    include/xrCore/Threading/ParallelFor.hpp
    include/xrCore/Threading/ParallelForEach.hpp
    include/xrCore/Threading/ScopeLock.hpp
    include/xrCore/Threading/Task.hpp
    include/xrCore/Threading/TaskManager.hpp
    include/xrCore/Threading/ThreadUtil.h
    include/xrCore/_bitwise.h
    include/xrCore/_color.h
    include/xrCore/_compressed_normal.h
    include/xrCore/_cylinder.h
    include/xrCore/_fbox.h
    include/xrCore/_fbox2.h
    include/xrCore/_flags.h
    include/xrCore/_math.h
    include/xrCore/_matrix.h
    include/xrCore/_matrix33.h
    include/xrCore/_obb.h
    include/xrCore/_plane.h
    include/xrCore/_plane2.h
    include/xrCore/_quaternion.h
    include/xrCore/_random.h
    include/xrCore/_rect.h
    include/xrCore/_sphere.h
    include/xrCore/_std_extensions.h
    include/xrCore/_stl_extensions.h
    include/xrCore/_vector2.h
    include/xrCore/_vector3d.h
    include/xrCore/_vector3d_ext.h
    include/xrCore/_vector4.h
    include/xrCore/buffer_vector.h
    include/xrCore/buffer_vector_inline.h
    include/xrCore/cdecl_cast.hpp
    include/xrCore/client_id.h
    include/xrCore/clsid.h
    include/xrCore/dump_string.h
    include/xrCore/fastdelegate.h
    include/xrCore/intrusive_ptr.h
    include/xrCore/log.h
    include/xrCore/lzhuf.h
    include/xrCore/math_constants.h
    include/xrCore/net_utils.h
    include/xrCore/os_clipboard.h
    include/xrCore/string_concatenations.h
    include/xrCore/string_concatenations_inline.h
    include/xrCore/vector.h
    include/xrCore/xrCore.h
    include/xrCore/xrDebug.h
    include/xrCore/xrDebug_macros.h
    include/xrCore/xrMemory.h
    include/xrCore/xrPool.h
    include/xrCore/xr_resource.h
    include/xrCore/xr_shared.h
    include/xrCore/xr_shortcut.h
    include/xrCore/xr_token.h
    include/xrCore/xr_trims.h
    include/xrCore/xr_types.h
    include/xrCore/xrsharedmem.h
    include/xrCore/xrstring.h

    src/Animation/Bone.cpp
    src/Animation/BoneEditor.cpp
    src/Animation/Envelope.cpp
    src/Animation/Motion.cpp
    src/Animation/SkeletonMotions.cpp
    src/Animation/interp.cpp
    src/Compression/Model.cpp
    src/Compression/lzo_compressor.cpp
    src/Compression/ppmd_compressor.cpp
    src/Compression/rt_compressor.cpp
    src/Compression/rt_compressor9.cpp
    src/Crypto/trivial_encryptor.cpp
    src/Crypto/xr_dsa.cpp
    src/Crypto/xr_dsa_signer.cpp
    src/Crypto/xr_dsa_verifyer.cpp
    src/Crypto/xr_sha.cpp
    src/Debug/FlightRecorder.cpp
    src/Debug/StackTrace.cpp
    src/FMesh.cpp
    src/FS.cpp
    src/FTimer.cpp
    src/LzHuf.cpp
    src/Media/Image.cpp
    src/Media/ImageJPEG.cpp
    src/NET_utils.cpp
    src/PostProcess/PPInfo.cpp
    src/PostProcess/PostProcess.cpp
    src/Text/StringConversion.cpp
    src/Threading/Event.cpp
    src/Threading/Lock.cpp
    src/Threading/ScopeLock.cpp
    src/Threading/TaskManager.cpp
    src/Threading/ThreadUtil.cpp
    src/VfsAccess.h
    src/OsPaths.cpp
    src/PlatformHooks.cpp
    src/VfsHooks.cpp
    src/_compressed_normal.cpp
    src/_cylinder.cpp
    src/_math.cpp
    src/_sphere.cpp
    src/_std_extensions.cpp
    src/clsid.cpp
    src/crc32.cpp
    src/dump_string.cpp
    src/log.cpp
    src/os_clipboard.cpp
    src/resource.h
    src/stdafx.cpp
    src/stdafx.h
    src/string_concatenations.cpp
    src/xrCore.cpp
    src/xrDebug.cpp
    src/xrMemory.cpp
    src/xr_shared.cpp
    src/xr_token.cpp
    src/xr_trims.cpp
    src/xrsharedmem.cpp
    src/xrstring.cpp
)

target_include_directories(xrCore
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${XRAY_SOURCE_DIR}/Externals/tracy/public"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    # Only the externals `core` really uses (no blanket Externals/: it would expose imgui, ode, ...).
    # mimalloc headers come from the imported `mimalloc` target (find_package), not from Externals/.
    "${XRAY_SOURCE_DIR}/Externals/sse2neon" # src/Threading/TaskManager.cpp, ARM64 only
)

target_link_libraries(xrCore
    PUBLIC
    pthread
    xrMiscMath

    PRIVATE
    $<$<STREQUAL:${MEMORY_ALLOCATOR},mimalloc>:mimalloc>
    $<$<BOOL:${JPEG_FOUND}>:JPEG::JPEG>
    LZO::LZO
)

# Tracy client (XRAY_ENABLE_TRACY: TRACY_ENABLE / TRACY_NO_FRAME_IMAGE come from XRay.Build.cmake).
# Every module includes <tracy/Tracy.hpp> through xrCore, so the one client TU lives with it. Own
# target: vendored code builds without xrCore's -Werror, precompiled header and unity batching.
if (XRAY_ENABLE_TRACY)
    add_library(xrTracyClient STATIC
        "${XRAY_SOURCE_DIR}/Externals/tracy/public/TracyClient.cpp"
    )
    target_include_directories(xrTracyClient PUBLIC "${XRAY_SOURCE_DIR}/Externals/tracy/public")
    target_compile_options(xrTracyClient PRIVATE -w)
    target_link_libraries(xrTracyClient
        PUBLIC
        pthread
        ${CMAKE_DL_LIBS} # dladdr (callstacks); empty on macOS (libSystem)
    )
    set_target_properties(xrTracyClient PROPERTIES
        PREFIX ""
        UNITY_BUILD OFF
    )
    target_link_libraries(xrCore PUBLIC xrTracyClient)
endif()

target_compile_definitions(xrCore
    PRIVATE
    CI=$ENV{CI}
    GITHUB_ACTIONS=$ENV{GITHUB_ACTIONS}
    GITHUB_RUN_ID=\"$ENV{GITHUB_RUN_ID}\"
    GITHUB_RUN_NUMBER=\"$ENV{GITHUB_RUN_NUMBER}\"
    GITHUB_REPOSITORY=\"$ENV{GITHUB_REPOSITORY}\"
    GIT_INFO_CURRENT_COMMIT=\"${XRAY_GIT_SHA}\"
    GIT_INFO_CURRENT_BRANCH=\"${XRAY_GIT_BRANCH}\"
    OPENSSL_NO_DEPRECATED
)

if (MEMORY_ALLOCATOR STREQUAL "mimalloc")
    target_compile_definitions(xrCore PRIVATE USE_MIMALLOC)
else()
    target_compile_definitions(xrCore PRIVATE USE_PURE_ALLOC)
endif()

target_compile_features(xrCore PUBLIC cxx_std_20)

target_compile_options(xrCore PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrCore PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrCore
    PRIVATE
    src/stdafx.h
)
