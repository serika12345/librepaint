# The G'MIC-Qt plugin of the desktop packages, compiled in the application tree
# on Android and iPadOS. The desktop packages build it after the application
# with the CMake project of gmic-qt, which looks up an installed
# kritaqmicinterface. iPadOS links every plugin into the executable, so the
# mobile builds compile the same sources here, with the definitions of the
# krita-plugin host of gmic-qt/CMakeLists.txt. nix/cross/gmic-qt-source.nix
# provides the source with its compiled translations.
set(GMIC_SOURCE_DIR "${LIBREPAINT_GMIC_SOURCE_DIR}/src")
set(GMIC_QT_SOURCE_DIR "${LIBREPAINT_GMIC_SOURCE_DIR}/gmic-qt")

# gmic-qt uses the signals and slots keywords, the alternative operator
# tokens, and Qt API that the application disables for its own code.
string(REPLACE "-fno-operator-names" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
get_directory_property(gmic_qt_definitions COMPILE_DEFINITIONS)
list(FILTER gmic_qt_definitions EXCLUDE REGEX
    "^QT_(USE_QSTRINGBUILDER|NO_SIGNALS_SLOTS_KEYWORDS|NO_URL_CAST_FROM_STRING|USE_FAST_CONCATENATION|USE_FAST_OPERATOR_PLUS|STRICT_ITERATORS|DISABLE_DEPRECATED_BEFORE=.*)$")
set_directory_properties(PROPERTIES COMPILE_DEFINITIONS "${gmic_qt_definitions}")

find_package(Threads REQUIRED)

file(GLOB_RECURSE gmic_qt_SOURCES CONFIGURE_DEPENDS "${GMIC_QT_SOURCE_DIR}/src/*.cpp")
list(FILTER gmic_qt_SOURCES EXCLUDE REGEX "/src/Host/")
file(GLOB gmic_qt_FORMS CONFIGURE_DEPENDS "${GMIC_QT_SOURCE_DIR}/ui/*.ui")
qt_wrap_ui(gmic_qt_UI_HEADERS ${gmic_qt_FORMS})
# iPadOS links the resources into the executable, which also holds the
# translations resource of krita/translations. rcc names a resource after its
# file, and nix/cross/gmic-qt-source.nix provides the copies with the prefix.
foreach(gmic_qt_qrc IN ITEMS gmicqt_gmic_qt gmicqt_translations gmicqt_wip_translations)
    qt_add_resources(gmic_qt_RESOURCES "${GMIC_QT_SOURCE_DIR}/${gmic_qt_qrc}.qrc")
    krita_ios_add_static_resource(${gmic_qt_qrc})
endforeach()

# The plugin factory comes first: on iPadOS kis_add_library reads the sources
# in order to find it.
kis_add_library(krita_gmic_qt MODULE
    "${GMIC_QT_SOURCE_DIR}/src/Host/KritaPlugin/gmicqttoolplugin.cpp"
    "${GMIC_QT_SOURCE_DIR}/src/Host/KritaPlugin/host.cpp"
    ${gmic_qt_SOURCES}
    "${GMIC_SOURCE_DIR}/gmic.cpp"
    ${gmic_qt_UI_HEADERS}
    ${gmic_qt_RESOURCES}
)
set_target_properties(krita_gmic_qt PROPERTIES
    AUTOMOC ON
    AUTOUIC OFF
    AUTORCC OFF
)
set_source_files_properties("${GMIC_SOURCE_DIR}/gmic.cpp" PROPERTIES SKIP_AUTOMOC ON)
target_include_directories(krita_gmic_qt PRIVATE
    "${GMIC_QT_SOURCE_DIR}/src"
    "${GMIC_QT_SOURCE_DIR}/src/Host/KritaPlugin"
    "${GMIC_SOURCE_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}"
    ${FFTW3_INCLUDE_DIR}
)
target_compile_definitions(krita_gmic_qt PRIVATE
    cimg_use_cpp11=1
    cimg_use_png
    cimg_use_zlib
    cimg_use_fftw3
    gmic_core
    gmic_community
    cimg_use_abort
    gmic_is_parallel
    gmic_gui
    "cimg_appname=\"gmic\""
    cimg_display=0
    _IS_UNIX_
    QT_NO_DEBUG_OUTPUT
    GMIC_HOST=krita-plugin
    _GMIC_QT_DISABLE_THEMING_
    _GMIC_QT_CONSENT_TO_UPDATE_FIRST_
    _GMIC_QT_DISABLE_TRANSLATION_
    _GMIC_USE_HOSTED_SETTINGS_
    _GMIC_ASYNC_IMAGE_UPDATE_
    _GMIC_HOSTED_PLUGIN_
)
if(IOS)
    # gmic-qt defines _IS_MACOS_ on every Apple platform; it gives the filter
    # threads an 8 MiB stack. iOS prohibits the system() call that CImg uses
    # to run external converters.
    target_compile_definitions(krita_gmic_qt PRIVATE _IS_MACOS_ cimg_no_system_calls)
endif()
# The sources are third-party code that the application's warnings do not
# cover. The include path of the application names plugins/extensions/qmic,
# whose gmic.h declares only what kritaqmicinterface needs; the compiler
# searches the quote directories before every include path.
target_compile_options(krita_gmic_qt PRIVATE -w -O3 "-iquote${GMIC_SOURCE_DIR}")

target_link_libraries(krita_gmic_qt PRIVATE
    kritaqmicinterface
    KF${KF_MAJOR}::CoreAddons
    Qt${QT_MAJOR_VERSION}::Core
    Qt${QT_MAJOR_VERSION}::Gui
    Qt${QT_MAJOR_VERSION}::Widgets
    Qt${QT_MAJOR_VERSION}::Network
    PNG::PNG
    ZLIB::ZLIB
    ${FFTW3_LIBRARIES}
    Threads::Threads
)
if(FFTW3_THREADS_LIB)
    target_link_libraries(krita_gmic_qt PRIVATE ${FFTW3_THREADS_LIB})
else()
    target_compile_definitions(krita_gmic_qt PRIVATE cimg_use_fftw3_singlethread)
endif()
if(ANDROID)
    target_link_libraries(krita_gmic_qt PRIVATE log)
    # G'MIC reads the thread id with syscall(SYS_gettid) when pthread.h has
    # not defined its glibc guard, and bionic declares SYS_gettid in a header
    # that G'MIC does not include.
    set_property(SOURCE "${GMIC_SOURCE_DIR}/gmic.cpp" APPEND PROPERTY COMPILE_OPTIONS -include sys/syscall.h)
    # The macOS package adds OpenMP to G'MIC as well. The imported target of
    # FindOpenMP names the shared libomp.so of the NDK, which the package does
    # not carry; the driver flags link the static runtime instead.
    target_compile_options(krita_gmic_qt PRIVATE -fopenmp)
    target_link_options(krita_gmic_qt PRIVATE -fopenmp -static-openmp)
    target_compile_definitions(krita_gmic_qt PRIVATE cimg_use_openmp)
endif()

install(TARGETS krita_gmic_qt LIBRARY ${KRITA_PLUGIN_INSTALL_ARGS})
install(FILES
    "${LIBREPAINT_GMIC_SOURCE_DIR}/resources/gmic_cluts.gmz"
    "${LIBREPAINT_GMIC_SOURCE_DIR}/resources/gmic_denoise_cnn.gmz"
    "${LIBREPAINT_GMIC_SOURCE_DIR}/resources/gmic_lightleaks.gmz"
    "${LIBREPAINT_GMIC_SOURCE_DIR}/resources/gmic_scale2x_cnn.gmz"
    DESTINATION ${KDE_INSTALL_DATADIR}/gmic
)
