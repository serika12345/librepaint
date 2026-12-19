kis_add_tests(
    TestNodeView.cpp
    LINK_LIBRARIES kritaapplicationui kritalayerdocker_static kritatestsdk
    )

kis_add_test(
    KisLayerTouchGestureTest.cpp
    ../KisLayerTouchGesture.cpp
    TEST_NAME KisLayerTouchGestureTest
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisLayerTouchGestureTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
