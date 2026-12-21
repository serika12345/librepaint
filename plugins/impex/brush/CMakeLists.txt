if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

set(kritabrushexport_PART_SRCS
    kis_brush_export.cpp
    KisWdgOptionsBrush.cpp
    KisAnimatedBrushAnnotation.cpp
    )

ki18n_wrap_ui(kritabrushexport_PART_SRCS  wdg_export_gih.ui)

kis_add_library(kritabrushexport MODULE ${kritabrushexport_PART_SRCS})

target_link_libraries(kritabrushexport kritaapplication kritalibbrush kritalibpaintop kritaapplicationui kritaimpex)

install(TARGETS kritabrushexport  DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})

set(kritabrushimport_PART_SRCS
    kis_brush_import.cpp
    KisAnimatedBrushAnnotation.cpp
    )

ki18n_wrap_ui(kritabrushimport_PART_SRCS )

kis_add_library(kritabrushimport MODULE ${kritabrushimport_PART_SRCS})

target_link_libraries(kritabrushimport kritalibbrush kritaapplicationui)

install(TARGETS kritabrushimport  DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})

install(FILES librepaint_brush.desktop  DESTINATION ${KDE_INSTALL_APPDIR})
