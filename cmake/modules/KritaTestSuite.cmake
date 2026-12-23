# SPDX-FileCopyrightText: 2023 L. E. Segovia <amy@amyspark.me>
# SPDX-License-Ref: BSD-3-Clause

# The data and output directories of a test differ between work trees. A
# source generated for each test target defines them, the directory macros name
# the definitions, and sdk/tests/KisTestPaths.h declares them in every test
# source. The compile command of a test source then names no work tree, and the
# compiler cache serves it to every work tree.

function(kis_test_c_string _out _value)
    string(REPLACE "\\" "\\\\" _value "${_value}")
    string(REPLACE "\"" "\\\"" _value "${_value}")
    set(${_out} "\"${_value}\"" PARENT_SCOPE)
endfunction()

function(kis_include_test_paths _tgt _scope)
    set(_header "${CMAKE_SOURCE_DIR}/sdk/tests/KisTestPaths.h")
    if(MSVC)
        target_compile_options(${_tgt} ${_scope} "/FI${_header}")
    else()
        target_compile_options(${_tgt} ${_scope} "SHELL:-include ${_header}")
    endif()
endfunction()

macro(set_test_sdk_compile_definitions _tgt)
    if(ANDROID)
        set(_kis_test_data_dir "data/")
        set(_kis_test_output_dir ".")
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/test-data")
        file(GENERATE
            OUTPUT "${CMAKE_BINARY_DIR}/test-data/${_tgt}.path"
            CONTENT "${CMAKE_CURRENT_SOURCE_DIR}/data/\n"
        )
    else()
        set(_kis_test_data_dir "${CMAKE_CURRENT_SOURCE_DIR}/data/")
        if(WIN32)
            set(_kis_test_output_dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
        else()
            set(_kis_test_output_dir "${CMAKE_CURRENT_BINARY_DIR}")
        endif()
    endif()
    kis_test_c_string(_kis_test_data_dir "${_kis_test_data_dir}")
    kis_test_c_string(_kis_test_output_dir "${_kis_test_output_dir}")
    file(GENERATE
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${_tgt}_test_paths.cpp"
        CONTENT "#include <QByteArrayView>\n#include <QtGlobal>\nextern \"C\" const char kis_test_files_data_dir[] = ${_kis_test_data_dir};\nextern \"C\" const char kis_test_files_output_dir[] = ${_kis_test_output_dir};\n// A failed safe assertion ends the test, also when it runs without CTest.\n[[maybe_unused]] static const bool kis_test_crash_on_safe_asserts =\n    qEnvironmentVariableIsSet(\"KRITA_CRASH_ON_SAFE_ASSERTS\") || qputenv(\"KRITA_CRASH_ON_SAFE_ASSERTS\", \"1\");\n"
    )
    target_sources(${_tgt} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/${_tgt}_test_paths.cpp")
    target_compile_definitions(${_tgt} PUBLIC
        FILES_DATA_DIR=kis_test_files_data_dir
        FILES_OUTPUT_DIR=kis_test_files_output_dir
    )
    kis_include_test_paths(${_tgt} PUBLIC)
    # Qt Test adds the source and build directories for QFINDTESTDATA, which
    # the tests do not use.
    set_target_properties(${_tgt} PROPERTIES QT_SKIP_DEFAULT_TESTCASE_DIRS TRUE)
endmacro()
