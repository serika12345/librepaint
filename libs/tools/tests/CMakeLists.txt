kis_add_tests(
    TestToolCoreContract.cpp
    LINK_LIBRARIES kritatools Qt${QT_MAJOR_VERSION}::Test
)

kis_add_test(
    DeselectShapesActivationPolicyContractTest.cpp
    LINK_LIBRARIES
        kritatoolsdelegatedtoolpolicyobjects
        kritaflake
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Widgets
)
target_include_directories(DeselectShapesActivationPolicyContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
    ${CMAKE_SOURCE_DIR}/libs/flake
    ${CMAKE_BINARY_DIR}/libs/flake
    ${CMAKE_SOURCE_DIR}/libs/flake/tests
)
target_compile_definitions(DeselectShapesActivationPolicyContractTest PRIVATE
    kritaflake_EXPORTS
    kritatools_EXPORTS
)

kis_add_test(
    KisToolActionContractTest.cpp
    LINK_LIBRARIES
        kritatoolactionmappingobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Gui
        Qt${QT_MAJOR_VERSION}::Widgets
        Qt${QT_MAJOR_VERSION}::Xml
        KF${KF_MAJOR}::I18n
        Boost::boost
        ${LINK_OPENEXR_LIB}
)
target_include_directories(KisToolActionContractTest PRIVATE
    ${CMAKE_SOURCE_DIR}/libs
    ${CMAKE_SOURCE_DIR}/libs/tools
    ${CMAKE_BINARY_DIR}/libs/tools
    ${CMAKE_SOURCE_DIR}/libs/flake
    ${CMAKE_BINARY_DIR}/libs/flake
    ${CMAKE_SOURCE_DIR}/libs/flake/resources
    ${CMAKE_SOURCE_DIR}/libs/global
    ${CMAKE_BINARY_DIR}/libs/global
    ${CMAKE_SOURCE_DIR}/libs/image
    ${CMAKE_BINARY_DIR}/libs/image
    ${CMAKE_SOURCE_DIR}/libs/pigment
    ${CMAKE_BINARY_DIR}/libs/pigment
    ${CMAKE_SOURCE_DIR}/libs/pigment/compositeops
    ${CMAKE_SOURCE_DIR}/libs/pigment/resources
    ${CMAKE_SOURCE_DIR}/libs/resources
    ${CMAKE_BINARY_DIR}/libs/resources
)
target_compile_definitions(KisToolActionContractTest PRIVATE
    kritaflake_EXPORTS
    kritaglobal_EXPORTS
    kritaimage_EXPORTS
    kritapigment_EXPORTS
    kritaresources_EXPORTS
    kritatools_EXPORTS
)





kis_add_test(
    KisSpeedSmootherContractTest.cpp
    LINK_LIBRARIES
        kritatoolsspeedsmootherobjects
        kritaglobalfilteredrollingmeanobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisSpeedSmootherContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisStrokePredictionContractTest.cpp
    LINK_LIBRARIES
        kritatoolsstrokepredictionobjects
        kritatoolsstrokepredictionhorizonobjects
        kritaglobalpredictionhorizonobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisStrokePredictionContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisLinearStrokePredictorContractTest.cpp
    LINK_LIBRARIES
        kritatoolsstrokepredictionobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisLinearStrokePredictorContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisKalmanStrokePredictorContractTest.cpp
    LINK_LIBRARIES
        kritatoolsstrokepredictionobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisKalmanStrokePredictorContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisTfliteMiniModelContractTest.cpp
    LINK_LIBRARIES
        kritatoolsstrokepredictionobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisTfliteMiniModelContractTest PRIVATE
    kritatools_EXPORTS
    AOSP_MODEL_PATH="${CMAKE_SOURCE_DIR}/krita/data/predictor/motion_predictor_model.tflite"
    AOSP_MODEL_REFERENCE_CSV="${CMAKE_SOURCE_DIR}/libs/tools/tests/data/aosp_model_reference.csv"
)

kis_add_test(
    KisPlatformStrokePredictorContractTest.cpp
    LINK_LIBRARIES
        kritatoolsstrokepredictionobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisPlatformStrokePredictorContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisAospModelStrokePredictorContractTest.cpp
    LINK_LIBRARIES
        kritaapplicationui
        kritatools
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisAospModelStrokePredictorContractTest PRIVATE
    kritatools_EXPORTS
    AOSP_MODEL_PATH="${CMAKE_SOURCE_DIR}/krita/data/predictor/motion_predictor_model.tflite"
    AOSP_SOURCE_DATA_DIR="${CMAKE_SOURCE_DIR}/krita/data"
    AOSP_BUILD_DIR="${CMAKE_BINARY_DIR}"
)

kis_add_test(
    KisStrokeSampleHistoryContractTest.cpp
    LINK_LIBRARIES
        kritatoolsstrokepredictionobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisStrokeSampleHistoryContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisStrokePredictionCapContractTest.cpp
    LINK_LIBRARIES
        kritatoolsstrokepredictionobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisStrokePredictionCapContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisStrokePredictionReplayContractTest.cpp
    KisStrokePredictionReplay.cpp
    TEST_NAME KisStrokePredictionReplayContractTest
    LINK_LIBRARIES
        kritatoolsstrokepredictionobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisStrokePredictionReplayContractTest PRIVATE
    kritatools_EXPORTS
    AOSP_MODEL_PATH="${CMAKE_SOURCE_DIR}/krita/data/predictor/motion_predictor_model.tflite"
)

# Command line replay of the recorded strokes for the L2P measurements. It is a
# measurement tool, so it is not registered with ctest.
add_executable(KisStrokePredictionReplay
    KisStrokePredictionReplayMain.cpp
    KisStrokePredictionReplay.cpp
)
target_link_libraries(KisStrokePredictionReplay
    kritatoolsstrokepredictionobjects
    Qt${QT_MAJOR_VERSION}::Core
)
target_compile_definitions(KisStrokePredictionReplay PRIVATE kritatools_EXPORTS)
ecm_mark_nongui_executable(KisStrokePredictionReplay)

kis_add_test(
    KisStrokePredictionPolicyContractTest.cpp
    LINK_LIBRARIES
        kritatoolspredictiondrawobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisStrokePredictionPolicyContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisToolChangesTrackerDataContractTest.cpp
    LINK_LIBRARIES
        kritatoolschangestrackerdataobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisToolChangesTrackerDataContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisToolChangesTrackerContractTest.cpp
    LINK_LIBRARIES
        kritatoolschangestrackerobjects
        kritatoolschangestrackerdataobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisToolChangesTrackerContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisRectangleInteractionContractTest.cpp
    LINK_LIBRARIES
        kritatoolsrectangleinteractionobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisRectangleInteractionContractTest PRIVATE kritatools_EXPORTS)

kis_add_test(
    KisSmoothingOptionsRemainderContractTest.cpp
    LINK_LIBRARIES
        kritatoolssmoothingoptionsobjects
        kritaglobalsignalcompressorobjects
        Qt${QT_MAJOR_VERSION}::Test
        KF${KF_MAJOR}::ConfigCore
)
target_compile_definitions(KisSmoothingOptionsRemainderContractTest PRIVATE
    kritaglobal_EXPORTS
    kritatools_EXPORTS
)

kis_add_tests(
    kis_stabilized_events_sampler_test.cpp
    LINK_LIBRARIES kritatools kritatestsdk
)
