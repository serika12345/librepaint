# Thumbnails of .kra, .ora, .procreate and .clip documents for Linux file managers
# that read thumbnailer entries (GNOME Files, Nemo, Caja, Thunar, PCManFM).
# The executable depends only on Qt, QuaZip and the bundled .clip reader so that
# it starts quickly. The reader exists only in builds that find SQLite.
add_library(librepaintthumbnailobjects OBJECT LibrePaintThumbnail.cpp)
target_include_directories(librepaintthumbnailobjects
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${QUAZIP_INCLUDE_DIRS}
)
target_link_libraries(librepaintthumbnailobjects
    PUBLIC
        Qt${QT_MAJOR_VERSION}::Gui
        ${QUAZIP_LIBRARIES}
        $<TARGET_NAME_IF_EXISTS:kritaclip3rdparty>
)
target_compile_definitions(librepaintthumbnailobjects
    PRIVATE $<$<TARGET_EXISTS:kritaclip3rdparty>:HAVE_CLIP_READER>
)
set_target_properties(librepaintthumbnailobjects PROPERTIES AUTOMOC OFF)

add_executable(librepaint-thumbnailer main.cpp)
target_link_libraries(librepaint-thumbnailer PRIVATE librepaintthumbnailobjects)
set_target_properties(librepaint-thumbnailer PROPERTIES AUTOMOC OFF)

install(TARGETS librepaint-thumbnailer ${INSTALL_TARGETS_DEFAULT_ARGS})
install(FILES librepaint.thumbnailer DESTINATION ${KDE_INSTALL_DATADIR}/thumbnailers)
# The shared MIME database has no type for .procreate and .clip, so the
# thumbnailer entry above would never match one. The packages declare the types
# only; no desktop entry lists them, so no default application changes.
install(FILES librepaint-procreate.xml librepaint-clip.xml DESTINATION ${KDE_INSTALL_MIMEDIR})

if(BUILD_TESTING)
    kis_add_test(
        LibrePaintThumbnailContractTest.cpp
        TEST_NAME LibrePaintThumbnailContractTest
        LINK_LIBRARIES
            librepaintthumbnailobjects
            Qt${QT_MAJOR_VERSION}::Test
    )
    target_compile_definitions(LibrePaintThumbnailContractTest PRIVATE
        $<$<TARGET_EXISTS:kritaclip3rdparty>:CLIP_SAMPLE="${CMAKE_SOURCE_DIR}/plugins/impex/clip/tests/data/emptyimage.clip">
    )
endif()
