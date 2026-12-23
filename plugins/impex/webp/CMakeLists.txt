if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

set(kritawebpexport_SOURCES
    kis_wdg_options_webp.cpp
    kis_webp_export.cpp
)
ki18n_wrap_ui(kritawebpexport_SOURCES kis_wdg_options_webp.ui)

kis_add_library(kritawebpexport MODULE ${kritawebpexport_SOURCES})
# The MinGW libwebp exports part of libwebpmux in its import library, and the
# Windows build prepares a complete one. Remove the override when the Windows
# libwebp package ships a complete import library.
if(WIN32 AND DEFINED ENV{KRITA_WEBP_MUX_LIBRARY})
    set(KRITA_WEBP_MUX_LIBRARY "$ENV{KRITA_WEBP_MUX_LIBRARY}")
else()
    set(KRITA_WEBP_MUX_LIBRARY WebP::libwebpmux)
endif()
target_link_libraries(kritawebpexport kritaapplicationui kritalibkra kritaimpex WebP::webp ${KRITA_WEBP_MUX_LIBRARY})

install(TARGETS kritawebpexport  DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})


set(kritawebpimport_SOURCES
    kis_webp_import.cpp
)

kis_add_library(kritawebpimport MODULE ${kritawebpimport_SOURCES})
target_link_libraries(kritawebpimport kritaapplicationui WebP::webp WebP::webpdemux)

install(TARGETS kritawebpimport DESTINATION ${KRITA_PLUGIN_INSTALL_DIR})

install(FILES librepaint_webp.desktop DESTINATION ${KDE_INSTALL_APPDIR})
