# Thumbnails of .kra, .ora and .procreate documents for Linux file managers
# that read thumbnailer entries (GNOME Files, Nemo, Caja, Thunar, PCManFM).
# The executable depends only on Qt and QuaZip so that it starts quickly.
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
)
set_target_properties(librepaintthumbnailobjects PROPERTIES AUTOMOC OFF)

add_executable(librepaint-thumbnailer main.cpp)
target_link_libraries(librepaint-thumbnailer PRIVATE librepaintthumbnailobjects)
set_target_properties(librepaint-thumbnailer PROPERTIES AUTOMOC OFF)

install(TARGETS librepaint-thumbnailer ${INSTALL_TARGETS_DEFAULT_ARGS})
install(FILES librepaint.thumbnailer DESTINATION ${KDE_INSTALL_DATADIR}/thumbnailers)
# The shared MIME database has no type for .procreate, so the thumbnailer
# entry above would never match one. The package declares the type and its
# file name pattern only; no desktop entry lists it, so no default
# application changes.
install(FILES librepaint-procreate.xml DESTINATION ${KDE_INSTALL_MIMEDIR})

if(BUILD_TESTING)
    kis_add_test(
        LibrePaintThumbnailContractTest.cpp
        TEST_NAME LibrePaintThumbnailContractTest
        LINK_LIBRARIES
            librepaintthumbnailobjects
            Qt${QT_MAJOR_VERSION}::Test
    )
endif()
