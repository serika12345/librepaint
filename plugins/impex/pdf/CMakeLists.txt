if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

set(kritapdfimport_SOURCES kis_pdf_import.cpp kis_pdf_import_widget.cpp )

ki18n_wrap_ui(kritapdfimport_SOURCES pdfimportwidgetbase.ui )

kis_add_library(kritapdfimport MODULE ${kritapdfimport_SOURCES})

target_link_libraries(kritapdfimport kritaapplicationui Poppler::Qt${QT_MAJOR_VERSION})

install(TARGETS kritapdfimport  DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})

install(FILES librepaint_pdf.desktop DESTINATION ${KDE_INSTALL_APPDIR})
