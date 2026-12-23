# The shared data directories differ between work trees, so this generated
# source defines them, as set_test_sdk_compile_definitions does for the
# directories of each test.
kis_test_c_string(_kritatestsdk_default_data_dir "${CMAKE_CURRENT_SOURCE_DIR}/data/")
kis_test_c_string(_kritatestsdk_resources_data_dir "${CMAKE_SOURCE_DIR}/krita/data/")
file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/kritatestsdk_paths.cpp"
    CONTENT "extern \"C\" const char kis_test_files_default_data_dir[] = ${_kritatestsdk_default_data_dir};\nextern \"C\" const char kis_test_system_resources_data_dir[] = ${_kritatestsdk_resources_data_dir};\n"
)
add_library(kritatestsdk STATIC "${CMAKE_CURRENT_BINARY_DIR}/kritatestsdk_paths.cpp")
set_target_properties(kritatestsdk PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    QT_SKIP_DEFAULT_TESTCASE_DIRS TRUE
)

target_link_libraries(kritatestsdk PUBLIC Qt${QT_MAJOR_VERSION}::Test)

target_compile_definitions(kritatestsdk INTERFACE
    FILES_DEFAULT_DATA_DIR=kis_test_files_default_data_dir
    SYSTEM_RESOURCES_DATA_DIR=kis_test_system_resources_data_dir
)
kis_include_test_paths(kritatestsdk INTERFACE)

add_library(kritatransformmaskstubs STATIC
    KisDumbTransformMaskParams.cpp
    KisDumbAnimatedTransformMaskParamsHolder.cpp
    KritaTransformMaskStubs.cpp
)

generate_export_header(kritatransformmaskstubs BASE_NAME kritatransformmaskstubs)

target_link_libraries(kritatransformmaskstubs INTERFACE kritatestsdk)
target_link_libraries(kritatransformmaskstubs PUBLIC kritaimage)
