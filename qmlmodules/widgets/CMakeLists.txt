set(kritaqmlwidgets_SRCS
    KisQQuickWidget.cpp
    KisQQuickPopupWidget.cpp
    kisquickwidgets.qrc

)

krita_ios_add_static_resource(kisquickwidgets)
kis_add_library(kritaqmlwidgets SHARED ${kritaqmlwidgets_SRCS})
generate_export_header(kritaqmlwidgets)

target_link_libraries(kritaqmlwidgets
    PUBLIC
        Qt::Quick
        Qt::QuickWidgets
    PRIVATE
        kritaglobal
        kritaresources
        KF${KF_MAJOR}::I18n
        Qt::Qml
        Qt::QuickControls2
)

target_compile_definitions(kritaqmlwidgets PRIVATE KRITA_QML_INSTALL_DIR="${KRITA_QML_INSTALL_DIR}")

set_target_properties(kritaqmlwidgets PROPERTIES
    VERSION ${GENERIC_KRITA_LIB_VERSION}
    SOVERSION ${GENERIC_KRITA_LIB_SOVERSION}
)

install(TARGETS kritaqmlwidgets ${KRITA_INSTALL_TARGETS_DEFAULT_ARGS})

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
