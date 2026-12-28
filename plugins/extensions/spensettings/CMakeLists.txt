set(kritaspensettings_SOURCES
    SPenSettings.cpp
    KisSPenSettings.cpp
    )

ki18n_wrap_ui(kritaspensettings_SOURCES
    wdg_spensettings.ui
    )

qt_add_resources(kritaspensettings_SOURCES
    spensettings.qrc
)

kis_add_library(kritaspensettings MODULE ${kritaspensettings_SOURCES})
target_link_libraries(kritaspensettings kritainputui kritaapplicationui)
install(TARGETS kritaspensettings  ${KRITA_PLUGIN_INSTALL_ARGS})

install( FILES  SPenSettings.action  DESTINATION ${KDE_INSTALL_DATADIR}/krita/actions)

install( FILES  spen-remote.svg
                DESTINATION ${KDE_INSTALL_DATADIR}/krita/pics)
