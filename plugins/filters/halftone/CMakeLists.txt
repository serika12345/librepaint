set(kritahalftone_SOURCES
    KisHalftoneFilter.cpp
    KisHalftoneFilterConfiguration.cpp
    KisHalftoneConfigWidget.cpp
    KisHalftoneConfigPageWidget.cpp
)

ki18n_wrap_ui(kritahalftone_SOURCES
    KisHalftoneConfigWidget.ui
    KisHalftoneConfigPageWidget.ui
)

kis_add_library(kritahalftone MODULE ${kritahalftone_SOURCES})
target_link_libraries(kritahalftone kritaapplicationui)
install(TARGETS kritahalftone ${KRITA_PLUGIN_INSTALL_ARGS})
install( FILES
    halftone.action
DESTINATION  ${KDE_INSTALL_DATADIR}/krita/actions)
