kis_add_test(
    LibrePaintThumbnailContractTest.cpp
    TEST_NAME LibrePaintThumbnailContractTest
    LINK_LIBRARIES
        librepaintthumbnailobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(LibrePaintThumbnailContractTest PRIVATE
    $<$<TARGET_EXISTS:kritaclip3rdparty>:CLIP_SAMPLE="${CMAKE_SOURCE_DIR}/plugins/impex/clip/tests/data/emptyimage.clip">
)
