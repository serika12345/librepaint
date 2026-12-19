# macOS system integration for .kra, .krz and .ora documents: the Finder
# thumbnail and the Quick Look preview (application extensions) and the
# Spotlight importer. They read the previews and the metadata stored in the
# document, and link only system libraries so that they start quickly inside
# their sandboxes. The deployment scripts sign the extensions with
# common/appex_sandbox.entitlements.

set(LIBREPAINT_INTEGRATION_BUNDLE_ID "local.librepaint.macos${LIBREPAINT_CHANNEL_ID_SUFFIX}")
set(LIBREPAINT_INTEGRATION_APP_NAME "LibrePaint${LIBREPAINT_CHANNEL_NAME_SUFFIX}")
set(LIBREPAINT_INTEGRATION_COPYRIGHT
    "Copyright 1999-2026 The Krita Developers; LibrePaint modifications copyright 2026 LibrePaint contributors")
set(LIBREPAINT_INTEGRATION_APP_CONTENTS "bin/LibrePaint.app/Contents")

# The extensions link the zlib of the operating system, which every macOS
# installation has in its shared cache. The SDK of the Nix toolchain omits
# its linker stub, so common/libz.tbd declares the symbols that minizip uses.
# A zlib from the dependency closure would be outside the sandbox of the
# extensions until the release deployment bundles it.
set(LIBREPAINT_INTEGRATION_ZLIB ${CMAKE_CURRENT_SOURCE_DIR}/common/libz.tbd)

add_library(librepaintstoredpreview STATIC
    3rdparty/ioapi.c
    3rdparty/unzip.c
    unzipTask/UnzipTask.m
    LibrePaintStoredPreview.m
)
target_compile_definitions(librepaintstoredpreview PRIVATE NOUNCRYPT)
target_compile_options(librepaintstoredpreview PRIVATE -fapplication-extension)
set_source_files_properties(3rdparty/ioapi.c 3rdparty/unzip.c PROPERTIES COMPILE_OPTIONS "-w")
set_source_files_properties(unzipTask/UnzipTask.m LibrePaintStoredPreview.m
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
)
target_include_directories(librepaintstoredpreview
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/unzipTask
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty
)
target_link_libraries(librepaintstoredpreview
    PUBLIC
        "-framework Foundation"
        ${LIBREPAINT_INTEGRATION_ZLIB}
)
# Drop the libraries that the toolchain adds to every link without a symbol
# in use; the products then load only system libraries.
target_link_options(librepaintstoredpreview PUBLIC -Wl,-dead_strip_dylibs)
set_target_properties(librepaintstoredpreview PROPERTIES AUTOMOC OFF)

function(librepaint_add_app_extension target output_name source plist)
    configure_file(${plist} ${CMAKE_CURRENT_BINARY_DIR}/${output_name}-Info.plist @ONLY)
    add_executable(${target} MACOSX_BUNDLE ${source})
    set_source_files_properties(${source} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_compile_options(${target} PRIVATE -fapplication-extension)
    target_link_options(${target} PRIVATE -fapplication-extension -e _NSExtensionMain)
    target_link_libraries(${target} PRIVATE librepaintstoredpreview ${ARGN})
    set_target_properties(${target} PROPERTIES
        AUTOMOC OFF
        OUTPUT_NAME ${output_name}
        BUNDLE_EXTENSION appex
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_BINARY_DIR}/${output_name}-Info.plist
        INSTALL_RPATH ""
        BUILD_WITH_INSTALL_RPATH TRUE
    )
    install(TARGETS ${target} BUNDLE DESTINATION ${LIBREPAINT_INTEGRATION_APP_CONTENTS}/PlugIns)
endfunction()

librepaint_add_app_extension(librepaint-thumbnail-extension LibrePaintThumbnail
    thumbnail/LibrePaintThumbnailProvider.m
    thumbnail/Info.plist.in
    "-framework QuickLookThumbnailing"
    "-framework ImageIO"
    "-framework CoreGraphics"
)

