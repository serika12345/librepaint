kis_add_library(kritasamplescreencolor MODULE KisSampleScreenColor.cpp)
target_link_libraries(kritasamplescreencolor kritaapplicationui)
install(TARGETS kritasamplescreencolor  ${KRITA_PLUGIN_INSTALL_ARGS})
install( FILES  samplescreencolor.xmlgui  DESTINATION ${KDE_INSTALL_DATADIR}/kritaplugins)
