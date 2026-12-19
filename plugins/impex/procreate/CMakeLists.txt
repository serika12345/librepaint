if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

# lz4 (BSD-2-Clause) and minilzo (GPL-2.0-or-later) decompress the tiles of a
# .procreate file. Both are single-file distributions of their upstream
# projects; 3rdparty/README.md records the versions.
add_library(kritaprocreate3rdparty STATIC
    3rdparty/lz4/lz4.c
    3rdparty/minilzo/minilzo.c
)
set_property(TARGET kritaprocreate3rdparty PROPERTY C_STANDARD 11)
set_property(TARGET kritaprocreate3rdparty PROPERTY POSITION_INDEPENDENT_CODE ON)
set_property(TARGET kritaprocreate3rdparty PROPERTY C_VISIBILITY_PRESET hidden)
target_include_directories(kritaprocreate3rdparty
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/lz4
        ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/minilzo
        ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/minilzo/lzo
)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(kritaprocreate3rdparty PRIVATE -w)
endif()

# The reader is a static library so that the contract test links the same
# code as the plugin.
kis_add_library(kritaprocreatecommon STATIC
    KisProcreateBinaryPlist.cpp
    KisProcreateChunk.cpp
    KisProcreateConverter.cpp
    KisProcreateDocument.cpp
)
set_property(TARGET kritaprocreatecommon PROPERTY POSITION_INDEPENDENT_CODE ON)
target_include_directories(kritaprocreatecommon PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(kritaprocreatecommon
    PUBLIC kritaapplicationui kritaresourcestorage
    PRIVATE kritaprocreate3rdparty
)

kis_add_library(kritaprocreateimport MODULE KisProcreateImport.cpp)

target_link_libraries(kritaprocreateimport kritaapplicationui kritaprocreatecommon)

install(TARGETS kritaprocreateimport DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})
