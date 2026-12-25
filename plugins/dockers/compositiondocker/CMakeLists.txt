set(KRITA_COMPOSITIONDOCKER_SOURCES compositionmodel.cpp compositiondocker.cpp compositiondocker_dock.cpp )

ki18n_wrap_ui(KRITA_COMPOSITIONDOCKER_SOURCES
    wdgcompositiondocker.ui
)

kis_add_library(kritacompositiondocker MODULE ${KRITA_COMPOSITIONDOCKER_SOURCES})
target_link_libraries(kritacompositiondocker kritaapplication kritaapplicationui)
install(TARGETS kritacompositiondocker ${KRITA_PLUGIN_INSTALL_ARGS})
