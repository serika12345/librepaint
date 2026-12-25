set(kritafilterop_SOURCES
    filterop.cpp
    kis_filterop.cpp
    kis_filterop_settings.cpp
    kis_filterop_settings_widget.cpp
    )


kis_add_library(kritafilterop MODULE ${kritafilterop_SOURCES})

target_link_libraries(kritafilterop kritalibpaintop)

install(TARGETS kritafilterop  ${KRITA_PLUGIN_INSTALL_ARGS})
install( FILES
    krita-filterop.png
    DESTINATION ${KDE_INSTALL_DATADIR}/krita/images)
