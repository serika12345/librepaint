set(kritatoolencloseandfill_SOURCES
    KisToolEncloseAndFill.cpp
    KisToolEncloseAndFillPlugin.cpp
    subtools/KisRectangleEnclosingProducer.cpp
    subtools/KisEllipseEnclosingProducer.cpp
    subtools/KisPathEnclosingProducer.cpp
    subtools/KisLassoEnclosingProducer.cpp
    subtools/KisToolBasicBrushBase.cpp
    subtools/KisBrushEnclosingProducer.cpp
    )

kis_add_library(kritatoolencloseandfill MODULE ${kritatoolencloseandfill_SOURCES})

target_link_libraries(kritatoolencloseandfill
    kritaapplication
    kritaapplicationui
    kritatools
    kritabasicflakes
    kritapainting
)

install(TARGETS kritatoolencloseandfill  ${KRITA_PLUGIN_INSTALL_ARGS})

install( FILES KisToolEncloseAndFill.action DESTINATION  ${KDE_INSTALL_DATADIR}/krita/actions)
