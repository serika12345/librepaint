# System integration of macOS and iPadOS for .kra, .krz and .ora documents.
# Both systems get the Quick Look thumbnail extension. macOS adds the Quick
# Look preview extension and the Spotlight importer, and its thumbnails and
# previews also cover .procreate and .clip documents. The parts read the previews and the metadata stored
# in the document, and link only system libraries so that they start quickly
# inside their sandboxes. The deployment scripts sign the macOS extensions
# with common/appex_sandbox.entitlements; the iPadOS installers sign the
# extension with its own provisioning profile.

if(IOS)
    set(LIBREPAINT_INTEGRATION_BUNDLE_ID "local.librepaint.ipad${LIBREPAINT_CHANNEL_ID_SUFFIX}")
else()
    set(LIBREPAINT_INTEGRATION_BUNDLE_ID "local.librepaint.macos${LIBREPAINT_CHANNEL_ID_SUFFIX}")
endif()
set(LIBREPAINT_INTEGRATION_APP_NAME "LibrePaint${LIBREPAINT_CHANNEL_NAME_SUFFIX}")
set(LIBREPAINT_INTEGRATION_COPYRIGHT
    "Copyright 1999-2026 The Krita Developers; LibrePaint modifications copyright 2026 LibrePaint contributors")
set(LIBREPAINT_INTEGRATION_APP_CONTENTS "bin/LibrePaint.app/Contents")

# The extensions link the zlib of the operating system, which every macOS
# installation has in its shared cache. The SDK of the Nix toolchain omits
# its linker stub, so common/libz.tbd declares the symbols that minizip uses.
# A zlib from the dependency closure would be outside the sandbox of the
# extensions until the release deployment bundles it. The iPadOS SDK has the
# linker stub.
if(IOS)
    set(LIBREPAINT_INTEGRATION_ZLIB z)
else()
    set(LIBREPAINT_INTEGRATION_ZLIB ${CMAKE_CURRENT_SOURCE_DIR}/common/libz.tbd)
endif()

add_library(librepaintstoredpreview STATIC
    3rdparty/ioapi.c
    3rdparty/unzip.c
    unzipTask/UnzipTask.m
    LibrePaintStoredPreview.m
)
target_compile_definitions(librepaintstoredpreview PRIVATE NOUNCRYPT)
if(NOT IOS)
    # .clip documents keep their preview in an SQLite database. Only the
    # header comes from the dependency closure: like zlib, the library is the
    # one of the operating system.
    find_package(SQLite3 REQUIRED)
    set(_clip_preview ${CMAKE_SOURCE_DIR}/plugins/impex/clip/storedpreview)
    target_sources(librepaintstoredpreview PRIVATE ${_clip_preview}/clipstoredpreview.c)
    target_include_directories(librepaintstoredpreview PRIVATE ${_clip_preview} ${SQLite3_INCLUDE_DIRS})
    target_compile_definitions(librepaintstoredpreview PRIVATE LIBREPAINT_CLIP_PREVIEW)
    target_link_libraries(librepaintstoredpreview PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/common/libsqlite3.tbd)
endif()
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
    if(IOS)
        # The packaging takes the application from the build tree, so the
        # extension is linked into the bundle of the application there.
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "$<TARGET_BUNDLE_DIR:krita>/PlugIns"
        )
        add_dependencies(krita ${target})
    else()
        install(TARGETS ${target} BUNDLE DESTINATION ${LIBREPAINT_INTEGRATION_APP_CONTENTS}/PlugIns)
    endif()
endfunction()

if(IOS)
    set(LIBREPAINT_THUMBNAIL_INFO_PLIST thumbnail/Info.ios.plist.in)
else()
    set(LIBREPAINT_THUMBNAIL_INFO_PLIST thumbnail/Info.plist.in)
endif()
librepaint_add_app_extension(librepaint-thumbnail-extension LibrePaintThumbnail
    thumbnail/LibrePaintThumbnailProvider.m
    ${LIBREPAINT_THUMBNAIL_INFO_PLIST}
    "-framework QuickLookThumbnailing"
    "-framework ImageIO"
    "-framework CoreGraphics"
)

if(IOS)
    return()
endif()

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
    file(MAKE_DIRECTORY ${_fixtures}/src/Thumbnails ${_fixtures}/src/QuickLook)
    file(WRITE ${_fixtures}/src/preview.png "preview.png")
    file(WRITE ${_fixtures}/src/Thumbnails/thumbnail.png "Thumbnails/thumbnail.png")
    file(WRITE ${_fixtures}/src/QuickLook/Thumbnail.png "QuickLook/Thumbnail.png")
    file(WRITE ${_fixtures}/src/Document.archive "archive")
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
    _librepaint_preview_fixture(compressed.krz maindoc.xml preview.png)
    _librepaint_preview_fixture(artwork.procreate Document.archive QuickLook/Thumbnail.png)
    _librepaint_preview_fixture(no-preview.procreate Document.archive)
    file(COPY_FILE ${CMAKE_SOURCE_DIR}/plugins/impex/clip/tests/data/emptyimage.clip ${_fixtures}/artwork.clip)
    file(WRITE ${_fixtures}/no-preview.clip "CSFCHUNK")
    # Documents with and without the attributes that form the creator shown
    # by Spotlight.
    set(_attributes_versioned "editor=\"Krita\" kritaVersion=\"5.2.0\"")
    set(_attributes_unversioned "editor=\"Krita\"")
    set(_attributes_anonymous "")
    foreach(_creator versioned unversioned anonymous)
        file(WRITE ${_fixtures}/src/maindoc.xml
            "<DOC ${_attributes_${_creator}}><IMAGE width=\"2\" height=\"3\" colorspacename=\"RGBA\"/></DOC>")
        _librepaint_preview_fixture(${_creator}.kra maindoc.xml)
    endforeach()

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

    add_executable(LibrePaintSpotlightCreatorContractTest
        tests/LibrePaintSpotlightCreatorContractTest.m
        spotlight/GetMetadataForFile.m
    )
    set_source_files_properties(tests/LibrePaintSpotlightCreatorContractTest.m
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
    )
    target_link_libraries(LibrePaintSpotlightCreatorContractTest
        PRIVATE
            librepaintstoredpreview
            "-framework CoreServices"
            "-framework CoreData"
    )
    set_target_properties(LibrePaintSpotlightCreatorContractTest PROPERTIES AUTOMOC OFF)
    add_test(
        NAME LibrePaintSpotlightCreatorContractTest
        COMMAND LibrePaintSpotlightCreatorContractTest ${_fixtures}
    )
endif()
