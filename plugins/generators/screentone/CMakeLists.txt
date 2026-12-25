set(kritascreentonegenerator_SOURCES
    KisScreentoneGenerator.cpp
    KisScreentoneConfigWidget.cpp
    KisScreentoneScreentoneFunctions.cpp
    KisScreentoneBrightnessContrastFunctions.cpp
    KisScreentoneGeneratorPlugin.cpp
    KisScreentoneGeneratorConfiguration.cpp
    KisScreentoneGeneratorTemplate.cpp
    )
ki18n_wrap_ui(kritascreentonegenerator_SOURCES
    KisScreentoneConfigWidget.ui
    )

kis_add_library(kritascreentonegenerator MODULE ${kritascreentonegenerator_SOURCES})
target_link_libraries(kritascreentonegenerator kritaapplicationui)
install(TARGETS kritascreentonegenerator ${KRITA_PLUGIN_INSTALL_ARGS})

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
