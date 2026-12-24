# L0 `vfs` (M2.2 #24): CLocatorAPI (`FS`), EFS_Utils (`EFS`), CInifile, OS-backed streams, XML.
# Public headers: include/vfs/ (canonical, umbrella vfs/vfs.h), include/xrCore/ (legacy forwarders).
# Plugs into `core` through core::VfsHooks: call xray::vfs::RegisterCoreHooks() before Core.Initialize().
add_library(xrVfs STATIC)

target_sources(xrVfs PRIVATE
    include/vfs/ConfigSave.hpp
    include/vfs/FS_internal.h
    include/vfs/FileCRC32.h
    include/vfs/FileSystem.h
    include/vfs/GameDataResolver.hpp
    include/vfs/LocatorAPI.h
    include/vfs/LocatorAPI_defs.h
    include/vfs/PathEncoding.hpp
    include/vfs/XML/XMLDocument.hpp
    include/vfs/XML/tinystr.h
    include/vfs/XML/tinyxml.h
    include/vfs/file_stream_reader.h
    include/vfs/stream_reader.h
    include/vfs/stream_reader_inline.h
    include/vfs/vfs.h
    include/vfs/xr_ini.h
    include/xrCore/FS_internal.h
    include/xrCore/FileCRC32.h
    include/xrCore/FileSystem.h
    include/xrCore/LocatorAPI.h
    include/xrCore/LocatorAPI_defs.h
    include/xrCore/XML/XMLDocument.hpp
    include/xrCore/XML/tinystr.h
    include/xrCore/XML/tinyxml.h
    include/xrCore/file_stream_reader.h
    include/xrCore/stream_reader.h
    include/xrCore/stream_reader_inline.h
    include/xrCore/xr_ini.h

    src/ConfigSave.cpp
    src/CoreHooks.cpp
    src/FS_internal.cpp
    src/FileCRC32.cpp
    src/FileSystem.cpp
    src/FileSystem_borland.cpp
    src/GameDataResolver.cpp
    src/LocatorAPI.cpp
    src/LocatorAPI_defs.cpp
    src/PathEncoding.cpp
    src/PosixPath.cpp
    src/PosixPath.hpp
    src/XML/XMLDocument.cpp
    src/XML/tinystr.cpp
    src/XML/tinyxml.cpp
    src/XML/tinyxmlerror.cpp
    src/XML/tinyxmlparser.cpp
    src/file_stream_reader.cpp
    src/stdafx.cpp
    src/stdafx.h
    src/stream_reader.cpp
    src/xr_ini.cpp
)

target_include_directories(xrVfs
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(xrVfs
    PUBLIC
    xrCore
    xrMiscMath

    PRIVATE
    LZO::LZO
)

target_compile_definitions(xrVfs
    PRIVATE
    CMAKE_INSTALL_FULL_DATAROOTDIR=\"${CMAKE_INSTALL_FULL_DATAROOTDIR}\"
)

target_compile_features(xrVfs PUBLIC cxx_std_20)

target_compile_options(xrVfs PRIVATE -Wall -Wextra -Werror)

set_target_properties(xrVfs PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrVfs
    PRIVATE
    src/stdafx.h
)
