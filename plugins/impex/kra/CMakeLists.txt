set(kritakraimport_SOURCES
    kra_import.cpp
)

kis_add_library(kritakraimport MODULE ${kritakraimport_SOURCES})

target_link_libraries(kritakraimport kritaapplicationui kritalibkra)

install(TARGETS kritakraimport  ${KRITA_PLUGIN_INSTALL_ARGS})

set(kritakraexport_SOURCES
    kra_export.cpp
)

kis_add_library(kritakraexport MODULE ${kritakraexport_SOURCES})

target_link_libraries(kritakraexport kritaapplicationui kritalibkra kritaimpex)

install(TARGETS kritakraexport  ${KRITA_PLUGIN_INSTALL_ARGS})

kis_install_desktop_entries(librepaint_kra.desktop)
