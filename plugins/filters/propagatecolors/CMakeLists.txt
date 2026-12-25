set(kritapropagatecolors_SOURCES
    KisPropagateColorsFilter.cpp
    KisPropagateColorsFilterConfiguration.cpp
    KisPropagateColorsConfigWidget.cpp
    KisPropagateColorsFilterPlugin.cpp
)

kis_add_library(kritapropagatecolors MODULE ${kritapropagatecolors_SOURCES})

target_link_libraries(kritapropagatecolors kritaapplicationui)

install(
    TARGETS
    kritapropagatecolors
    ${KRITA_PLUGIN_INSTALL_ARGS}
)

install(
    FILES
    propagatecolors.action
    DESTINATION
    ${KDE_INSTALL_DATADIR}/krita/actions
)
