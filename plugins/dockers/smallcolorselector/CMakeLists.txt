set(KRITA_smallCOLORSELECTOR_SOURCES
    smallcolorselector.cc
    smallcolorselector_dock.cc
    kis_small_color_widget.cc
    KisGLImageF16.cpp
    KisGLImageWidget.cpp
    KisClickableGLImageWidget.cpp
    )

set(small_color_selector_QRCS
    ${CMAKE_CURRENT_SOURCE_DIR}/kis_gl_image_widget.qrc
    CACHE INTERNAL "small_color_selector_QRCS"
)
qt_add_resources(KRITA_smallCOLORSELECTOR_SOURCES ${small_color_selector_QRCS})
krita_ios_add_static_resource(kis_gl_image_widget)

kis_add_library(kritasmallcolorselector MODULE ${KRITA_smallCOLORSELECTOR_SOURCES})

if (QT_MAJOR_VERSION STREQUAL "6")
    target_link_libraries(kritasmallcolorselector kritaapplication kritaapplicationui Qt6::OpenGLWidgets)
else()
    target_link_libraries(kritasmallcolorselector kritaapplication kritaapplicationui)
endif()

install(TARGETS kritasmallcolorselector  ${KRITA_PLUGIN_INSTALL_ARGS})
