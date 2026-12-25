set(KRITA_CHANNELDOCKER_SOURCES
    channelmodel.cpp
    channeldocker.cpp
    channeldocker_dock.cpp
    ChannelDockerWidget.cpp
    KisChannelsThumbnailsStrokeStrategy.cpp
)
kis_add_library(kritachanneldocker MODULE ${KRITA_CHANNELDOCKER_SOURCES})
target_link_libraries(kritachanneldocker kritaapplication kritaapplicationui)
install(TARGETS kritachanneldocker  ${KRITA_PLUGIN_INSTALL_ARGS})
