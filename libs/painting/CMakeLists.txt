add_subdirectory(undo)
add_subdirectory(metadata)

set(kritapainting_LIB_SRCS
    KisColorSamplerStroke.cpp
    KisStrokeCompatibilityInfo.cpp
    KisStrokeSpeedMonitor.cpp
    kis_figure_painting_stroke.cpp
    kis_resources_snapshot.cpp
    kis_painting_utils.cpp

    strokes/freehand_stroke.cpp
    strokes/KisStrokePathRenderer.cpp
    strokes/KisStrokePredictionRenderer.cpp
    strokes/KisStrokeEfficiencyMeasurer.cpp
    strokes/kis_painter_based_stroke_strategy.cpp
    strokes/kis_filter_stroke_strategy.cpp
    strokes/kis_color_sampler_stroke_strategy.cpp
    strokes/KisFreehandStrokeInfo.cpp
    strokes/KisMaskedFreehandStrokePainter.cpp
    strokes/KisMaskingBrushRenderer.cpp
    strokes/KisMaskingBrushCompositeOpFactory.cpp
    strokes/move_stroke_strategy.cpp
    strokes/KisNodeSelectionRecipe.cpp
)

add_library(kritapaintingasyncstrokeupdatehelperobjects OBJECT
    KisAsynchronousStrokeUpdateHelper.cpp
)
target_compile_definitions(kritapaintingasyncstrokeupdatehelperobjects PRIVATE
    kritaimage_EXPORTS
    kritapainting_EXPORTS
)
target_include_directories(kritapaintingasyncstrokeupdatehelperobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
        ${CMAKE_SOURCE_DIR}/libs/global
        ${CMAKE_BINARY_DIR}/libs/global
        ${CMAKE_SOURCE_DIR}/libs/image
        ${CMAKE_BINARY_DIR}/libs/image
)
target_link_libraries(kritapaintingasyncstrokeupdatehelperobjects
    PUBLIC
        kritaimagejobstrategyobjects
        Qt${QT_MAJOR_VERSION}::Core
)
set_target_properties(kritapaintingasyncstrokeupdatehelperobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

add_library(kritapaintingmovestrokejobdataobjects OBJECT
    strokes/MoveStrokeJobData.cpp
)
target_compile_definitions(kritapaintingmovestrokejobdataobjects PRIVATE
    kritaglobal_EXPORTS
    kritaimage_EXPORTS
    kritapainting_EXPORTS
    kritapaintingundo_EXPORTS
    kritapigment_EXPORTS
    kritaresources_EXPORTS
)
target_include_directories(kritapaintingmovestrokejobdataobjects
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/strokes>
        ${CMAKE_SOURCE_DIR}/libs/global
        ${CMAKE_BINARY_DIR}/libs/global
        ${CMAKE_SOURCE_DIR}/libs/image
        ${CMAKE_BINARY_DIR}/libs/image
        ${CMAKE_SOURCE_DIR}/libs/image/brushengine
        ${CMAKE_SOURCE_DIR}/libs/image/filter
        ${CMAKE_SOURCE_DIR}/libs/pigment
        ${CMAKE_BINARY_DIR}/libs/pigment
        ${CMAKE_SOURCE_DIR}/libs/pigment/resources
        ${CMAKE_SOURCE_DIR}/libs/resources
        ${CMAKE_BINARY_DIR}/libs/resources
        ${CMAKE_SOURCE_DIR}/libs/painting/undo
        ${CMAKE_BINARY_DIR}/libs/painting/undo
        $<TARGET_PROPERTY:Eigen3::Eigen,INTERFACE_INCLUDE_DIRECTORIES>
        $<TARGET_PROPERTY:Imath::Imath,INTERFACE_INCLUDE_DIRECTORIES>
        $<TARGET_PROPERTY:KF${KF_MAJOR}::I18n,INTERFACE_INCLUDE_DIRECTORIES>
)
target_link_libraries(kritapaintingmovestrokejobdataobjects
    PUBLIC
        kritaimagejobstrategyobjects
        Qt${QT_MAJOR_VERSION}::Core
        Qt${QT_MAJOR_VERSION}::Gui
        Qt${QT_MAJOR_VERSION}::Xml
        Boost::boost
)
set_target_properties(kritapaintingmovestrokejobdataobjects PROPERTIES
    AUTOMOC OFF
    POSITION_INDEPENDENT_CODE ON
)

kis_add_library(kritapainting SHARED
    ${kritapainting_LIB_SRCS}
    KisAsynchronousStrokeUpdateHelper.h
    $<TARGET_OBJECTS:kritapaintingasyncstrokeupdatehelperobjects>
    $<TARGET_OBJECTS:kritapaintingmovestrokejobdataobjects>
)
generate_export_header(kritapainting BASE_NAME kritapainting)

target_link_libraries(kritapainting
    PUBLIC
        kritaimage
        kritapaintingundo
        KF${KF_MAJOR}::I18n
        Qt${QT_MAJOR_VERSION}::Concurrent
        Qt${QT_MAJOR_VERSION}::Core
        Boost::boost
)

target_include_directories(kritapainting
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/strokes>
)

set_target_properties(kritapainting PROPERTIES
    VERSION ${GENERIC_KRITA_LIB_VERSION}
    SOVERSION ${GENERIC_KRITA_LIB_SOVERSION}
)

install(TARGETS kritapainting ${KRITA_INSTALL_TARGETS_DEFAULT_ARGS})

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
