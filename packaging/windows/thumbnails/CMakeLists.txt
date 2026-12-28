# Explorer thumbnails of .procreate and .clip files: COM servers that hand
# Explorer the PNG that the other application stored inside the document. This
# project is separate from the application, so an edit here does not rebuild
# it. A Windows build makes the DLLs; a build for the build host makes the
# tests of the readers.

cmake_minimum_required(VERSION 3.19)
project(librepaint-thumbnails LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_compile_options(-Wall -Werror)

set(SQLITE_AMALGAMATION_DIR "" CACHE PATH "Directory of sqlite3.c and sqlite3.h")
find_package(ZLIB REQUIRED)

# The macOS extensions compile the same reader.
set(repository ${CMAKE_CURRENT_SOURCE_DIR}/../../..)
set(clip_reader ${repository}/libs/ui/utils/clipstoredpreview)
add_library(clipreader STATIC
    ${clip_reader}/clipstoredpreview.c
    ${SQLITE_AMALGAMATION_DIR}/sqlite3.c
)
set_source_files_properties(${SQLITE_AMALGAMATION_DIR}/sqlite3.c PROPERTIES
    COMPILE_OPTIONS -w
    COMPILE_DEFINITIONS "SQLITE_OMIT_LOAD_EXTENSION;SQLITE_THREADSAFE=1"
)
target_include_directories(clipreader PUBLIC ${clip_reader} PRIVATE ${SQLITE_AMALGAMATION_DIR})

if(WIN32)
    # The libraries and the C++ runtime are linked statically, so Explorer
    # loads no further DLL from the installation.
    function(add_thumbnail_provider format source)
        set(target librepaint-${format}-thumbnail64)
        add_library(${target} SHARED StoredThumbnailServer.cpp ${source}.cpp ${source}.def)
        set_target_properties(${target} PROPERTIES PREFIX "")
        target_compile_definitions(${target} PRIVATE UNICODE _UNICODE)
        target_link_options(${target} PRIVATE -static -static-libgcc -static-libstdc++)
        target_link_libraries(${target} PRIVATE ${ARGN} ole32 uuid windowscodecs gdi32)
        install(TARGETS ${target} RUNTIME DESTINATION .)
    endfunction()
    add_thumbnail_provider(procreate LibrePaintProcreateThumbnail ZLIB::ZLIB)
    add_thumbnail_provider(clip LibrePaintClipThumbnail clipreader)
else()
    enable_testing()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    add_executable(StoredThumbnailArchiveTest StoredThumbnailArchiveTest.cpp)
    target_link_libraries(StoredThumbnailArchiveTest PRIVATE ZLIB::ZLIB)
    add_test(NAME MakeTestArchives
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/make_test_archives.py)
    add_test(NAME StoredThumbnailArchiveTest COMMAND StoredThumbnailArchiveTest)
    set_tests_properties(MakeTestArchives PROPERTIES FIXTURES_SETUP archives)
    set_tests_properties(StoredThumbnailArchiveTest PROPERTIES FIXTURES_REQUIRED archives)

    # The test damages the document, and the sanitizers find a read outside
    # the buffers of the reader.
    set(sanitizers -fsanitize=address,undefined -fno-sanitize-recover=undefined)
    target_compile_options(clipreader PUBLIC ${sanitizers})
    target_link_options(clipreader PUBLIC ${sanitizers})
    add_executable(ClipStoredPreviewTest ClipStoredPreviewTest.cpp)
    target_link_libraries(ClipStoredPreviewTest PRIVATE clipreader)
    add_test(NAME ClipStoredPreviewTest
        COMMAND ClipStoredPreviewTest ${repository}/plugins/impex/clip/tests/data/emptyimage.clip)
endif()
