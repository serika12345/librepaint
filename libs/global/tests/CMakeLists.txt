kis_add_tests(KisSignalCompressorTest.cpp
    KisRectsGridTest.cpp
    LINK_LIBRARIES kritaglobal kritatestsdk
    )

kis_add_test(
    KisForestTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisForestTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)
target_compile_definitions(KisForestTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisMplTest.cpp
    LINK_LIBRARIES
        kritaglobalsharedobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisMplTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisHistoryListTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisHistoryListTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)

kis_add_test(
    KritaContainerUtilsContractTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KritaContainerUtilsContractTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisGlobalTest.cpp
    LINK_LIBRARIES kritaglobalfileutilsobjects Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisGlobalTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisGlobalValuesContractTest.cpp
    LINK_LIBRARIES
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisGlobalValuesContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)
target_compile_definitions(KisGlobalValuesContractTest PRIVATE kritaglobal_EXPORTS)

if (ANDROID)
    kis_add_test(
        KisAndroidContentUriContractTest.cpp
        TEST_NAME KisAndroidContentUriContractTest
        LINK_LIBRARIES
            kritaglobal
            Qt${QT_MAJOR_VERSION}::Test
    )

    kis_add_test(
        KisAndroidCrashHandlerContractTest.cpp
        TEST_NAME KisAndroidCrashHandlerContractTest
        LINK_LIBRARIES
            kritaglobal
            Qt${QT_MAJOR_VERSION}::Gui
            Qt${QT_MAJOR_VERSION}::Test
    )
endif()

if (UNIX AND NOT IOS)
    kis_add_test(
        KisCrashSignalHandlerSetupContractTest.cpp
        LINK_LIBRARIES
            kritaglobalcrashsignalhandlersetupobjects
            Qt${QT_MAJOR_VERSION}::Test
    )
    target_include_directories(KisCrashSignalHandlerSetupContractTest PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_BINARY_DIR}/..
    )
    target_compile_definitions(KisCrashSignalHandlerSetupContractTest PRIVATE kritaglobal_EXPORTS)
    if (ANDROID)
        target_link_libraries(KisCrashSignalHandlerSetupContractTest Qt${QT_MAJOR_VERSION}::Gui)
    endif()
endif()



kis_add_test(
    KisAcsTypesTest.cpp
    LINK_LIBRARIES
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
        Qt${QT_MAJOR_VERSION}::Test
        Boost::boost
)
target_include_directories(KisAcsTypesTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
    ${CMAKE_SOURCE_DIR}/libs/pigment
    ${CMAKE_BINARY_DIR}/libs/pigment
    $<TARGET_PROPERTY:KF${KF_MAJOR}::I18n,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:Imath::Imath,INTERFACE_INCLUDE_DIRECTORIES>
)
target_compile_definitions(KisAcsTypesTest PRIVATE
    kritaglobal_EXPORTS
    kritapigment_EXPORTS
)


kis_add_test(
    KisBezierMeshValuesContractTest.cpp
    LINK_LIBRARIES
        kritaglobalalgebradirectionobjects
        kritaglobalbeziercurvelengthobjects
        kritaglobalbeziermeshobjects
        kritaglobalbezierpatchobjects
        kritaglobalbezierutilsobjects
        kritaglobaldebugobjects
        kritaglobaldomutilsobjects
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
        Qt${QT_MAJOR_VERSION}::Widgets
        Qt${QT_MAJOR_VERSION}::Xml
        Qt${QT_MAJOR_VERSION}::Test
        KF${KF_MAJOR}::I18n
        Boost::boost
)
target_include_directories(KisBezierMeshValuesContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)
target_compile_definitions(KisBezierMeshValuesContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisAlgebraGeometryPrimitivesContractTest.cpp
    LINK_LIBRARIES
        kritaglobalalgebradirectionobjects
        kritaglobalalgebrarectobjects
        kritaglobalalgebraplanargeometryobjects
        kritaglobalalgebrapathtopologyobjects
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
        Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisAlgebraGeometryPrimitivesContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)
