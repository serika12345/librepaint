# GMic bindings exposure.
set(kritaqmicinterface_SOURCES
    kis_qmic_import_tools.cpp
    kis_qmic_interface.cpp
    kis_qmic_plugin_interface.cpp
    kis_qmic_simple_convertor.cpp
    kis_qmic_synchronize_layers_command.cpp
)


set(kritaqmicinterface_HEADERS
    kis_qmic_interface.h
    kis_qmic_plugin_interface.h
    ${CMAKE_CURRENT_BINARY_DIR}/kritaqmicinterface_export.h
)

kis_add_library(kritaqmicinterface SHARED ${kritaqmicinterface_SOURCES})
generate_export_header(kritaqmicinterface)
target_link_libraries(kritaqmicinterface kritaapplicationui kritaimage)

# The desktop packages build G'MIC-Qt against the installed headers. The
# mobile packages build it in this tree, and the iPadOS bundle would carry an
# installed include folder.
if(NOT ANDROID AND NOT IOS)
    set_target_properties(kritaqmicinterface
        PROPERTIES
        PUBLIC_HEADER "${kritaqmicinterface_HEADERS}"
    )
endif()

set_target_properties(kritaqmicinterface PROPERTIES
    VERSION ${GENERIC_KRITA_LIB_VERSION} SOVERSION ${GENERIC_KRITA_LIB_SOVERSION}
)

install(TARGETS kritaqmicinterface ${KRITA_INSTALL_TARGETS_DEFAULT_ARGS}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

set(kritaqmic_SOURCES 
    QMic.cpp
)

ki18n_wrap_ui (
    kritaqmic_SOURCES
)

kis_add_library(kritaqmic MODULE ${kritaqmic_SOURCES})
target_link_libraries(kritaqmic kritaqmicinterface)

install(TARGETS kritaqmic LIBRARY ${KRITA_PLUGIN_INSTALL_ARGS})

# The desktop packages build G'MIC-Qt after the application; the mobile
# packages build it here from the same source.
set(LIBREPAINT_GMIC_SOURCE_DIR "" CACHE PATH "Source of G'MIC with gmic-qt, compiled into the Android and iPadOS packages")
if(ANDROID OR IOS)
    if(LIBREPAINT_GMIC_SOURCE_DIR)
        add_subdirectory(gmicqt)
    elseif(KRITA_REQUIRE_DISTRIBUTION_FEATURES)
        message(FATAL_ERROR "KRITA_REQUIRE_DISTRIBUTION_FEATURES: LIBREPAINT_GMIC_SOURCE_DIR is not set")
    endif()
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