librepaint_add_app_extension(librepaint-preview-extension LibrePaintPreview
    preview/LibrePaintPreviewProvider.m
    preview/Info.plist.in
    "-framework Quartz"
    "-framework UniformTypeIdentifiers"
    "-framework ImageIO"
    "-framework CoreGraphics"
)

configure_file(spotlight/Info.plist.in ${CMAKE_CURRENT_BINARY_DIR}/LibrePaintSpotlight-Info.plist @ONLY)
add_library(librepaint-spotlight-importer MODULE
    spotlight/GetMetadataForFile.m
    spotlight/main.c
)
set_source_files_properties(spotlight/GetMetadataForFile.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(librepaint-spotlight-importer
    PRIVATE
        librepaintstoredpreview
        "-framework CoreFoundation"
        "-framework CoreServices"
        "-framework CoreData"
)
# Spotlight looks the factory function up by the name in Info.plist, so it
# stays exported although the project hides symbols by default.
set_target_properties(librepaint-spotlight-importer PROPERTIES
    C_VISIBILITY_PRESET default
    OBJC_VISIBILITY_PRESET default
    AUTOMOC OFF
    OUTPUT_NAME LibrePaintSpotlight
    BUNDLE TRUE
    BUNDLE_EXTENSION mdimporter
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_BINARY_DIR}/LibrePaintSpotlight-Info.plist
    INSTALL_RPATH ""
    BUILD_WITH_INSTALL_RPATH TRUE
)
install(TARGETS librepaint-spotlight-importer
    LIBRARY DESTINATION ${LIBREPAINT_INTEGRATION_APP_CONTENTS}/Library/Spotlight
)

if(BUILD_TESTING)
    # Archives with every combination of stored previews that the selection
    # rule distinguishes. Each entry holds its own name as content.
    set(_fixtures ${CMAKE_CURRENT_BINARY_DIR}/stored-preview-fixtures)
    file(REMOVE_RECURSE ${_fixtures})
    file(MAKE_DIRECTORY ${_fixtures}/src/Thumbnails)
    file(WRITE ${_fixtures}/src/preview.png "preview.png")
    file(WRITE ${_fixtures}/src/Thumbnails/thumbnail.png "Thumbnails/thumbnail.png")
    file(WRITE ${_fixtures}/src/mergedimage.png "mergedimage.png")
    file(WRITE ${_fixtures}/src/maindoc.xml "<DOC/>")
    function(_librepaint_preview_fixture name)
        execute_process(
            COMMAND ${CMAKE_COMMAND} -E tar cf ${_fixtures}/${name} --format=zip -- ${ARGN}
            WORKING_DIRECTORY ${_fixtures}/src
            RESULT_VARIABLE _result
        )
        if(NOT _result EQUAL 0)
            message(FATAL_ERROR "could not create the stored preview fixture ${name}")
        endif()
    endfunction()
    _librepaint_preview_fixture(all.kra maindoc.xml preview.png Thumbnails/thumbnail.png mergedimage.png)
    _librepaint_preview_fixture(openraster.ora Thumbnails/thumbnail.png mergedimage.png)
    _librepaint_preview_fixture(merged-only.kra maindoc.xml mergedimage.png)
    _librepaint_preview_fixture(thumbnail-only.ora Thumbnails/thumbnail.png)
    _librepaint_preview_fixture(no-preview.kra maindoc.xml)

    add_executable(LibrePaintStoredPreviewContractTest tests/LibrePaintStoredPreviewContractTest.m)
    set_source_files_properties(tests/LibrePaintStoredPreviewContractTest.m
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
    )
    target_link_libraries(LibrePaintStoredPreviewContractTest PRIVATE librepaintstoredpreview)
    set_target_properties(LibrePaintStoredPreviewContractTest PROPERTIES AUTOMOC OFF)
    add_test(
        NAME LibrePaintStoredPreviewContractTest
        COMMAND LibrePaintStoredPreviewContractTest ${_fixtures}
    )
endif()
