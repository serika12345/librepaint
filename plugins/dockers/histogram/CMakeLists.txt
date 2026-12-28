set(KRITA_HISTOGRAMDOCKER_SOURCES
    histogramdocker.cpp
    histogramdocker_dock.cpp
    histogramdockerwidget.cpp
    HistogramComputationStrokeStrategy.cpp)

kis_add_library(kritahistogramdocker MODULE ${KRITA_HISTOGRAMDOCKER_SOURCES})
target_link_libraries(kritahistogramdocker kritaapplicationui)
install(TARGETS kritahistogramdocker  ${KRITA_PLUGIN_INSTALL_ARGS})
