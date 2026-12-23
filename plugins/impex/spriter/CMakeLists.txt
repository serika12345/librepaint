# export

set(kritaspriterexport_SOURCES
    kis_spriter_export.cpp
)

kis_add_library(kritaspriterexport MODULE ${kritaspriterexport_SOURCES})

target_link_libraries(kritaspriterexport kritaapplicationui kritaimpex)

install(TARGETS kritaspriterexport  DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})

kis_install_desktop_entries(librepaint_spriter.desktop)
