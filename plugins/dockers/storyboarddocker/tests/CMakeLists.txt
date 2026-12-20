kis_add_tests(
    StoryboardModelTest.cpp
    StoryboardTimelineSyncTest.cpp
    LINK_LIBRARIES kritastoryboarddocker_static kritaapplicationui kritatestsdk
    )

# The contract compares the PDF pages with the ones QPrinter writes.
kis_add_test(
    StoryboardPdfExportContractTest.cpp
    TEST_NAME StoryboardPdfExportContractTest
    LINK_LIBRARIES
        kritastoryboarddocker_static
        Qt${QT_MAJOR_VERSION}::PrintSupport
        Qt${QT_MAJOR_VERSION}::Test
    )
