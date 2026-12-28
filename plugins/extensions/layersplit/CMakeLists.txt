set(kritalayersplit_SOURCES
    layersplit.cpp
    dlg_layersplit.cpp
    wdg_layersplit.cpp
    )

ki18n_wrap_ui(kritalayersplit_SOURCES
    wdg_layersplit.ui
    )

kis_add_library(kritalayersplit MODULE ${kritalayersplit_SOURCES})
target_link_libraries(kritalayersplit kritaapplication kritaapplicationui)
install(TARGETS kritalayersplit  ${KRITA_PLUGIN_INSTALL_ARGS})
install( FILES  layersplit.xmlgui  DESTINATION ${KDE_INSTALL_DATADIR}/kritaplugins)
