cmake_minimum_required(VERSION 3.19)
project(LibrePaintAndroidPackage LANGUAGES CXX)

find_package(Qt6 REQUIRED COMPONENTS
  Concurrent
  Core
  Core5Compat
  Gui
  Network
  OpenGL
  OpenGLWidgets
  PrintSupport
  Qml
  Quick
  QuickControls2
  QuickWidgets
  Sql
  Svg
  SvgWidgets
  Widgets
  Xml
)
qt_policy(SET QTP0002 NEW)

add_library(krita MODULE IMPORTED GLOBAL)
set_target_properties(krita PROPERTIES
  IMPORTED_LOCATION "${NATIVE_PREFIX}/lib/libkrita_@androidAbi@.so"
  QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_SOURCE_DIR}/apk"
)
target_link_libraries(krita INTERFACE
  Qt6::Concurrent
  Qt6::Core
  Qt6::Core5Compat
  Qt6::Gui
  Qt6::Network
  Qt6::OpenGL
  Qt6::OpenGLWidgets
  Qt6::PrintSupport
  Qt6::Qml
  Qt6::Quick
  Qt6::QuickControls2
  Qt6::QuickWidgets
  Qt6::Sql
  Qt6::Svg
  Qt6::SvgWidgets
  Qt6::Widgets
  Qt6::Xml
)

# The native build installs the QML that LibrePaint embeds in its resources,
# and names where its own QML modules are. androiddeployqt scans that QML and
# bundles the QML modules that it imports, from LibrePaint and from Qt
# Declarative, which has a prefix of its own.
include("${NATIVE_PREFIX}/qml-scan/LibrePaintQml.cmake")
cmake_path(SET LIBREPAINT_QT_QML_DIRECTORY NORMALIZE "${Qt6Qml_DIR}/../../../qml")
set_target_properties(krita PROPERTIES
  QT_QML_ROOT_PATH "${NATIVE_PREFIX}/qml-scan"
  QT_QML_IMPORT_PATH "${NATIVE_PREFIX}/${LIBREPAINT_QML_INSTALL_DIR};${LIBREPAINT_QT_QML_DIRECTORY}"
)

if(ANDROID_EXTRA_LIBS)
  set_target_properties(krita PROPERTIES
    QT_ANDROID_EXTRA_LIBS "${ANDROID_EXTRA_LIBS}"
  )
endif()

qt_android_generate_deployment_settings(krita)
# The native library is already complete and this packaging derivation owns
# exactly one ABI. Qt's executable finalizer normally creates this multi-ABI
# aggregation target before adding the APK targets; provide the empty
# single-ABI equivalent for the imported application library.
add_custom_target(krita_copy_apk_dependencies)
qt_android_add_apk_target(krita)
add_custom_target(create-apk-krita
  DEPENDS krita_make_apk
)
add_custom_target(create-aab-krita
  DEPENDS krita_make_aab
)