target_compile_definitions(KisAlgebraGeometryPrimitivesContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KoUnitContractTest.cpp
    LINK_LIBRARIES
        kritaglobalunitobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KoUnitContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisFutureUtilsTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisFutureUtilsTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisAdaptedLockTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisAdaptedLockTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisValueCacheTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisValueCacheTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisSignalAutoConnectionTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisSignalAutoConnectionTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisLazyStorageTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisLazyStorageTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisLazySharedCacheStorageContractTest.cpp
    LINK_LIBRARIES
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisLazySharedCacheStorageContractTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisCumulativeUndoDataTest.cpp
    LINK_LIBRARIES
        kritaglobalcumulativeundodataobjects
        Qt${QT_MAJOR_VERSION}::Test
        KF${KF_MAJOR}::ConfigCore
)
target_compile_definitions(KisCumulativeUndoDataTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisTemporaryFileConfigurationTest.cpp
    ../KisBuildChannel.cpp
    TEST_NAME KisTemporaryFileConfigurationTest
    LINK_LIBRARIES
        kritaglobaltemporaryfileconfigurationobjects
        Qt${QT_MAJOR_VERSION}::Test
        KF${KF_MAJOR}::ConfigCore
)
target_compile_definitions(KisTemporaryFileConfigurationTest PRIVATE kritaglobal_EXPORTS)
if(LIBREPAINT_CHANNEL_DEV)
    target_compile_definitions(KisTemporaryFileConfigurationTest PRIVATE LIBREPAINT_CHANNEL_DEV=1)
endif()

# XDG_CONFIG_HOME places the configuration directory behind a symbolic link.
if(UNIX AND NOT APPLE AND NOT ANDROID)
    kis_add_test(
        KisBuildChannelContractTest.cpp
        ../KisBuildChannel.cpp
        TEST_NAME KisBuildChannelContractTest
        LINK_LIBRARIES
            Qt${QT_MAJOR_VERSION}::Core
            Qt${QT_MAJOR_VERSION}::Test
            KF${KF_MAJOR}::ConfigCore
    )
    target_include_directories(KisBuildChannelContractTest PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_BINARY_DIR}/..
    )
    target_compile_definitions(KisBuildChannelContractTest PRIVATE
        kritaglobal_EXPORTS
        $<$<BOOL:${LIBREPAINT_CHANNEL_DEV}>:LIBREPAINT_CHANNEL_DEV=1>
    )
endif()

kis_add_test(
    KisNodeAdditionFlagsTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisNodeAdditionFlagsTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisSafeAssertsTest.cpp
    LINK_LIBRARIES kritaglobal Qt${QT_MAJOR_VERSION}::Test
)

kis_add_test(
    KisSignalsBlockerTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisSignalsBlockerTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisPortingUtilsTest.cpp
    LINK_LIBRARIES
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Widgets
)
target_include_directories(KisPortingUtilsTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisQPainterStateSaverTest.cpp
    LINK_LIBRARIES
        kritaglobalqpainterstatesaverobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Gui
)
target_compile_definitions(KisQPainterStateSaverTest PRIVATE kritaglobal_EXPORTS)

