add_library(kritatoolsspeedsmootherobjects OBJECT
    kis_speed_smoother.cpp
)
target_compile_definitions(kritatoolsspeedsmootherobjects PRIVATE kritatools_EXPORTS)
target_include_directories(kritatoolsspeedsmootherobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
    PRIVATE
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/global>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/libs/global>
)
target_link_libraries(kritatoolsspeedsmootherobjects
    PUBLIC
        Qt${QT_MAJOR_VERSION}::Core
        Boost::boost
    PRIVATE
        Qt${QT_MAJOR_VERSION}::Gui
)
set_target_properties(kritatoolsspeedsmootherobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

add_library(kritatoolsstrokepredictionobjects OBJECT
    KisAospModelStrokePredictor.cpp
    KisPlatformPredictionBuffer.cpp
    KisPlatformPredictorSelection.cpp
    KisPlatformStrokePredictor.cpp
    KisStrokePredictionCap.cpp
    KisStrokeSampleHistory.cpp
    KisTfliteMiniModel.cpp
)
target_compile_definitions(kritatoolsstrokepredictionobjects PRIVATE kritatools_EXPORTS)
target_include_directories(kritatoolsstrokepredictionobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
)
target_link_libraries(kritatoolsstrokepredictionobjects
    PUBLIC
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
        kritaresources
)
set_target_properties(kritatoolsstrokepredictionobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

# The prediction horizon reads the canvas estimator, so only the freehand tool
# and its contract test link this object; the other prediction users keep the
# plain predictor.
add_library(kritatoolsstrokepredictionhorizonobjects OBJECT
    KisStrokePredictionHorizon.cpp
)
target_compile_definitions(kritatoolsstrokepredictionhorizonobjects PRIVATE kritatools_EXPORTS)
target_include_directories(kritatoolsstrokepredictionhorizonobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
    PRIVATE
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/global>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/libs/global>
)
target_link_libraries(kritatoolsstrokepredictionhorizonobjects
    PUBLIC
        Qt${QT_MAJOR_VERSION}::Core
)
set_target_properties(kritatoolsstrokepredictionhorizonobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

add_library(kritatoolspredictiondrawobjects OBJECT
    KisStrokePredictionPolicy.cpp
)
target_compile_definitions(kritatoolspredictiondrawobjects PRIVATE kritatools_EXPORTS)
target_include_directories(kritatoolspredictiondrawobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
)
target_link_libraries(kritatoolspredictiondrawobjects
    PUBLIC
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
)
set_target_properties(kritatoolspredictiondrawobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

add_library(kritatoolsrectangleinteractionobjects OBJECT
    kis_rectangle_interaction.cpp
)
target_compile_definitions(kritatoolsrectangleinteractionobjects PRIVATE kritatools_EXPORTS)
target_include_directories(kritatoolsrectangleinteractionobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
)
target_link_libraries(kritatoolsrectangleinteractionobjects
    PUBLIC Qt${QT_MAJOR_VERSION}::Core
    PRIVATE Qt${QT_MAJOR_VERSION}::Gui
)
set_target_properties(kritatoolsrectangleinteractionobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

add_library(kritatoolsquickshapeobjects OBJECT
    KisFingerHoldDetector.cpp
    kis_quick_shape.cpp
    kis_quick_shape_fit.cpp
)
target_compile_definitions(kritatoolsquickshapeobjects PRIVATE kritatools_EXPORTS)
target_include_directories(kritatoolsquickshapeobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
)
target_link_libraries(kritatoolsquickshapeobjects
    PUBLIC
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
)
set_target_properties(kritatoolsquickshapeobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

add_library(kritatoolactionmappingobjects OBJECT
    kis_tool_action_mapping.cpp
)
target_compile_definitions(kritatoolactionmappingobjects PRIVATE
    kritaflake_EXPORTS
    kritaglobal_EXPORTS
    kritaimage_EXPORTS
    kritapigment_EXPORTS
    kritaresources_EXPORTS
    kritatools_EXPORTS
)
target_include_directories(kritatoolactionmappingobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
    PRIVATE
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/flake>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/libs/flake>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/flake/resources>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/global>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/libs/global>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/image>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/libs/image>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/pigment>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/libs/pigment>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/pigment/compositeops>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/pigment/resources>
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/resources>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/libs/resources>
)
target_link_libraries(kritatoolactionmappingobjects
    PRIVATE
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
        Qt${QT_MAJOR_VERSION}::Widgets
        Qt${QT_MAJOR_VERSION}::Xml
        KF${KF_MAJOR}::I18n
        Boost::boost
        ${LINK_OPENEXR_LIB}
)
set_target_properties(kritatoolactionmappingobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

add_library(kritatoolsdelegatedtoolpolicyobjects OBJECT
    kis_delegated_tool_policies.cpp
)
target_compile_definitions(kritatoolsdelegatedtoolpolicyobjects PRIVATE kritatools_EXPORTS)
target_include_directories(kritatoolsdelegatedtoolpolicyobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
)
target_link_libraries(kritatoolsdelegatedtoolpolicyobjects
    PUBLIC
        kritaflake
        Qt${QT_MAJOR_VERSION}::Widgets
)
set_target_properties(kritatoolsdelegatedtoolpolicyobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

add_library(kritatoolssmoothingoptionsobjects OBJECT
    kis_smoothing_options.cpp
)
target_compile_definitions(kritatoolssmoothingoptionsobjects PRIVATE kritatools_EXPORTS)
target_include_directories(kritatoolssmoothingoptionsobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
    PRIVATE
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/global>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/libs/global>
)
target_link_libraries(kritatoolssmoothingoptionsobjects
    PUBLIC
        Qt${QT_MAJOR_VERSION}::Core
    PRIVATE
        KF${KF_MAJOR}::ConfigCore
        Boost::boost
)
set_target_properties(kritatoolssmoothingoptionsobjects PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

add_library(kritatoolschangestrackerdataobjects OBJECT
    KisToolChangesTrackerData.cpp
)
target_compile_definitions(kritatoolschangestrackerdataobjects PRIVATE kritatools_EXPORTS)
target_include_directories(kritatoolschangestrackerdataobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
    PRIVATE
        $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/libs/global>
        $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/libs/global>
)
target_link_libraries(kritatoolschangestrackerdataobjects
    PUBLIC Qt${QT_MAJOR_VERSION}::Core
)
set_target_properties(kritatoolschangestrackerdataobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

add_library(kritatoolschangestrackerobjects OBJECT
    KisToolChangesTracker.cpp
)
target_compile_definitions(kritatoolschangestrackerobjects PRIVATE kritatools_EXPORTS)
target_include_directories(kritatoolschangestrackerobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
)
target_link_libraries(kritatoolschangestrackerobjects
    PUBLIC
        kritatoolschangestrackerdataobjects
        Qt${QT_MAJOR_VERSION}::Core
)
set_target_properties(kritatoolschangestrackerobjects PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

set(kritatools_LIB_SRCS
    KisSelectionToolFactoryBase.cpp
    KisStabilizerDelayedPaintHelper.cpp
    KisToolPaintFactoryBase.cpp
    kis_outline_interaction.cpp
    kis_painting_information_builder.cpp
    kis_polyline_interaction.cpp
    kis_selection_modifier_mapping.cpp
    kis_stabilized_events_sampler.cpp
    kis_tool.cc
    kis_tool_paint_interaction.cpp
    kis_tool_utils.cpp
)

kis_add_library(kritatools SHARED
    ${kritatools_LIB_SRCS}
    $<TARGET_OBJECTS:kritatoolsspeedsmootherobjects>
    $<TARGET_OBJECTS:kritatoolsstrokepredictionobjects>
    $<TARGET_OBJECTS:kritatoolsstrokepredictionhorizonobjects>
    $<TARGET_OBJECTS:kritatoolspredictiondrawobjects>
    $<TARGET_OBJECTS:kritatoolsrectangleinteractionobjects>
    $<TARGET_OBJECTS:kritatoolsquickshapeobjects>
    $<TARGET_OBJECTS:kritatoolactionmappingobjects>
    $<TARGET_OBJECTS:kritatoolsdelegatedtoolpolicyobjects>
    $<TARGET_OBJECTS:kritatoolssmoothingoptionsobjects>
    $<TARGET_OBJECTS:kritatoolschangestrackerdataobjects>
    $<TARGET_OBJECTS:kritatoolschangestrackerobjects>
)
generate_export_header(kritatools BASE_NAME kritatools)

target_link_libraries(kritatools
    PUBLIC
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
        Qt${QT_MAJOR_VERSION}::Widgets
        kritacanvas
        kritaflake
        kritaglobal
        kritaimage
        kritapainting
        kritapigment
        kritaresources
        kritawidgetutils
    PRIVATE
        KF${KF_MAJOR}::ConfigCore
        KF${KF_MAJOR}::I18n
)

target_include_directories(kritatools
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
)

set_target_properties(kritatools
    PROPERTIES VERSION ${GENERIC_KRITA_LIB_VERSION} SOVERSION ${GENERIC_KRITA_LIB_SOVERSION}
)

install(TARGETS kritatools ${KRITA_INSTALL_TARGETS_DEFAULT_ARGS})

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
add_subdirectory(ui)
