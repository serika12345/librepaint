# export

set(kritaspriterexport_SOURCES
    kis_spriter_export.cpp
)

kis_add_library(kritaspriterexport MODULE ${kritaspriterexport_SOURCES})

target_link_libraries(kritaspriterexport kritaapplicationui kritaimpex)

install(TARGETS kritaspriterexport  ${KRITA_PLUGIN_INSTALL_ARGS})

kis_install_desktop_entries(librepaint_spriter.desktop)
