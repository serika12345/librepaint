if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

set(libkritaconverter_LIB_SRCS
    jp2_converter.cc
)

set(kritajp2import_SOURCES
    jp2_import.cc
    ${libkritaconverter_LIB_SRCS}
)

kis_add_library(kritajp2import MODULE ${kritajp2import_SOURCES})

target_link_libraries(kritajp2import kritaapplicationui OpenJPEG::openjp2)

install(TARGETS kritajp2import DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})

install(FILES librepaint_jp2.desktop DESTINATION ${KDE_INSTALL_APPDIR})
