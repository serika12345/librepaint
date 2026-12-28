if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

set(LIB_PSD_SRCS 
    psd_colormode_block.cpp
    psd_image_data.cpp
)

kis_add_library( kritapsd_static STATIC ${LIB_PSD_SRCS})

target_link_libraries( kritapsd_static PUBLIC kritaimage kritapsd)

#
# import
#

set(kritapsdimport_SOURCES
    psd_import.cc
    psd_loader.cpp
)

kis_add_library(kritapsdimport MODULE ${kritapsdimport_SOURCES})

target_link_libraries(kritapsdimport kritapsd_static kritaglobal kritaapplicationui KF${KF_MAJOR}::I18n)

install(TARGETS kritapsdimport ${KRITA_PLUGIN_INSTALL_ARGS})

#
# export
#

set(kritapsdexport_SOURCES
    psd_export.cc
    psd_saver.cpp
)

kis_add_library(kritapsdexport MODULE ${kritapsdexport_SOURCES})

target_link_libraries(kritapsdexport kritapsd_static kritaapplicationui kritapsd kritaimpex)

install(TARGETS kritapsdexport ${KRITA_PLUGIN_INSTALL_ARGS})

kis_install_desktop_entries(librepaint_psd.desktop)
