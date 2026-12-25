set(kritatooldyna_SOURCES
    tool_dyna.cpp
    kis_tool_dyna.cpp
    )


kis_add_library(kritatooldyna MODULE ${kritatooldyna_SOURCES})

target_link_libraries(kritatooldyna kritaapplicationui)

install(TARGETS kritatooldyna  ${KRITA_PLUGIN_INSTALL_ARGS})