if(OpenEXR_FOUND)
    kis_add_test(
        KisHalfTraitsTest.cpp
        LINK_LIBRARIES
            Qt${QT_MAJOR_VERSION}::Test
            ${LINK_OPENEXR_LIB}
    )
    target_include_directories(KisHalfTraitsTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
endif()

kis_add_test(
    KisCppQuirksTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisCppQuirksTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisDeleteLaterWrapperTest.cpp
    LINK_LIBRARIES
        kritaglobaldeletelaterwrapperobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Widgets
)
target_compile_definitions(KisDeleteLaterWrapperTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisBackupTest.cpp
    LINK_LIBRARIES
        kritaglobalbackupobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
)
target_compile_definitions(KisBackupTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisCursorOverrideLockTest.cpp
    LINK_LIBRARIES
        kritaglobalcursoroverridelockobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Gui
)
target_compile_definitions(KisCursorOverrideLockTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisFilteredRollingMeanTest.cpp
    LINK_LIBRARIES
        kritaglobalfilteredrollingmeanobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
        Boost::boost
)
target_compile_definitions(KisFilteredRollingMeanTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KoIDContractTest.cpp
    LINK_LIBRARIES
        kritaglobalidobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KoIDContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisTransformComponentsContractTest.cpp
    LINK_LIBRARIES
        kritaglobaldecomposedmatrixobjects
        kritaglobaltransformcomponentsobjects
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
        Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisTransformComponentsContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)
target_compile_definitions(KisTransformComponentsContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisSharedTest.cpp
    LINK_LIBRARIES
        kritaglobalsharedobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
)
target_compile_definitions(KisSharedTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisRollingSumAccumulatorWrapperTest.cpp
    LINK_LIBRARIES
        kritaglobalrollingsumobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
        Boost::boost
)
target_compile_definitions(KisRollingSumAccumulatorWrapperTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisRollingMeanAccumulatorWrapperTest.cpp
    LINK_LIBRARIES
        kritaglobalrollingmeanobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
        Boost::boost
)
target_compile_definitions(KisRollingMeanAccumulatorWrapperTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisPinnedSharedPtrTest.cpp
    LINK_LIBRARIES
        kritaglobalsharedobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
)
target_compile_definitions(KisPinnedSharedPtrTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisSharedPtrContractTest.cpp
    LINK_LIBRARIES
        kritaglobalsharedobjects
        kritaglobaldebugobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
)
target_compile_definitions(KisSharedPtrContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisLazyValueWrapperTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisLazyValueWrapperTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisReadWriteLockPolicyTest.cpp
    LINK_LIBRARIES
        Qt${QT_MAJOR_VERSION}::Test
        Boost::boost
)
target_include_directories(KisReadWriteLockPolicyTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisLocklessStackContractTest.cpp
    LINK_LIBRARIES
        Qt${QT_MAJOR_VERSION}::Test
        Threads::Threads
)
target_include_directories(KisLocklessStackContractTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisLagerContractTest.cpp
    LINK_LIBRARIES
        Qt${QT_MAJOR_VERSION}::Test
        lager
)
target_include_directories(KisLagerContractTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KisSampleRectIteratorTest.cpp
    LINK_LIBRARIES
        kritaglobalsamplerectiteratorobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisSampleRectIteratorTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisRectsGridContractTest.cpp
    LINK_LIBRARIES
        kritaglobalrectsgridobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisRectsGridContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisRandomSourceContractTest.cpp
    LINK_LIBRARIES
        kritaglobalrandomsourceobjects
        kritaglobalsharedobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisRandomSourceContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisLatencyTrackerContractTest.cpp
    LINK_LIBRARIES
        kritagloballatencytrackerobjects
        kritaglobalsharedobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisLatencyTrackerContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisLatencyProbeContractTest.cpp
    LINK_LIBRARIES
        kritagloballatencyprobeobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisLatencyProbeContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisStrokeRecordFormatContractTest.cpp
    LINK_LIBRARIES
        kritaglobalstrokerectordobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisStrokeRecordFormatContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisQpaPlatformChoiceContractTest.cpp
    LINK_LIBRARIES
        Qt${QT_MAJOR_VERSION}::Test
)

kis_add_test(
    KisL1SwitchesContractTest.cpp
    LINK_LIBRARIES
        kritagloballatencyl1switches
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisL1SwitchesContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisPredictionHorizonEstimatorContractTest.cpp
    LINK_LIBRARIES
        kritaglobalpredictionhorizonobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisPredictionHorizonEstimatorContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisComposedDisplayEstimateContractTest.cpp
    LINK_LIBRARIES
        kritaglobalpredictionhorizonobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisComposedDisplayEstimateContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisSignalCompressorContractTest.cpp
    LINK_LIBRARIES
        kritaglobalsignalcompressorobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisSignalCompressorContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisConfigNotifierContractTest.cpp
    LINK_LIBRARIES
        kritaglobalconfignotifierobjects
        kritaglobalsignalcompressorobjects
        kritaglobaldebugobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
)
target_compile_definitions(KisConfigNotifierContractTest PRIVATE kritaglobal_EXPORTS)

add_library(kritaglobalconfignotifierandroidcontractobjects OBJECT
    ../kis_config_notifier.cpp
    ../kis_config_notifier.h
)
target_compile_definitions(kritaglobalconfignotifierandroidcontractobjects PRIVATE
    kritaglobal_EXPORTS
    Q_OS_ANDROID
)
target_include_directories(kritaglobalconfignotifierandroidcontractobjects
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_BINARY_DIR}/..
)
target_link_libraries(kritaglobalconfignotifierandroidcontractobjects
    PUBLIC
        kritaglobaldebugobjects
        kritaglobalsignalcompressorobjects
        Qt${QT_MAJOR_VERSION}::Core
)
set_target_properties(kritaglobalconfignotifierandroidcontractobjects PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

kis_add_test(
    KisConfigNotifierAndroidContractTest.cpp
    LINK_LIBRARIES
        kritaglobalconfignotifierandroidcontractobjects
        kritaglobalsignalcompressorobjects
        kritaglobaldebugobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
)
target_compile_definitions(KisConfigNotifierAndroidContractTest PRIVATE
    kritaglobal_EXPORTS
)

kis_add_test(
    KisThreadSafeSignalCompressorContractTest.cpp
    LINK_LIBRARIES
        kritaglobalthreadsafesignalcompressorobjects
        kritaglobalsignalcompressorobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Widgets
)
target_compile_definitions(KisThreadSafeSignalCompressorContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisAcyclicSignalConnectorContractTest.cpp
    LINK_LIBRARIES
        kritaglobalacyclicsignalconnectorobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
)
target_compile_definitions(KisAcyclicSignalConnectorContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisSignalMapperContractTest.cpp
    LINK_LIBRARIES
        kritaglobalsignalmapperobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
)
target_compile_definitions(KisSignalMapperContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisSynchronizedConnectionContractTest.cpp
    LINK_LIBRARIES
        kritaglobalsynchronizedconnectionobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
)
target_compile_definitions(KisSynchronizedConnectionContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisRegionContractTest.cpp
    LINK_LIBRARIES
        kritaglobalregionobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Gui
)
target_compile_definitions(KisRegionContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisMemoryLeakTrackerContractTest.cpp
    LINK_LIBRARIES
        kritaglobalmemoryleaktrackerobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisMemoryLeakTrackerContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisPaintingTweaksContractTest.cpp
    LINK_LIBRARIES
        kritaglobalpaintingtweaksobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Gui
)
target_compile_definitions(KisPaintingTweaksContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisHandleStyleContractTest.cpp
    LINK_LIBRARIES
        kritaglobalhandlestyleobjects
        kritaglobalpaintingtweaksobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Gui
)
target_compile_definitions(KisHandleStyleContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisHandlePainterHelperContractTest.cpp
    LINK_LIBRARIES
        kritaglobalhandlepainterhelperobjects
        kritaglobaldecomposedmatrixobjects
        kritaglobalhandlestyleobjects
        kritaglobalpaintingtweaksobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
)
target_compile_definitions(KisHandlePainterHelperContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisDebugContractTest.cpp
    LINK_LIBRARIES
        kritaglobaldebugobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisDebugContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisDebugCompatibilityTest.cpp
    LINK_LIBRARIES
        kritaglobaldebugobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisDebugCompatibilityTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisDomUtilsContractTest.cpp
    LINK_LIBRARIES
        kritaglobaldomutilsobjects
        kritaglobaldebugobjects
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
        Qt${QT_MAJOR_VERSION}::Xml
        Qt${QT_MAJOR_VERSION}::Test
        KF${KF_MAJOR}::I18n
)
target_compile_definitions(KisDomUtilsContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisQStringListFwdTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisQStringListFwdTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

kis_add_test(
    KoGenericRegistryContractTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KoGenericRegistryContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)

kis_add_test(
    KisPointerUtilsContractTest.cpp
    LINK_LIBRARIES Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisPointerUtilsContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)

kis_add_test(
    KisBezierPatchParamSpaceUtilsContractTest.cpp
    LINK_LIBRARIES
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Gui
        Boost::boost
)
target_include_directories(KisBezierPatchParamSpaceUtilsContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)

kis_add_test(
    KisBezierPatchParamToSourceSamplerContractTest.cpp
    LINK_LIBRARIES
        kritaglobalalgebradirectionobjects
        kritaglobalbeziercurvelengthobjects
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Gui
        Boost::boost
)
target_include_directories(KisBezierPatchParamToSourceSamplerContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)

kis_add_test(
    KisBezierPatchContractTest.cpp
    LINK_LIBRARIES
        kritaglobalalgebradirectionobjects
        kritaglobalbeziercurvelengthobjects
        kritaglobalbezierpatchobjects
        Qt${QT_MAJOR_VERSION}::Test
)
target_include_directories(KisBezierPatchContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)
target_compile_definitions(KisBezierPatchContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisBezierUtilsContractTest.cpp
    LINK_LIBRARIES
        kritaglobalbeziercurvelengthobjects
        kritaglobalbezierutilsobjects
        Qt${QT_MAJOR_VERSION}::Gui
        Qt${QT_MAJOR_VERSION}::Test
)
target_compile_definitions(KisBezierUtilsContractTest PRIVATE kritaglobal_EXPORTS)

kis_add_test(
    KisLodTransformBaseContractTest.cpp
    LINK_LIBRARIES
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Gui
)
target_include_directories(KisLodTransformBaseContractTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_BINARY_DIR}/..
)
