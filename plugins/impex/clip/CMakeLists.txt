if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

# clipparse (MIT) reads the chunks, the SQLite database and the pixel blocks
# of a .clip file; 3rdparty/README.md records the version. It uses the zlib
# and SQLite libraries of the build instead of its own copies.
add_library(kritaclip3rdparty STATIC
    3rdparty/clipparse/clipfile.cpp
    3rdparty/clipparse/clipcomposite.cpp
)
set_property(TARGET kritaclip3rdparty PROPERTY CXX_STANDARD 17)
set_property(TARGET kritaclip3rdparty PROPERTY POSITION_INDEPENDENT_CODE ON)
set_property(TARGET kritaclip3rdparty PROPERTY CXX_VISIBILITY_PRESET hidden)
target_include_directories(kritaclip3rdparty PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/clipparse)
target_link_libraries(kritaclip3rdparty PUBLIC ZLIB::ZLIB SQLite3::SQLite3)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(kritaclip3rdparty PRIVATE -w)
endif()

# The reader is a static library so that the contract test links the same
# code as the plugin.
kis_add_library(kritaclipcommon STATIC KisClipConverter.cpp)
set_property(TARGET kritaclipcommon PROPERTY POSITION_INDEPENDENT_CODE ON)
target_include_directories(kritaclipcommon PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(kritaclipcommon
    PUBLIC kritaapplicationui kritaresourcestorage
    PRIVATE kritaclip3rdparty
)

kis_add_library(kritaclipimport MODULE KisClipImport.cpp)

target_link_libraries(kritaclipimport kritaapplicationui kritaclipcommon)

install(TARGETS kritaclipimport DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})
