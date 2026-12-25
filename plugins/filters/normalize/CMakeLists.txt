set(kritanormalize_SOURCES
    kis_normalize.cpp
)
kis_add_library(kritanormalize MODULE ${kritanormalize_SOURCES})
target_link_libraries(kritanormalize kritaapplicationui)
install(TARGETS kritanormalize  ${KRITA_PLUGIN_INSTALL_ARGS})
install( FILES
    normalize.action
DESTINATION  ${KDE_INSTALL_DATADIR}/krita/actions)
