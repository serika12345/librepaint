cmake_minimum_required(VERSION 3.19.0 FATAL_ERROR)

set(SUPPORTED_LANGUAGES CXX C)

if (APPLE)
    list (APPEND SUPPORTED_LANGUAGES OBJC OBJCXX)
endif()

project(krita LANGUAGES ${SUPPORTED_LANGUAGES})
message(STATUS "Using CMake version: ${CMAKE_VERSION}")

# Select the Qt version we want to use
# Qt5 is the default, set QT_MAJOR_VERSION to 6 to look for Qt6
option(BUILD_WITH_QT6 "Build against Qt 6" OFF)

if (BUILD_WITH_QT6)
set(MIN_QT_VERSION 6.0.0)
set(MIN_FRAMEWORKS_VERSION 6.0.0)
else()
set(MIN_QT_VERSION 5.15.0)
set(MIN_FRAMEWORKS_VERSION 5.44.0)
endif()

set( CMAKE_CXX_STANDARD 17 )
set( CMAKE_CXX_STANDARD_REQUIRED ON )
set( CMAKE_EXPORT_COMPILE_COMMANDS ON)

if (POLICY CMP0002)
    cmake_policy(SET CMP0002 NEW)
endif()

if (POLICY CMP0017)
    cmake_policy(SET CMP0017 NEW)
endif ()

if (POLICY CMP0020)
    cmake_policy(SET CMP0020 NEW)
endif ()

if (POLICY CMP0022)
    cmake_policy(SET CMP0022 NEW)
endif ()

if (POLICY CMP0026)
    cmake_policy(SET CMP0026 NEW)
endif()

if (POLICY CMP0042)
    cmake_policy(SET CMP0042 NEW)
endif()

if (POLICY CMP0046)
    cmake_policy(SET CMP0046 NEW)
endif ()

if (POLICY CMP0059)
    cmake_policy(SET CMP0059 NEW)
endif()

if (POLICY CMP0063)
    cmake_policy(SET CMP0063 NEW)
endif()

if (POLICY CMP0054)
    cmake_policy(SET CMP0054 NEW)
endif()

if (POLICY CMP0064)
    cmake_policy(SET CMP0064 NEW)
endif()

if (POLICY CMP0071)
    cmake_policy(SET CMP0071 NEW)
endif()

if (POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# in CMake >=3.30; BoostConfig.cmake is shipped only by Boost >=1.82
if (POLICY CMP0167)
    cmake_policy(SET CMP0167 OLD)
endif()

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if (APPLE AND NOT IOS)
    option(KRITA_MACOS_USE_XCODE_TOOLS "Use Xcode command-line tools for macOS bundle assets" ON)
    if(KRITA_MACOS_USE_XCODE_TOOLS)
      if(NOT CMAKE_GENERATOR MATCHES "Xcode")
        execute_process(COMMAND
          xcodebuild -version -sdk macosx ProductVersion
          OUTPUT_VARIABLE XCODE_VERSION)
      endif()
      message(STATUS "Xcode version: ${XCODE_VERSION}")
    else()
      set(XCODE_VERSION 0)
      message(STATUS "macOS bundle assets: prebuilt resources")
    endif()
    set(MACOSX_RPATH TRUE)
    set(APPLE_SUPPRESS_X11_WARNING TRUE)
    set(KDE_SKIP_RPATH_SETTINGS TRUE)
    set(CMAKE_FIND_FRAMEWORK LAST)
    set(CMAKE_MACOSX_RPATH 1)
    set(BUILD_WITH_INSTALL_RPATH 1)
    set(MACOS_GUI_TEST "GUI")
    if (NOT DEFINED MACOS_MINIMUM_VERSION)
        if (BUILD_WITH_QT6)
            set(MACOS_MINIMUM_VERSION 12)
        else()
            set(MACOS_MINIMUM_VERSION 10.15)
        endif()
    endif()
    add_definitions(-mmacosx-version-min=${MACOS_MINIMUM_VERSION} -Wno-macro-redefined -Wno-deprecated-register)
    if (CMAKE_OSX_ARCHITECTURES)
        message(STATUS "CMake OSX architectures: ${CMAKE_OSX_ARCHITECTURES}")
    endif()

endif()

function(macos_test_fixrpath)
    if (APPLE AND NOT IOS AND BUILD_TESTING)
    foreach(TEST IN LISTS ARGN)
        set_property(TARGET ${TEST}
                     PROPERTY BUILD_RPATH "@loader_path/../../../../lib;@loader_path/../lib;@loader_path/../Frameworks;${CMAKE_INSTALL_PREFIX}/${KDE_INSTALL_LIBDIR}")
    endforeach()
    endif()
endfunction()

if (CMAKE_COMPILER_IS_GNUCXX AND NOT CMAKE_CXX_COMPILER_VERSION VERSION_LESS 4.9 AND NOT WIN32)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-Wno-suggest-override> -Wextra -Wno-class-memaccess)
endif()

 ######################
#######################
## Constants defines ##
#######################
######################
include(cmake/LibrePaintVersion.cmake)

# The channel separates a development build from an installed release. The
# program is the same in both: KritaVersionWrapper::isDevelopersBuild() reads
# the channel from the application identifier on macOS, iPadOS and Android and
# from a marker on Linux and Windows, and the per-user settings and data
# locations and the single-instance name follow it. This setting chooses the
# identifiers, display names and the marker of the package. Release packaging
# sets "release".
set(LIBREPAINT_CHANNEL "dev" CACHE STRING "LibrePaint build channel: release or dev")
set_property(CACHE LIBREPAINT_CHANNEL PROPERTY STRINGS release dev)
if(LIBREPAINT_CHANNEL STREQUAL "dev")
    set(LIBREPAINT_CHANNEL_DEV 1)
    set(LIBREPAINT_CHANNEL_ID_SUFFIX ".dev")
    set(LIBREPAINT_CHANNEL_NAME_SUFFIX " Dev")
elseif(LIBREPAINT_CHANNEL STREQUAL "release")
    unset(LIBREPAINT_CHANNEL_DEV)
    set(LIBREPAINT_CHANNEL_ID_SUFFIX "")
    set(LIBREPAINT_CHANNEL_NAME_SUFFIX "")
else()
    message(FATAL_ERROR "LIBREPAINT_CHANNEL must be release or dev, not ${LIBREPAINT_CHANNEL}")
endif()
message(STATUS "LibrePaint build channel: ${LIBREPAINT_CHANNEL}")

if (BUILD_WITH_QT6)
set(KRITA_VERSION_STRING "6.1.0-prealpha")
set(KRITA_STABLE_VERSION_MAJOR 6)
set(KRITA_STABLE_VERSION_MINOR 1)
else()
# define common versions of Krita applications, used to generate kritaversion.h
# update these version for every release:
set(KRITA_VERSION_STRING "5.4.0-prealpha")
# Major version: 3 for 3.x, 4 for 4.x, etc.
set(KRITA_STABLE_VERSION_MAJOR 5)
# Minor version: 0 for 4.0, 1 for 4.1, etc.
set(KRITA_STABLE_VERSION_MINOR 4)
endif()

# Bugfix release version, or 0 for before the first stable release
set(KRITA_VERSION_RELEASE 0)
# the 4th digit, really only used for the Windows installer:
# - [Pre-]Alpha: Starts from 0, increment 1 per release
# - Beta: Starts from 50, increment 1 per release
# - Stable: Set to 100, bump to 101 if emergency update is needed
set(KRITA_VERSION_REVISION 0)

# Uncomment the following if this is currently in the "stable" branch.
# Do not uncomment for master branch.
#set(KRITA_STABLE_BRANCH 1)
set(KRITA_ALPHA 1) # uncomment only for Alpha
#set(KRITA_BETA 1) # uncomment only for Beta
#set(KRITA_RC 1) # uncomment only for RC

if(NOT DEFINED KRITA_ALPHA AND NOT DEFINED KRITA_BETA AND NOT DEFINED KRITA_RC)
    set(KRITA_STABLE 1) # do not edit
endif()

message(STATUS "Application version: ${KRITA_VERSION_STRING}")

# Define the generic version of the Krita libraries here
# This makes it easy to advance it when the next Krita release comes.
#
# In general Krita does **not** guarantee any binary compatibility over C++
# libraries between the releases, so there is not reason to update SOVERSION
# too often.
#
# The only reason why we use SOVERSION is to allow multiple **major** versions
# of Krita to coexist in the same installation, e.g. Krita 5 and Krita 6.
#
# We don't support simultaneous installations of, say, Krita 5.1 and Krita 5.2
# (one should use AppImage for things like that)
#
# Historical note:
# 
# We had a mess with versions previously, we used to increase the versions with
# every minor release only. It caused multiple problems: 1) the soversions of 
# different major releases did overlap; 2) the soversions of different bugfix
# releases were the same, even tough they were not binary compatible.
#
# In Krita 6 we just stop updating SOVERSION on minor releases and declare that
# we have no binary compatibility between releases.
#
# Krita 5.0: SOVERSION -> 17
# Krita 5.1: SOVERSION -> 18
# Krita 5.2: SOVERSION -> 19
# Krita 5.3: SOVERSION -> 20
#
# Krita 6.x: SOVERSION -> 21
# Krita 7.x: SOVERSION -> 22
#
if(KRITA_STABLE_VERSION_MAJOR EQUAL 5) 
    # In Krita 5 days we increased the SOVERSION with every minor release
    if(KRITA_STABLE_VERSION_MINOR LESS_EQUAL 3)
        math(EXPR GENERIC_KRITA_LIB_VERSION_MAJOR "${KRITA_STABLE_VERSION_MINOR} + 17")
    else()
        set(GENERIC_KRITA_LIB_VERSION_MAJOR 20)
    endif()
elseif(KRITA_STABLE_VERSION_MAJOR GREATER_EQUAL 6)
    # In Krita 6 days we increased the SOVERSION only with every **major** release.
    # We don't guarantee any ABI compatibility between the releases, so there is no
    # use increasing SOVERSION too often
    math(EXPR GENERIC_KRITA_LIB_VERSION_MAJOR "${KRITA_STABLE_VERSION_MAJOR} - 6 + 21")
endif()

set(GENERIC_KRITA_LIB_VERSION "${GENERIC_KRITA_LIB_VERSION_MAJOR}.0.0")
set(GENERIC_KRITA_LIB_SOVERSION "${GENERIC_KRITA_LIB_VERSION_MAJOR}")

LIST (APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake/modules")
LIST (APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake/kde_macro")
include(StaticPkgConfigDependencies)

# The builds embed no git commit. The Nix source has no .git, and passing the
# commit to Nix would rebuild the application for every commit, including
# commits that change only documents. The development build matches it.
set(KRITA_GIT_SHA1_STRING "")
set(KRITA_GIT_BRANCH_STRING "")

# create test make targets
enable_testing()
# collect list of broken tests, empty here to start fresh with each cmake run
set(KRITA_BROKEN_TESTS "" CACHE INTERNAL "KRITA_BROKEN_TESTS")
# Keep track of all test target (need special attention on macos)
set(KRITA_TESTS_TARGET "" CACHE INTERNAL "KRITA_TESTS_TARGET")

 ############
#############
## Options ##
#############
############

include(FeatureSummary)

if (WIN32)
option(USE_DRMINGW "Support the Dr. Mingw crash handler (only on windows)" ON)
add_feature_info("Dr. Mingw" USE_DRMINGW "Enable the Dr. Mingw crash handler")
    if (MINGW)
        option(USE_MINGW_HARDENING_LINKER "Enable DEP (NX), ASLR and high-entropy ASLR linker flags (mingw-w64)" ON)
        add_feature_info("Linker Security Flags" USE_MINGW_HARDENING_LINKER "Enable DEP (NX), ASLR and high-entropy ASLR linker flags")
        if (USE_MINGW_HARDENING_LINKER)
            set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--dynamicbase -Wl,--nxcompat -Wl,--disable-auto-image-base")
            set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -Wl,--dynamicbase -Wl,--nxcompat -Wl,--disable-auto-image-base")
            set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} -Wl,--dynamicbase -Wl,--nxcompat -Wl,--disable-auto-image-base")
            # Enable high-entropy ASLR for 64-bit
            # The image base has to be >4GB for HEASLR to be enabled.
            # The values used here are kind of arbitrary.
            set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--high-entropy-va -Wl,--image-base,0x140000000")
            set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -Wl,--high-entropy-va -Wl,--image-base,0x180000000")
            set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} -Wl,--high-entropy-va -Wl,--image-base,0x180000000")
        else (USE_MINGW_HARDENING_LINKER)
            message(WARNING "Linker Security Flags not enabled!")
        endif (USE_MINGW_HARDENING_LINKER)

        # Clang does not generate DWARF arranges data by default, which makes
        # DrMingw not able to parse the DWARF debug symbols. Add -gdwarf-aranges
        # explicitly.
        # See: https://github.com/jrfonseca/drmingw/issues/42#issuecomment-516614561
        if (CMAKE_C_COMPILER_ID STREQUAL "Clang")
            set(CMAKE_C_FLAGS_RELWITHDEBINFO "${CMAKE_C_FLAGS_RELWITHDEBINFO} -gdwarf-aranges")
        endif ()
        if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO} -gdwarf-aranges")
        endif ()
    elseif (MSVC)
        # Increase the stack size to match MinGW's. Prevents crashes with GMic.
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /STACK:4194304")
        set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} /STACK:4194304")
        set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} /STACK:4194304")
        option(USE_CONTROL_FLOW_GUARD "Enable Control Flow Guard hardening (MSVC)" ON)
        add_feature_info("Linker Security Flags" USE_CONTROL_FLOW_GUARD "Enable Control Flow Guard")
        if (USE_CONTROL_FLOW_GUARD)
            add_compile_options(/guard:cf)
            add_link_options(/GUARD:CF)
        endif (USE_CONTROL_FLOW_GUARD)
    endif (MINGW)
elseif(ANDROID)
    # Increase the stack size to match MinGW's. Prevents crashes with GMic.
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,-z,stack-size=4194304")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -Wl,-z,stack-size=4194304")
    set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} -Wl,-z,stack-size=4194304")

    if (${CMAKE_ANDROID_NDK_VERSION} VERSION_GREATER_EQUAL "27.0.0"
            AND (CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a" OR CMAKE_ANDROID_ARCH_ABI STREQUAL "x86_64"))
        message(STATUS "Enable 16K page alignment for Android NDK 27")
        set(PAGE_ALIGN_16K_LINKER_FLAGS -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384)
        add_link_options(${PAGE_ALIGN_16K_LINKER_FLAGS})
    endif()
endif ()

option(HIDE_SAFE_ASSERTS "Don't show message box for \"safe\" asserts, just ignore them automatically and dump a message to the terminal." ON)
add_feature_info("Hide safe asserts" HIDE_SAFE_ASSERTS "Don't show message box for \"safe\" asserts, just ignore them automatically and dump a message to the terminal.")

# Update notifications: the welcome page can ask GitHub for the latest
# LibrePaint release, and an AppImage can update itself. Android and iPadOS
# update through their own installation channels.
if(ANDROID OR IOS)
    set(ENABLE_UPDATERS_DEFAULT OFF)
else()
    set(ENABLE_UPDATERS_DEFAULT ON)
endif()
option(ENABLE_UPDATERS "Enable updaters/update notifications" ${ENABLE_UPDATERS_DEFAULT})
add_feature_info("Enable updaters" ENABLE_UPDATERS "Enable updaters/update notifications.")
configure_file(libs/application/ui/update/config-updaters.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-updaters.h)

option(KRITA_INSTALL_NSIS_INSTALLER "Install the NSIS installer definition with the application on Windows" ON)
add_feature_info("Install NSIS installer definition" KRITA_INSTALL_NSIS_INSTALLER "Install the NSIS installer definition with the application on Windows")

option(INSTALL_BENCHMARKS "Install benchmarks into the installation root to make them packagable" OFF)
add_feature_info("Install benchmarks" INSTALL_BENCHMARKS "Install benchmarks into the installation root to make them packagable")

configure_file(cmake/config/config-safe-asserts.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-safe-asserts.h)

option(USE_LOCK_FREE_HASH_TABLE "Use lock free hash table instead of blocking." ON)
configure_file(cmake/config/config-hash-table-implementation.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-hash-table-implementation.h)
add_feature_info("Lock free hash table" USE_LOCK_FREE_HASH_TABLE "Use lock free hash table instead of blocking.")

option(FOUNDATION_BUILD "Bundle additional color themes in a release build" OFF)
add_feature_info("Additional bundled themes" FOUNDATION_BUILD "Bundle additional color themes in a release build.")

option(KRITA_ENABLE_BROKEN_TESTS "Enable tests that are marked as broken" OFF)
add_feature_info("Enable Broken Tests" KRITA_ENABLE_BROKEN_TESTS "Runs broken test when \"make test\" is invoked (use -DKRITA_ENABLE_BROKEN_TESTS=ON to enable).")

option(LIMIT_LONG_TESTS "Run long running unittests in a limited quick mode" ON)
configure_file(cmake/config/config-limit-long-tests.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-limit-long-tests.h)
add_feature_info("Limit long tests" LIMIT_LONG_TESTS "Run long running unittests in a limited quick mode")

option(BUILD_KRITA_QT_DESIGNER_PLUGINS "Build Qt Designer plugins for Krita widgets" OFF)
add_feature_info("Build Qt Designer plugins" BUILD_KRITA_QT_DESIGNER_PLUGINS "Builds Qt Designer plugins for Krita widgets (use -DBUILD_KRITA_QT_DESIGNER_PLUGINS=ON to enable).")

if(IOS)
    option(KRITA_IOS_BUILD_QML_MODULES "Build Krita QML modules for iOS" ON)
    option(KRITA_IOS_BUILD_PLUGINS "Build Krita plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_KRA "Build KRA import/export plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_PNG "Build PNG import/export plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_JPEG "Build JPEG import/export plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_ORA "Build OpenRaster import/export plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_DEFAULT_PAINTOPS "Build the default paint-op plugin for iOS" ON)
    option(KRITA_IOS_PLUGIN_EXTENDED_PAINTOPS "Build the dependency-free built-in paint-op plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_MYPAINT "Build the MyPaint paint-op plugin for iOS" ON)
    option(KRITA_IOS_PLUGIN_BASIC_TOOLS "Build the basic canvas tools plugin for iOS" ON)
    option(KRITA_IOS_PLUGIN_LAYER_DOCKER "Build the Layer Docker plugin for iOS" ON)
    option(KRITA_IOS_PLUGIN_LCMS_ENGINE "Build the LittleCMS color engine plugin for iOS" ON)
    option(KRITA_IOS_PLUGIN_FILTERS "Build the built-in filter plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_GENERATORS "Build the built-in generator plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_SEEXPR_GENERATOR "Build the KSeExpr generator plugin for iOS" ON)
    option(KRITA_IOS_PLUGIN_EXTENDED_IMPEX "Build dependency-free Android image import/export plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_CODEC_IMPEX "Build TIFF, OpenEXR, JPEG 2000, and WebP plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_OPTIONAL_IMPEX "Build GIF, HEIF, JPEG XL, RAW, and PDF plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_EXTENSIONS "Build dependency-free Android image operation extensions for iOS" ON)
    option(KRITA_IOS_PLUGIN_TOUCH_UI "Build the iPadOS canvas-only touch UI plugin" ON)
    option(KRITA_IOS_PLUGIN_FLAKE "Build Android vector shape plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_METADATA "Build Android metadata plugins for iOS" ON)
    option(KRITA_IOS_PLUGIN_COLORSPACE_EXTENSIONS "Build Android color-space extensions for iOS" ON)
endif()

option(KRITA_ENABLE_PCH "Enable precompiled headers support" OFF)
add_feature_info("Precompiled Headers" KRITA_ENABLE_PCH "precompiled headers make build process faster on some systems")

option(USE_EXTERNAL_RAQM "Fetch Raqm dependency online instead of the embedded one" OFF)

if(ANDROID)
option(ANDROID_ENABLE_STDIO_FORWARDING "Enable forwarding of qDebug() and stdio messages to logcat" OFF)
configure_file(cmake/config/config-android-stdio-forwarding.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-android-stdio-forwarding.h)
add_feature_info("Enable debug logging on Android" ANDROID_ENABLE_STDIO_FORWARDING "Enable forwarding of qDebug() and stdio messages to logcat")
endif()

set(ADDRESS_SANITIZER_ENABLED FALSE)
if (ECM_ENABLE_SANITIZERS MATCHES address)
    set(ADDRESS_SANITIZER_ENABLED TRUE)
endif()

add_feature_info("ASAN address sanitizer" ADDRESS_SANITIZER_ENABLED "Terminate the application on invalid memory access (-DECM_ENABLE_SANITIZERS=address).")

# Keep the compatibility directory name until the later filename migration.
# LibrePaint has one branding profile and does not inherit upstream release
# channel artwork.
set(BRANDING "Next")

message(STATUS "Branding selected: ${BRANDING}")

include(MacroJPEG)

 #########################################################
## Look for Python3 - it is also searched by KF5,       ##
## so we should request the correct version in advance  ##
#########################################################

function(TestCompileLinkPythonLibs OUTPUT_VARNAME)
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_INCLUDES ${Python_INCLUDE_DIRS})
    set(CMAKE_REQUIRED_LIBRARIES ${Python_LIBRARIES})
    if (MINGW)
        set(CMAKE_REQUIRED_DEFINITIONS -D_hypot=hypot)
    endif (MINGW)
    unset(${OUTPUT_VARNAME} CACHE)
    CHECK_CXX_SOURCE_COMPILES("
// https://bugs.python.org/issue22411
#if defined(_MSC_VER)
#  ifdef _DEBUG
#    undef _DEBUG
#  endif /* _DEBUG */
#endif /* _MSC_VER */
#include <Python.h>
int main(int argc, char *argv[]) {
    Py_InitializeEx(0);
}" ${OUTPUT_VARNAME})
endfunction()

if(NOT WIN32)
    # On Unix systems we ship our own version of Python and manually set PATH
    # pointing to that. This version of Python may differ from the one installed
    # in the system, so we should make sure that the version of Python mentioned
    # in VIRTUAL_ENV does **not** take precedence over the one we ship ourselves.
    if(DEFINED ENV{VIRTUAL_ENV})
        message(WARNING "VIRTUAL_ENV environment variable is set! It may cause clashes with our own Python version. Instructing CMake to ignore the virtual environment...")
        set (Python_FIND_VIRTUALENV STANDARD)
    endif()
endif()

if(WIN32)
    set(Python_FIND_STRATEGY LOCATION)
    if(CMAKE_CROSSCOMPILING AND Python_EXECUTABLE)
        # The binding generators run on the build host, so Python_EXECUTABLE
        # names the host interpreter and FindPython resolves only the target
        # development files, which it cannot match with that interpreter.
        find_package(Python 3.8 COMPONENTS Development)
        set(Python_Interpreter_FOUND TRUE)
    else()
        find_package(Python 3.8 COMPONENTS Development Interpreter)
    endif()
    if (Python_FOUND)
        find_package(PythonLibrary 3.8)
        TestCompileLinkPythonLibs(CAN_USE_PYTHON_LIBS)
        if (NOT CAN_USE_PYTHON_LIBS)
            file(READ ${CMAKE_BINARY_DIR}${CMAKE_FILES_DIRECTORY}/CMakeError.log ERROR_LOG)
            string(REPLACE "\n" "\n  " ERROR_LOG "${ERROR_LOG}")
            message(FATAL_ERROR "Compiling with Python library failed, please check whether the architecture is correct!\nCMakeError.log:\n  ${ERROR_LOG}\n\n")
        endif (NOT CAN_USE_PYTHON_LIBS)
    endif (Python_FOUND)
else(WIN32)
    find_package(PythonLibrary 3.8)
endif(WIN32)

 ########################
#########################
## Look for KDE and Qt ##
#########################
########################

if (BUILD_WITH_QT6)
    set(QT_MAJOR_VERSION 6)
    find_package(ECM 6.0 REQUIRED CONFIG)
else()
    set(QT_MAJOR_VERSION 5)
    find_package(ECM 5.91 REQUIRED CONFIG)
endif()

# KDE Frameworks
set(KF_MAJOR ${QT_MAJOR_VERSION})

if (KF_MAJOR STREQUAL "6")
    set(KF_DEP_VERSION "6.0.0")
endif()

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} ${ECM_MODULE_PATH})

include(ECMOptionalAddSubdirectory)
include(ECMAddAppIcon)
include(ECMSetupVersion)
include(ECMMarkNonGuiExecutable)
include(ECMGenerateHeaders)
include(GenerateExportHeader)
include(ECMMarkAsTest)
include(ECMInstallIcons)

include(CMakePackageConfigHelpers)
include(WriteBasicConfigVersionFile)
include(CheckCXXSymbolExists)

set (KDE_COMPILERSETTINGS_LEVEL "5.0")
set (KDE_QT_MODERNCODE_DEFINITIONS_LEVEL "5.0")
set (KDE_SKIP_PEDANTIC_WARNINGS_SETTINGS TRUE)
set (KDE_SKIP_MISSING_INCLUDE_DIRS_WARNINGS_SETTINGS TRUE)
set (KDE_SKIP_NULLPTR_WARNINGS_SETTINGS TRUE)

include(KDECompilerSettings)

if(IOS)
    # The installation of the iPadOS application is its bundle, which sits at
    # the root of the prefix. KoResourcePaths reads the data from share inside
    # the bundle, so the data directories point there; the bundle name follows
    # the OUTPUT_NAME of the krita target. These directories take precedence
    # over the CMAKE_INSTALL_* directories that the Nix builder passes to
    # every iOS package. The executable links its libraries statically and
    # needs no runtime path to the installation.
    set(KDE_INSTALL_BUNDLEDIR ".")
    set(KDE_INSTALL_DATAROOTDIR "LibrePaint.app/share")
    set(KDE_INSTALL_DATADIR "${KDE_INSTALL_DATAROOTDIR}")
    set(KDE_INSTALL_LOCALEDIR "${KDE_INSTALL_DATAROOTDIR}/locale")
    set(KDE_SKIP_RPATH_SETTINGS TRUE)
endif()

include(KDEInstallDirs)

# The development installation on Linux and Windows holds a marker beside its
# data; the build tree holds one for the programs that run from it.
if(LIBREPAINT_CHANNEL_DEV AND NOT APPLE AND NOT ANDROID)
    file(WRITE "${CMAKE_BINARY_DIR}/share/librepaint/development-channel" "")
    install(FILES "${CMAKE_BINARY_DIR}/share/librepaint/development-channel"
        DESTINATION ${KDE_INSTALL_DATADIR}/librepaint)
endif()

include(KDECMakeSettings)

if (WIN32)

# Qt6 targets Windows10, so we shouldn't change it in any way
if (QT_MAJOR_VERSION STREQUAL "5")
    # KDECompilerSettings sets Windows Vista as the default,
    # while MSVC's default is 0x0A00 (_WIN32_WINNT_WIN10, sdkddkver.h) and
    # MinGW's is 0x0601 (_WIN32_WINNT_WIN7, _mingw.h).
    # Both are enough to supply the APIs we need in main.cc, but surface
    # orientation support requires the Windows 8 APIs, so we set that minimum.
    remove_definitions(-D_WIN32_WINNT=0x0600 -DWINVER=0x0600 -D_WIN32_IE=0x0600)
    add_definitions(-D_WIN32_WINNT=0x0602 -DWINVER=0x0602  -D_WIN32_IE=0x0602)
endif()

if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    if (MSVC) # or CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"
        # KDE's CompilerSettings module sets -Wall -Wextra for Clang.
        # However, -Wall on clang-cl maps to -Weverything, which turns on way too
        # much, so we're using -W4 instead, which is mapped to clang's -Wall -Wextra.
        # Source: https://hg.mozilla.org/mozilla-central/rev/ffb7bfbfc328
        string(REPLACE "-Wall -Wextra" "-W4" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
        string(REPLACE "-Wall -Wextra" "-W4" CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")
        # Allow KoColorSpaceMaths operators to build.
        add_compile_options("/permissive")
    endif()

    # Remove these invalid flags.
    string(REPLACE "-fno-common" "" CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")
    string(REPLACE "-fno-operator-names" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    string(REPLACE "-fdiagnostics-color=always" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    string(REPLACE "-Wl,--no-undefined" "" CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS}")
    string(REPLACE "-Wl,--no-undefined" "" CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS}")
    string(REPLACE "-Wl,--fatal-warnings" "" CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS}")
    string(REPLACE "-Wl,--fatal-warnings" "" CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS}")
endif()
endif()

# do not reorder to be alphabetical: this is the order in which the frameworks
# depend on each other.
find_package(KF${KF_MAJOR} ${MIN_FRAMEWORKS_VERSION} REQUIRED COMPONENTS
        Config
        WidgetsAddons
        Completion
        CoreAddons
        GuiAddons
        I18n
        ItemViews
)

set(KRITA_REQUIRED_QT_COMPONENTS
        Core
        Gui
        Widgets
        Xml
        Network
        Svg
        Test
        Concurrent
        Sql
)
if(NOT IOS)
    list(APPEND KRITA_REQUIRED_QT_COMPONENTS PrintSupport)
endif()
find_package(Qt${QT_MAJOR_VERSION} ${MIN_QT_VERSION}
        REQUIRED COMPONENTS
        ${KRITA_REQUIRED_QT_COMPONENTS}
)

if (QT_MAJOR_VERSION STREQUAL "6")
    if(ANDROID)
        qt_policy(SET QTP0002 NEW)
    endif()
    find_package(Qt${QT_MAJOR_VERSION} ${MIN_QT_VERSION}
        REQUIRED COMPONENTS
        Core5Compat
        OpenGL
        OpenGLWidgets
        SvgWidgets
    )

    if(IOS)
        # Qt SVG installs its image-format and icon-engine plugins as members
        # of QtGui. When QtBase and QtSvg use separate prefixes, QtGui's
        # automatic plugin scan cannot see them, so import them explicitly.
        find_package(Qt6QSvgIconPlugin ${MIN_QT_VERSION} REQUIRED CONFIG
            PATHS "${Qt6Svg_DIR}/../Qt6Gui"
            NO_DEFAULT_PATH
        )
        find_package(Qt6QSvgPlugin ${MIN_QT_VERSION} REQUIRED CONFIG
            PATHS "${Qt6Svg_DIR}/../Qt6Gui"
            NO_DEFAULT_PATH
        )
        # Qt Image Formats installs its plugins as members of QtGui in its own
        # prefix as well. The desktop packages carry them, and QImageReader
        # reads TIFF and WebP patterns through them.
        file(GLOB KRITA_IOS_QT_IMAGE_FORMAT_CONFIGS
            "${KRITA_IOS_QT_IMAGE_FORMATS_DIR}/lib/cmake/Qt6Gui/Qt6Q*PluginConfig.cmake")
        if(NOT KRITA_IOS_QT_IMAGE_FORMAT_CONFIGS)
            message(FATAL_ERROR "KRITA_IOS_QT_IMAGE_FORMATS_DIR names no Qt Image Formats prefix")
        endif()
        # The WebP plugin finds libwebp through the find module that Qt Image
        # Formats installs next to its packages.
        list(APPEND CMAKE_MODULE_PATH "${KRITA_IOS_QT_IMAGE_FORMATS_DIR}/lib/cmake/Qt6")
        set(KRITA_IOS_QT_IMAGE_FORMAT_PLUGINS)
        foreach(config IN LISTS KRITA_IOS_QT_IMAGE_FORMAT_CONFIGS)
            string(REGEX REPLACE ".*/Qt6(Q[A-Za-z0-9]+Plugin)Config\\.cmake$" "\\1" plugin "${config}")
            find_package(Qt6${plugin} ${MIN_QT_VERSION} REQUIRED CONFIG
                PATHS "${KRITA_IOS_QT_IMAGE_FORMATS_DIR}/lib/cmake/Qt6Gui"
                NO_DEFAULT_PATH
            )
            list(APPEND KRITA_IOS_QT_IMAGE_FORMAT_PLUGINS Qt6::${plugin} Qt6::${plugin}_init)
        endforeach()

        # KImageFormats builds its plugins with qt_add_plugin, which installs
        # no CMake package and no initializer for a static plugin. Import each
        # archive by the plugin class that its qt_static_plugin_ symbol names.
        find_package(KF6Archive ${MIN_FRAMEWORKS_VERSION} REQUIRED CONFIG)
        file(GLOB KRITA_IOS_KIMAGEFORMATS_ARCHIVES
            "${KRITA_IOS_KIMAGEFORMATS_DIR}/lib/plugins/imageformats/libkimg_*.a")
        if(NOT KRITA_IOS_KIMAGEFORMATS_ARCHIVES)
            message(FATAL_ERROR "KRITA_IOS_KIMAGEFORMATS_DIR names no KImageFormats prefix")
        endif()
        set(KRITA_IOS_KIMAGEFORMATS_IMPORTS "#include <QtPlugin>\n")
        foreach(archive IN LISTS KRITA_IOS_KIMAGEFORMATS_ARCHIVES)
            execute_process(COMMAND "${CMAKE_NM}" -gU "${archive}"
                OUTPUT_VARIABLE symbols COMMAND_ERROR_IS_FATAL ANY)
            string(REGEX MATCH "qt_static_plugin_[A-Za-z0-9_]+" symbol "${symbols}")
            if(NOT symbol)
                message(FATAL_ERROR "${archive} defines no static Qt plugin")
            endif()
            # The symbol is mangled: qt_static_plugin_<class>v.
            string(REGEX REPLACE "^qt_static_plugin_(.*)v$" "\\1" class "${symbol}")
            string(APPEND KRITA_IOS_KIMAGEFORMATS_IMPORTS "Q_IMPORT_PLUGIN(${class})\n")
        endforeach()
        file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/krita_ios_kimageformats.cpp"
            CONTENT "${KRITA_IOS_KIMAGEFORMATS_IMPORTS}")
    endif()

    find_package(Qt${QT_MAJOR_VERSION} ${MIN_QT_VERSION}
        OPTIONAL_COMPONENTS
        WaylandClient
    )

    find_package(KF6 ${MIN_FRAMEWORKS_VERSION}
        REQUIRED COMPONENTS
        ColorScheme
    )

    # Qt 6.10 has split this into it's own CMake module, it's no longer included with Gui
    if (Qt6Gui_VERSION VERSION_GREATER_EQUAL "6.10.0")
        find_package(Qt6GuiPrivate ${REQUIRED_QT_VERSION} REQUIRED NO_MODULE)
        get_target_property(Qt6Gui_PRIVATE_INCLUDE_DIRS Qt6::GuiPrivate INTERFACE_INCLUDE_DIRECTORIES)

        # QtGui depends on private headers form QtCore as well
        find_package(Qt6CorePrivate ${REQUIRED_QT_VERSION} REQUIRED NO_MODULE)
        get_target_property(Qt6Core_PRIVATE_INCLUDE_DIRS Qt6::CorePrivate INTERFACE_INCLUDE_DIRECTORIES)

        # Currently we depend on the Qt6Gui_PRIVATE_INCLUDE_DIRS variable to selectively include
        # the needed headers, but it will fail to compile in 6.10 since the private headers exist
        # in separate directories. So we'll just shove them into the variable we expect for now.
        list(APPEND Qt6Gui_PRIVATE_INCLUDE_DIRS ${Qt6Core_PRIVATE_INCLUDE_DIRS})
    endif()
endif()

set(HAVE_WAYLAND FALSE)
if (TARGET Qt::WaylandClient)
    message(STATUS "Found Qt::WaylandClient, enabling kritawayland platform")
    set(HAVE_WAYLAND TRUE)

    # Qt 6.10 has split the private module, see above for a better explanation
    if (Qt6Gui_VERSION VERSION_GREATER_EQUAL "6.10.0")
        find_package(Qt6WaylandClientPrivate ${REQUIRED_QT_VERSION} REQUIRED NO_MODULE)
        get_target_property(Qt6WaylandClient_PRIVATE_INCLUDE_DIRS Qt6::WaylandClientPrivate INTERFACE_INCLUDE_DIRECTORIES)
    endif()
endif()

option(KRITA_USE_SURFACE_COLOR_MANAGEMENT_API "Use per-surface color management API (e.g. when using Wayland)" ${HAVE_WAYLAND})
add_feature_info("Enable per-surface color management API" KRITA_USE_SURFACE_COLOR_MANAGEMENT_API "adds support for an independent color space management for the canvas")

if (NOT HAVE_WAYLAND AND KRITA_USE_SURFACE_COLOR_MANAGEMENT_API)
    message(WARNING "KRITA_USE_SURFACE_COLOR_MANAGEMENT_API was set when there is no Wayland support, surface management will be useless as no plugins are built")
endif()

configure_file(cmake/config/config-use-surface-color-management-api.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-use-surface-color-management-api.h)

set(CMAKE_REQUIRED_INCLUDES ${Qt5Core_INCLUDE_DIRS} ${Qt5Gui_INCLUDE_DIRS} ${Qt5Widgets_INCLUDE_DIRS})
set(CMAKE_REQUIRED_LIBRARIES ${Qt5Core_LIBRARIES} ${Qt5Gui_LIBRARIES} ${Qt5Widgets_LIBRARIES})

CHECK_CXX_SOURCE_COMPILES("
#include <QGuiApplication>
int main(int argc, char *argv[]) {
QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::Round);
QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::RoundPreferFloor);
QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
}
"
HAVE_HIGH_DPI_SCALE_FACTOR_ROUNDING_POLICY
)
configure_file(cmake/config/config-high-dpi-scale-factor-rounding-policy.h.in ${CMAKE_CURRENT_BINARY_DIR}/config-high-dpi-scale-factor-rounding-policy.h)

if (WIN32)
    CHECK_CXX_SOURCE_COMPILES("
#include <QtPlatformHeaders/QWindowsWindowFunctions>
int main(int argc, char *argv[]) {
QWindowsWindowFunctions::setHasBorderInFullScreenDefault(true);
}
"
    HAVE_SET_HAS_BORDER_IN_FULL_SCREEN_DEFAULT
    )
    configure_file(cmake/config/config-set-has-border-in-full-screen-default.h.in ${CMAKE_CURRENT_BINARY_DIR}/config-set-has-border-in-full-screen-default.h)

endif (WIN32)


unset(CMAKE_REQUIRED_INCLUDES)
unset(CMAKE_REQUIRED_LIBRARIES)


include (MacroAddFileDependencies)
include (MacroBoolTo01)
include (MacroEnsureOutOfSourceBuild)
macro_ensure_out_of_source_build("In-source builds are not supported. Use a separate build directory.")


# Note: OPTIONAL_COMPONENTS does not seem to be reliable
# (as of ECM 5.15.0, CMake 3.2)

find_package(Qt${QT_MAJOR_VERSION}Quick ${MIN_QT_VERSION})
set_package_properties(Qt${QT_MAJOR_VERSION}Quick PROPERTIES
        DESCRIPTION "QtQuick"
        URL "https://www.qt.io/"
        TYPE OPTIONAL
        PURPOSE "Optionally used for the touch gui for Krita")

macro_bool_to_01(Qt${QT_MAJOR_VERSION}Quick_FOUND HAVE_QT_QUICK)

find_package(Qt${QT_MAJOR_VERSION}QuickWidgets ${MIN_QT_VERSION})
set_package_properties(Qt${QT_MAJOR_VERSION}QuickWidgets PROPERTIES
        DESCRIPTION "QtQuickWidgets"
        URL "https://www.qt.io/"
        TYPE OPTIONAL
        PURPOSE "Optionally used for the touch gui for Krita")

if (Qt${QT_MAJOR_VERSION}QuickWidgets_FOUND)
    find_package(Qt${QT_MAJOR_VERSION}QuickControls2 ${MIN_QT_VERSION})
    set_package_properties(Qt${QT_MAJOR_VERSION}QuickControls2 PROPERTIES
            DESCRIPTION "QtQuickControls"
            URL "https://www.qt.io/"
            TYPE OPTIONAL
            PURPOSE "Optionally used for the touch gui for Krita")

endif()


if (NOT WIN32 AND NOT APPLE AND NOT ANDROID AND NOT HAIKU)
    if (QT_MAJOR_VERSION STREQUAL "5")
        find_package(Qt${QT_MAJOR_VERSION} ${MIN_QT_VERSION} REQUIRED X11Extras)
    endif()

    find_package(Qt${QT_MAJOR_VERSION}DBus ${MIN_QT_VERSION})
    set_package_properties(Qt${QT_MAJOR_VERSION}DBus PROPERTIES
        DESCRIPTION "Qt DBUS integration"
        URL "https://www.qt.io/"
        TYPE OPTIONAL
        PURPOSE "Optionally used to provide a dbus api on Linux")
    macro_bool_to_01(Qt${QT_MAJOR_VERSION}DBus_FOUND HAVE_DBUS)

    find_package(KF${KF_MAJOR}Crash ${MIN_FRAMEWORKS_VERSION})
    macro_bool_to_01(KF${KF_MAJOR}Crash_FOUND HAVE_KCRASH)
    set_package_properties(KF${KF_MAJOR}Crash PROPERTIES
        DESCRIPTION "KDE's Crash Handler"
        URL "https://api.kde.org/kcrash-index.html"
        TYPE OPTIONAL
        PURPOSE "Optionally used to provide crash reporting on Linux")

    find_package(X11 REQUIRED COMPONENTS Xinput)
    set(HAVE_X11 TRUE)
    add_definitions(-DHAVE_X11)

else()
    set(HAVE_DBUS FALSE)
    set(HAVE_X11 FALSE)
endif()


add_definitions(
  -DQT_USE_QSTRINGBUILDER
  -DQT_NO_SIGNALS_SLOTS_KEYWORDS
  -DQT_NO_URL_CAST_FROM_STRING
  -DQT_USE_FAST_CONCATENATION 
  -DQT_USE_FAST_OPERATOR_PLUS
)

# MSVC is unable to disambiguate between definitions of QVector<QPointF> 
# and QPolygonF. This is a known upstream bug e.g.:
# - https://phabricator.kde.org/D21314
# - https://codereview.qt-project.org/c/qt/qtbase/+/180229
# Starting with Qt 5.13, it is impossible to use strict iterators
# wholesale because of:
# https://github.com/qt/qtbase/commit/972f8845a85d6a07140025e4257cb8a1a2699b5d
if (NOT (MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC"))
  add_definitions(-DQT_STRICT_ITERATORS)
endif()

add_compile_definitions(
    QT_DISABLE_DEPRECATED_BEFORE=0x050E00
)

add_definitions(-DTRANSLATION_DOMAIN=\"krita\")

#
# The reason for this mode is that the Debug mode disable inlining
#
if(CMAKE_COMPILER_IS_GNUCXX)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}  -fext-numeric-literals")
endif()

option(KRITA_DEVS "For Krita developers. This modifies the DEBUG build type to use -O3 -g, while still enabling Q_ASSERT. This is necessary because the Qt5 cmake modules normally append QT_NO_DEBUG to any build type that is not labeled Debug")
if (KRITA_DEVS)
    set(CMAKE_CXX_FLAGS_DEBUG "-O3 -g" CACHE STRING "" FORCE)
endif()

if(UNIX)
    set(CMAKE_REQUIRED_LIBRARIES "${CMAKE_REQUIRED_LIBRARIES};m")
endif()

if(WIN32)
    if(MSVC)
        # C4522: 'class' : multiple assignment operators specified
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -wd4522 -wd4138 /Zc:__cplusplus")
        # libs\ui\dialogs\kis_about_application.cpp : fatal error C1128: number of sections exceeded object file format limit: compile with /bigobj
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /bigobj")

        # Enable intrinsics
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /Oi")
        # Favor fast code
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /Ot")
        # Function-level linking
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /Gy")

        # Our code is UTF-8 encoded.
        add_compile_options(/utf-8)
    endif()
endif()

if (MSVC AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang") # Clang/CL is incompatible with this flag
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /RELEASE")
    set(CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS} /RELEASE")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} /RELEASE")
endif()

# Force enable a good many optimizations
if (MSVC AND NOT BUILD_TESTING)
    # Aggressive inlining (Release)
    string(REPLACE "Ob2" "Ob3" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    # Aggressive inlining (RelWithDebInfo)
    string(REPLACE "Ob1" "Ob3" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
    # Whole program optimization
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /GL")
    # For all objects:
    # - strip unused functions
    # - fold identical functions
    # - link-time code generation
    string(REPLACE "INCREMENTAL" "INCREMENTAL:NO" CMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO "${CMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO}")
    string(REPLACE "INCREMENTAL" "INCREMENTAL:NO" CMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO "${CMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO}")
    string(REPLACE "INCREMENTAL" "INCREMENTAL:NO" CMAKE_MODULE_LINKER_FLAGS_RELWITHDEBINFO "${CMAKE_MODULE_LINKER_FLAGS_RELWITHDEBINFO}")
    set(CMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO "${CMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO} /OPT:ICF,REF /LTCG")
    set(CMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO "${CMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO} /OPT:ICF,REF /LTCG")
    set(CMAKE_MODULE_LINKER_FLAGS_RELWITHDEBINFO "${CMAKE_MODULE_LINKER_FLAGS_RELWITHDEBINFO} /OPT:ICF,REF /LTCG")
endif()

# KDECompilerSettings adds the `--export-all-symbols` linker flag.
# We don't really need it.
if(MINGW)
    string(REPLACE "-Wl,--export-all-symbols" "" CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS}")
    string(REPLACE "-Wl,--export-all-symbols" "" CMAKE_MODULE_LINKER_FLAGS "${CMAKE_MODULE_LINKER_FLAGS}")
endif(MINGW)

if(MINGW)
    # Hack CMake's variables to tell AR to create thin archives to reduce unnecessary writes.
    # Source of definition: https://github.com/Kitware/CMake/blob/v3.14.1/Modules/Platform/Windows-GNU.cmake#L128
    # Thin archives: https://sourceware.org/binutils/docs/binutils/ar.html#index-thin-archives
    macro(mingw_use_thin_archive lang)
        foreach(rule CREATE_SHARED_MODULE CREATE_SHARED_LIBRARY LINK_EXECUTABLE)
            string(REGEX REPLACE "(<CMAKE_AR> [^ T]+) " "\\1T " CMAKE_${lang}_${rule} "${CMAKE_${lang}_${rule}}")
        endforeach()
    endmacro()
    mingw_use_thin_archive(CXX)
endif(MINGW)

# enable exceptions globally
# WARNING: in MSVC this will NOT catch exceptions thrown through C code
# see: 
# - https://learn.microsoft.com/en-us/cpp/build/reference/eh-exception-handling-model?view=msvc-170#arguments
# - https://invent.kde.org/frameworks/extra-cmake-modules/-/blob/v5.101.0/kde-modules/KDECompilerSettings.cmake#L502-526
kde_enable_exceptions()

function(krita_select_pch_file targetname pch_file_name)
    #TODO: make kritaimage and kritaglobal targets to link to its own PCH

    if (targetname STREQUAL "kritaglobal")
        set(${pch_file_name} kis_qt_only_pch.h PARENT_SCOPE)
    elseif (targetname STREQUAL "kritaimage")
        set(${pch_file_name} kis_global_pch.h PARENT_SCOPE)
    else ()
        set(immediate_deps $<TARGET_PROPERTY:${targetname},LINK_LIBRARIES>)
        set(depends_on_kritaapplicationui $<IN_LIST:kritaapplicationui,${immediate_deps}>)
        set(depends_on_kritaimage $<IN_LIST:kritaimage,${immediate_deps}>)
        set(depends_on_kritalibkis $<IN_LIST:kritalibkis,${immediate_deps}>)
        set(depends_on_kritalibpaintop $<IN_LIST:kritalibpaintop,${immediate_deps}>)

        set(${pch_file_name} $<IF:$<OR:${depends_on_kritalibpaintop},${depends_on_kritalibkis},${depends_on_kritaapplicationui},${depends_on_kritaimage}>,kis_image_pch.h,kis_global_pch.h> PARENT_SCOPE)
    endif()
endfunction()

# Desktop entries and AppStream metadata serve the freedesktop.org desktops.
# The macOS and iOS bundles carry their own launch metadata in Info.plist.
function(kis_install_desktop_entries)
    if(NOT APPLE)
        install(FILES ${ARGN} DESTINATION ${KDE_INSTALL_APPDIR})
    endif()
endfunction()

macro(kis_add_library)
    # the first run strips only options specific to kis_add_library
    # to create arguments for real add_library call
    cmake_parse_arguments(REAL "" PCH_FILE "" ${ARGV} )
    set(_kis_library_args ${REAL_UNPARSED_ARGUMENTS})
    set(_kis_ios_static_plugin FALSE)
    if(IOS)
        list(FIND _kis_library_args SHARED _kis_shared_index)
        if(NOT _kis_shared_index EQUAL -1)
            list(REMOVE_AT _kis_library_args ${_kis_shared_index})
            list(INSERT _kis_library_args ${_kis_shared_index} STATIC)
        endif()
        list(FIND _kis_library_args MODULE _kis_module_index)
        if(NOT _kis_module_index EQUAL -1)
            list(REMOVE_AT _kis_library_args ${_kis_module_index})
            list(INSERT _kis_library_args ${_kis_module_index} STATIC)
            set(_kis_ios_static_plugin TRUE)
        endif()
    endif()
    add_library(${_kis_library_args})

    if(_kis_ios_static_plugin)
        list(GET REAL_UNPARSED_ARGUMENTS 0 _kis_ios_plugin_target)
        set(_kis_ios_explicit_plugin_factory "")
        foreach(_kis_ios_plugin_source IN LISTS REAL_UNPARSED_ARGUMENTS)
            if(IS_ABSOLUTE "${_kis_ios_plugin_source}")
                set(_kis_ios_plugin_source_path "${_kis_ios_plugin_source}")
            else()
                set(_kis_ios_plugin_source_path "${CMAKE_CURRENT_SOURCE_DIR}/${_kis_ios_plugin_source}")
            endif()

            if(EXISTS "${_kis_ios_plugin_source_path}" AND NOT IS_DIRECTORY "${_kis_ios_plugin_source_path}")
                file(READ "${_kis_ios_plugin_source_path}" _kis_ios_plugin_source_contents)
                string(REGEX MATCH
                    "K_PLUGIN_FACTORY(_WITH_JSON)?[ \t\r\n]*\\([ \t\r\n]*([A-Za-z_][A-Za-z0-9_]*)"
                    _kis_ios_explicit_factory_match
                    "${_kis_ios_plugin_source_contents}"
                )
                if(_kis_ios_explicit_factory_match)
                    set(_kis_ios_explicit_plugin_factory "${CMAKE_MATCH_2}")
                    break()
                endif()
            endif()
        endforeach()

        string(MAKE_C_IDENTIFIER "${_kis_ios_plugin_target}_factory" _kis_ios_plugin_factory)
        if(_kis_ios_explicit_plugin_factory)
            # Shared plugins may reuse generic factory names such as ImportFactory.
            # Rewrite those identifiers per target when the plugins are linked into
            # one iOS executable so their Qt static-plugin symbols remain unique.
            target_compile_definitions(${_kis_ios_plugin_target} PRIVATE
                "${_kis_ios_explicit_plugin_factory}=${_kis_ios_plugin_factory}"
            )
        endif()
        target_compile_definitions(${_kis_ios_plugin_target} PRIVATE
            QT_STATICPLUGIN
            KPLUGINFACTORY_PLUGIN_CLASS_INTERNAL_NAME=${_kis_ios_plugin_factory}
        )
        set_target_properties(${_kis_ios_plugin_target} PROPERTIES
            PLUGIN_INSTALL_NAMESPACE "krita"
            PLUGIN_NAME "${_kis_ios_plugin_target}"
            KRITA_IOS_PLUGIN_FACTORY "${_kis_ios_plugin_factory}"
        )
        set_property(GLOBAL APPEND PROPERTY KRITA_IOS_STATIC_PLUGIN_TARGETS ${_kis_ios_plugin_target})
    endif()

    if (KRITA_ENABLE_PCH)
        # the second run strips out all the option supported by the function
        # to let the script to calculate the number of source files in
        # the library
        set(options INTERFACE STATIC SHARED MODULE EXCLUDE_FROM_ALL OBJECT ALIAS)
        set(one_value_keywords PCH_FILE)
        set(multi_value_keywords)
        cmake_parse_arguments(LOCAL "${options}" "${one_value_keywords}" "" ${ARGV} )

        list(LENGTH LOCAL_UNPARSED_ARGUMENTS source_count)
        list(GET REAL_UNPARSED_ARGUMENTS 0 NEW_LIBRARY_TARGET)

        if (NOT LOCAL_PCH_FILE)
            krita_select_pch_file(${NEW_LIBRARY_TARGET} LOCAL_PCH_FILE)
            #file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/out/${NEW_LIBRARY_TARGET}.txt" CONTENT ${LOCAL_PCH_FILE})
        endif()

        # if the number of sources in the library is greater
        # than a threshold value, then we can try to use PCH
        # for this library

        if (${source_count} GREATER "2" AND
            NOT LOCAL_INTERFACE AND
            NOT LOCAL_ALIAS AND
            LOCAL_PCH_FILE)

            set_property(TARGET ${NEW_LIBRARY_TARGET} PROPERTY PCH_WARN_INVALID TRUE )
            target_precompile_headers(${NEW_LIBRARY_TARGET} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_SOURCE_DIR}/pch/${LOCAL_PCH_FILE}>")
        endif()
    endif()
endmacro()

function(krita_ios_target_static_plugins app_target)
    get_property(_krita_ios_plugins GLOBAL PROPERTY KRITA_IOS_STATIC_PLUGIN_TARGETS)
    if(NOT _krita_ios_plugins)
        return()
    endif()

    set(_registration_source "// Generated by krita_ios_target_static_plugins; do not edit.\n#include <QPluginLoader>\nextern void kRegisterStaticPluginFunction(const QString &, const QString &, QStaticPlugin);\n")
    foreach(_plugin IN LISTS _krita_ios_plugins)
        get_target_property(_factory ${_plugin} KRITA_IOS_PLUGIN_FACTORY)
        if(NOT _factory)
            string(MAKE_C_IDENTIFIER "${_plugin}_factory" _factory)
        endif()
        string(MAKE_C_IDENTIFIER "${_factory}" _factory_identifier)
        set(_factory_owner_variable "_krita_ios_factory_owner_${_factory_identifier}")
        if(DEFINED ${_factory_owner_variable})
            message(FATAL_ERROR
                "iOS static plugins ${_plugin} and ${${_factory_owner_variable}} "
                "use the same Qt plugin factory ${_factory}"
            )
        endif()
        set(${_factory_owner_variable} "${_plugin}")
        string(APPEND _registration_source
            "extern const QT_PREPEND_NAMESPACE(QStaticPlugin) qt_static_plugin_${_factory}();\n"
            "namespace {\n"
            "struct Static_${_factory} {\n"
            "    Static_${_factory}() {\n"
            "        kRegisterStaticPluginFunction(QStringLiteral(\"${_plugin}\"), QStringLiteral(\"krita\"), qt_static_plugin_${_factory}());\n"
            "    }\n"
            "};\n"
            "static Static_${_factory} static_${_factory};\n"
            "}\n"
        )
        target_link_libraries(${app_target} PRIVATE ${_plugin})
    endforeach()

    set(_registration_file "${CMAKE_CURRENT_BINARY_DIR}/${app_target}_ios_static_plugins.cpp")
    file(GENERATE OUTPUT "${_registration_file}" CONTENT "${_registration_source}")
    target_sources(${app_target} PRIVATE "${_registration_file}")
endfunction()

function(krita_ios_add_static_resource resource_name)
    if(IOS)
        set_property(GLOBAL APPEND PROPERTY KRITA_IOS_STATIC_RESOURCE_NAMES "${resource_name}")
    endif()
endfunction()

function(krita_ios_target_static_resources app_target)
    get_property(_krita_ios_resources GLOBAL PROPERTY KRITA_IOS_STATIC_RESOURCE_NAMES)
    if(NOT _krita_ios_resources)
        return()
    endif()

    list(REMOVE_DUPLICATES _krita_ios_resources)
    set(_resource_source "// Generated by krita_ios_target_static_resources; do not edit.\n#include <QResource>\nstatic void kritaInitIOSStaticResources() {\n")
    foreach(_resource IN LISTS _krita_ios_resources)
        string(APPEND _resource_source "        Q_INIT_RESOURCE(${_resource});\n")
    endforeach()
    string(APPEND _resource_source "}\nnamespace {\nstruct KritaIOSStaticResources {\n    KritaIOSStaticResources() { kritaInitIOSStaticResources(); }\n};\nstatic KritaIOSStaticResources kritaIOSStaticResources;\n}\n")

    set(_resource_file "${CMAKE_CURRENT_BINARY_DIR}/${app_target}_ios_static_resources.cpp")
    file(GENERATE OUTPUT "${_resource_file}" CONTENT "${_resource_source}")
    target_sources(${app_target} PRIVATE "${_resource_file}")
endfunction()

# overcome some platform incompatibilities
if(WIN32)
    if (MSVC)
        include_directories(${CMAKE_CURRENT_SOURCE_DIR}/winquirks)
        add_definitions(-D_USE_MATH_DEFINES)
        add_definitions(-DNOMINMAX)
        if(BUILD_TESTING)
            add_subdirectory(winquirks/tests)
        endif()
    endif()
endif()

# set custom krita plugin installdir
if (ANDROID)
    # use default ABI
    if (NOT DEFINED ANDROID_ABI)
        set (ANDROID_ABI arm64-v8a)
    endif()
    if (NOT DEFINED ANDROID_SDK_ROOT)
        message (FATAL_ERROR "ANDROID_SDK_ROOT argument is not set")
    endif()

    set (KRITA_PLUGIN_INSTALL_DIR ${KDE_INSTALL_LIBDIR})
    # set (KDE_INSTALL_DATADIR ${CMAKE_INSTALL_PREFIX}/assets)

    # From ECM
    # Because Qt changes library suffix (to include arch), this changes name of
    # libraries that depend on Qt, but its Find file may not necessarily be
    # adapted for this.
    set(CMAKE_FIND_LIBRARY_SUFFIXES "_${CMAKE_ANDROID_ARCH_ABI}.so" ".so" ".a")
else()
    set (KRITA_PLUGIN_INSTALL_DIR ${KDE_INSTALL_LIBDIR}/kritaplugins)
endif()
# The install arguments of the libraries and of the plugins put static and
# import libraries in the component Devel. ECM's KDE_INSTALL_TARGETS_DEFAULT_ARGS
# uses the same destinations, but its COMPONENT Devel follows OBJECTS and leaves
# the archives in the default component. The iPadOS application install takes
# the default component, so it leaves out the archives that the executable
# links.
set(KRITA_INSTALL_TARGETS_DEFAULT_ARGS
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT Devel)
if(APPLE)
    list(APPEND KRITA_INSTALL_TARGETS_DEFAULT_ARGS BUNDLE DESTINATION ${KDE_INSTALL_BUNDLEDIR})
endif()
set(KRITA_PLUGIN_INSTALL_ARGS
    RUNTIME DESTINATION ${KRITA_PLUGIN_INSTALL_DIR}
    LIBRARY DESTINATION ${KRITA_PLUGIN_INSTALL_DIR}
    ARCHIVE DESTINATION ${KRITA_PLUGIN_INSTALL_DIR} COMPONENT Devel)


 ###########################
############################
## Required dependencies  ##
############################
###########################

# FIXME: Still hardcoded
if (ANDROID)
    set (Boost_COMPILER clang)
    find_package(unwindstack REQUIRED)
endif()

find_package(PNG REQUIRED "1.2.6")

if (APPLE)
    # this is not added correctly on OSX -- see https://forum.kde.org/viewtopic.php?f=139&t=101867&p=221242#p221242
    include_directories(SYSTEM ${PNG_INCLUDE_DIR})
endif()

if (MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    string(REGEX REPLACE "([0-9])\\.([0-9])(\\.[0-9])?" "\\1"
        KRITA_boost_COMPILER_VERSION ${CMAKE_CXX_COMPILER_VERSION})
    set(Boost_COMPILER "mgw${KRITA_boost_COMPILER_VERSION}")
endif()

find_package(Boost 1.69 REQUIRED)
set_package_properties(Boost PROPERTIES
    DESCRIPTION "Boost provides free peer-reviewed portable C++ source libraries."
    URL "https://www.boost.org"
    TYPE REQUIRED)
target_link_libraries(Boost::boost
    INTERFACE
        Boost::disable_autolinking
)

# Disallow usage of std::unary_function. 
# See https://github.com/boostorg/container_hash/issues/22
# and https://releases.llvm.org/15.0.0/projects/libcxx/docs/ReleaseNotes.html#deprecations-and-removals
if(Boost_VERSION VERSION_LESS "1.81.0")
target_compile_definitions(Boost::boost
    INTERFACE
        BOOST_NO_CXX98_FUNCTION_BASE
)
endif()

find_package(Immer REQUIRED)
find_package(Zug REQUIRED)
find_package(Lager REQUIRED)
# The lager target does not name the header libraries that its headers include.
target_link_libraries(lager INTERFACE zug Boost::boost)

##
## Test for GNU Scientific Library
##
find_package(GSL)
set_package_properties(GSL PROPERTIES
    URL "https://www.gnu.org/software/gsl"
    TYPE RECOMMENDED
    PURPOSE "Required by Krita's Transform tool.")
macro_bool_to_01(GSL_FOUND HAVE_GSL)
configure_file(cmake/config/config-gsl.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-gsl.h )

 ###########################
############################
## Optional dependencies  ##
############################
###########################


find_package(WebP 1.2.0 COMPONENTS demux mux)
set_package_properties(WebP PROPERTIES
    URL "https://developers.google.com/speed/webp"
    TYPE OPTIONAL
    PURPOSE "Required by the WebP plugin"
)

##
## Test for KSeExpr
##
if (QT_MAJOR_VERSION STREQUAL "5")
    find_package(KSeExpr 4.0.0.0)
else()
    find_package(KSeExpr 6.0.0.0)
endif() 
set_package_properties(KSeExpr PROPERTIES
    URL "https://invent.kde.org/graphics/kseexpr"
    TYPE OPTIONAL
    PURPOSE "Required by the SeExpr generator layer"
)
macro_bool_to_01(KSeExpr_FOUND HAVE_SEEXPR)
configure_file(cmake/config/config-seexpr.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-seexpr.h )

find_package(ZLIB REQUIRED)
set_package_properties(ZLIB PROPERTIES
    DESCRIPTION "Compression library"
    URL "https://www.zlib.net/"
    TYPE REQUIRED
    PURPOSE "Required by Krita's PNG and PSD support")
macro_bool_to_01(ZLIB_FOUND HAVE_ZLIB)

find_package(OpenEXR)
macro_bool_to_01(OpenEXR_FOUND HAVE_OPENEXR)
if(OpenEXR_FOUND)
    set(LINK_OPENEXR_LIB OpenEXR::IlmImf)
endif()

find_package(TIFF)
set_package_properties(TIFF PROPERTIES
    DESCRIPTION "TIFF Library and Utilities"
    URL "http://www.libtiff.org"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita TIFF filter")
if(TIFF_FOUND)
    include(CheckLibTIFFPSDSupport)
else()
    set(TIFF_HAS_PSD_TAGS FALSE)
    set(TIFF_CAN_WRITE_PSD_TAGS FALSE)
endif()
configure_file(cmake/config/config-tiff.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-tiff.h)

find_package(JPEG)
set_package_properties(JPEG PROPERTIES
    DESCRIPTION "Free library for JPEG image compression. Note that libjpeg8 is NOT supported."
    URL "https://www.libjpeg-turbo.org"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita JPEG filter")
if (JPEG_FOUND)
    macro_bool_to_01(JPEG_FOUND HAVE_JPEG)
endif()

find_package(libjpeg-turbo 2.1.3 COMPONENTS turbojpeg)
set_package_properties(libjpeg-turbo PROPERTIES
    DESCRIPTION "libjpeg-turbo is a JPEG image codec that uses SIMD instructions (MMX, SSE2, AVX2, Neon, AltiVec) to accelerate baseline JPEG compression and decompression on x86, x86-64, Arm, and PowerPC systems, as well as progressive JPEG compression on x86 and x86-64 systems."
    URL "https://www.libjpeg-turbo.org"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita JPEG and TIFF filters")
macro_bool_to_01(libjpeg-turbo_FOUND HAVE_JPEG_TURBO)
configure_file(cmake/config/config-jpeg.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-jpeg.h )

if(libjpeg-turbo_FOUND)
    set(JPEG_TURBO_LIBRARIES libjpeg-turbo::turbojpeg)
endif()

find_package(GIF)
set_package_properties(GIF PROPERTIES
    DESCRIPTION "Library for loading and saving gif files."
    URL "http://giflib.sourceforge.net/"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita GIF filter")

find_package(HEIF "1.11.0")
set_package_properties(HEIF PROPERTIES
    DESCRIPTION "Library for loading and saving heif files."
    URL "https://github.com/strukturag/libheif"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita HEIF filter")

find_package(OpenJPEG "2.3.0")
set_package_properties(OpenJPEG PROPERTIES
    DESCRIPTION "Library for loading and saving jp2000 files."
    URL "https://www.openjpeg.org/"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita JP2000 filter")

find_package(JPEGXL 0.7.0)
set_package_properties(JPEGXL PROPERTIES
    DESCRIPTION "JPEG XL is a royalty-free raster-graphics file format that supports both lossy and lossless compression and is experimentally supported by Chrome, Firefox, and Edge."
    URL "https://github.com/libjxl/libjxl"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita JPEG-XL filter")

find_package(FFTW3)
set_package_properties(FFTW3 PROPERTIES
    DESCRIPTION "A fast, free C FFT library"
    URL "http://www.fftw.org/"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita for fast convolution operators and some G'Mic features")
macro_bool_to_01(FFTW3_FOUND HAVE_FFTW3)
if (FFTW3_FOUND)
    # GMic uses the Threads library if available.
    find_library(FFTW3_THREADS_LIB fftw3_threads PATHS ${FFTW3_LIBRARY_DIRS})
endif()

find_package(OpenColorIO 2.0.0)
set_package_properties(OpenColorIO PROPERTIES
    DESCRIPTION "The OpenColorIO Library"
    URL "https://www.opencolorio.org"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita LUT docker")
macro_bool_to_01(OpenColorIO_FOUND HAVE_OCIO)
configure_file(cmake/config/config-ocio.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-ocio.h)

set_package_properties(PythonLibrary PROPERTIES
    DESCRIPTION "Python Library"
    URL "https://www.python.org"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita PyQt plugin")
macro_bool_to_01(Python_Development_FOUND HAVE_PYTHONLIBS)

find_package(SIP "4.19.13")
set_package_properties(SIP PROPERTIES
    DESCRIPTION "Support for generating SIP Python bindings"
    URL "https://github.com/Python-SIP/sip"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita PyQt plugin")
macro_bool_to_01(SIP_FOUND HAVE_SIP)

if (QT_MAJOR_VERSION STREQUAL "5")
    find_package(PyQt5 "5.6.0")
    set_package_properties(PyQt5 PROPERTIES
        DESCRIPTION "Python bindings for Qt5."
        URL "https://www.riverbankcomputing.com/software/pyqt/download"
        TYPE OPTIONAL
        PURPOSE "Required by the Krita PyQt plugin")
    macro_bool_to_01(PYQT5_FOUND HAVE_PYQT5)

    set(PYQT_VERSION_TAG ${PYQT5_VERSION_TAG})
    set(PYQT_SIP_NAME ${PYQT5_SIP_NAME})
    set(PYQT_SIP_TAGS ${PYQT5_SIP_TAGS})
    set(PYQT_SIP_DIR ${PYQT5_SIP_DIR})

elseif (QT_MAJOR_VERSION STREQUAL "6")
    find_package(PyQt6 "6.7.0")
    set_package_properties(PyQt6 PROPERTIES
        DESCRIPTION "Python bindings for Qt6."
        URL "https://www.riverbankcomputing.com/software/pyqt/download"
        TYPE OPTIONAL
        PURPOSE "Required by the Krita PyQt plugin")
    macro_bool_to_01(PYQT6_FOUND HAVE_PYQT6)

    set(PYQT_VERSION_TAG ${PYQT6_VERSION_TAG})
    set(PYQT_SIP_NAME ${PYQT6_SIP_NAME})
    set(PYQT_SIP_TAGS ${PYQT6_SIP_TAGS})
    set(PYQT_SIP_DIR ${PYQT6_SIP_DIR})
endif()

find_package(Mlt7)
set_package_properties(Mlt7 PROPERTIES DESCRIPTION "Media Lovin' Toolkit (Multimedia Framework)"
                URL "https://mltframework.org/"
                PURPOSE "Required to do audio/video synchronization and processing. No MLT = No Audio! ")
if (Mlt7_FOUND)
    find_package(SDL2 REQUIRED)
    set_package_properties(SDL2 PROPERTIES DESCRIPTION "Simple DirectMedia Layer 2"
                URL "https://www.libsdl.org/"
                PURPOSE "Required for MLT to render audio buffers. Required **only** when MLT is found on the system." )
endif()
macro_bool_to_01(Mlt7_FOUND HAVE_MLT)
configure_file(cmake/config/config-mlt.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config-mlt.h)

find_package(LibMyPaint 1.4.0)
set_package_properties(LibMyPaint PROPERTIES
    DESCRIPTION "MyPaint brush engine API for C/C++"
    TYPE OPTIONAL
    PURPOSE "Required for the MyPaint brush engine")

##
## Look for OpenGL
##
# TODO: see if there is a better check for QtGui being built with opengl support (and thus the QOpenGL* classes)
if (QT_MAJOR_VERSION STREQUAL "5")
    if(Qt5Gui_OPENGL_IMPLEMENTATION)
        message(STATUS "Found QtGui OpenGL support")
    else()
        message(FATAL_ERROR  "Did NOT find QtGui OpenGL support. Check your Qt configuration. You cannot build Krita without Qt OpenGL support.")
    endif()
endif()

##
## Test for eigen3
##
find_package(Eigen3 5 NO_MODULE)
if(NOT Eigen3_FOUND)
    find_package(Eigen3 3.3 REQUIRED NO_MODULE)
endif()
set_package_properties(Eigen3 PROPERTIES
    DESCRIPTION "C++ template library for linear algebra"
    URL "http://eigen.tuxfamily.org"
    TYPE REQUIRED)

##
## Test for exiv2
##
find_package(LibExiv2 0.16 REQUIRED)

##
## Test for lcms
##
find_package(LCMS2 2.4 REQUIRED)
set_package_properties(LCMS2 PROPERTIES
    DESCRIPTION "LittleCMS Color management engine"
    URL "http://www.littlecms.com"
    TYPE REQUIRED
    PURPOSE "Will be used for color management and is necessary for Krita")
if(LCMS2_FOUND)
    if(NOT ${LCMS2_VERSION} VERSION_LESS 2.4 )
        set(HAVE_LCMS24 TRUE)
    endif()
    set(HAVE_REQUIRED_LCMS_VERSION TRUE)
    set(HAVE_LCMS2 TRUE)

    include(CheckIncludeFileCXX)

    set(CMAKE_REQUIRED_INCLUDES ${LCMS2_INCLUDE_DIRS})
    set(CMAKE_REQUIRED_LIBRARIES ${LCMS2_LIBRARIES})

    if(LCMS2_FAST_FLOAT_INCLUDE_DIR)
        message(STATUS "Found LittleCMS's fast float plugin")
        set(HAVE_LCMS_FAST_FLOAT_PLUGIN 1)
    endif()
endif()

##
## Test for xsimd
##
## xsimd has `SameMajorVersion` compatibility option set
## in `write_basic_package_version_file`, so we cannot just
## write a version range in the find_package call. Instead we
## should try all the supported versions manually
##
## We're trying out more recent versions first to make
## set_package_properties report the lowest one if no
## xsimd is found
##
foreach(xsimd_version 14 13 12 11 10 9 8.1.0)
    if(NOT xsimd_FOUND)
        find_package(xsimd ${xsimd_version})
    endif()
endforeach()

set_package_properties(xsimd PROPERTIES
    DESCRIPTION "C++ wrappers for SIMD intrinsics"
    URL "https://github.com/xtensor-stack/xsimd"
    TYPE REQUIRED
    PURPOSE "Required by Krita for vectorization")

if (xsimd_FOUND)
    macro(ko_compile_for_all_implementations_no_scalar _objs _src)
        if("aarch64" IN_LIST XSIMD_ARCH)
            xsimd_compile_for_all_implementations(${_objs} ${_src} FLAGS ${xsimd_ARCHITECTURE_FLAGS} ONLY NEON64)
        endif()

        if ("arm" IN_LIST XSIMD_ARCH)
            xsimd_compile_for_all_implementations(${_objs} ${_src} FLAGS ${xsimd_ARCHITECTURE_FLAGS} ONLY NEON)
        endif()

        if ("x86" IN_LIST XSIMD_ARCH OR "x86-64" IN_LIST XSIMD_ARCH)
            xsimd_compile_for_all_implementations(${_objs} ${_src} FLAGS ${xsimd_ARCHITECTURE_FLAGS} ONLY SSE2 SSSE3 SSE4_1 AVX AVX2+FMA)
        endif()
    endmacro()

    macro(ko_compile_for_all_implementations _objs _src)
        xsimd_compile_for_all_implementations(${_objs} ${_src} FLAGS ${xsimd_ARCHITECTURE_FLAGS} ONLY Scalar)
        ko_compile_for_all_implementations_no_scalar(${_objs} ${_src})
    endmacro()
else()
    # Make noop functions as they are used in nested cmake files
    # without guards
    macro(ko_compile_for_all_implementations_no_scalar _objs _src)
    endmacro()

    macro(ko_compile_for_all_implementations _objs _src)
    endmacro()
endif()

##
## Test endianness
##
include (TestBigEndian)
test_big_endian(CMAKE_WORDS_BIGENDIAN)

##
## Test for qt-poppler
##
find_package(Poppler COMPONENTS Qt${QT_MAJOR_VERSION})
link_static_pkg_config_dependencies(Poppler::Core poppler)
link_static_pkg_config_dependencies(Poppler::Qt${QT_MAJOR_VERSION} poppler-qt${QT_MAJOR_VERSION})
set_package_properties(Poppler PROPERTIES
    DESCRIPTION "A PDF rendering library"
    URL "https://poppler.freedesktop.org/"
    TYPE OPTIONAL
    PURPOSE "Required by the Krita PDF filter.")

##
## Test for libav on Android and iPadOS
##
if(ANDROID OR IOS)
    find_package(PkgConfig REQUIRED)
    set_package_properties(PkgConfig PROPERTIES
        DESCRIPTION "pkg-config"
        URL "https://www.freedesktop.org/wiki/Software/pkg-config/"
        TYPE REQUIRED
        PURPOSE "Needed to find ffmpeg libraries on Android and iPadOS."
    )

    pkg_check_modules(LibAV REQUIRED IMPORTED_TARGET GLOBAL
        libavcodec
        libavfilter
        libavformat
        libavutil
        libswscale
    )
    if(TARGET PkgConfig::LibAV)
        if(APPLE AND LibAV_LDFLAGS_OTHER)
            # CMake removes repeated link options, which leaves one -framework
            # for several names. Keep the options together as one item.
            list(JOIN LibAV_LDFLAGS_OTHER " " LIBAV_LINK_OPTIONS)
            set_property(TARGET PkgConfig::LibAV PROPERTY
                INTERFACE_LINK_OPTIONS "SHELL:${LIBAV_LINK_OPTIONS}")
        endif()
        add_library(LibAV ALIAS PkgConfig::LibAV)
    endif()

    # The PkgConfig and FeatureSummary modules don't play nice with each other
    # on their own, so this has to be set manually for the summary to show up.
    if(TARGET LibAV)
        set_property(GLOBAL APPEND PROPERTY PACKAGES_FOUND LibAV)
    else()
        set_property(GLOBAL APPEND PROPERTY PACKAGES_NOT_FOUND LibAV)
    endif()

    set_package_properties(LibAV PROPERTIES
        DESCRIPTION "FFmpeg libraries"
        URL "https://ffmpeg.org/"
        TYPE REQUIRED
        PURPOSE "Needed to render animations and timelapses on Android and iPadOS."
    )
endif()

##
## Test for quazip
##
find_package(QUAZIP 0.6)
set_package_properties(QUAZIP PROPERTIES
    DESCRIPTION "A library for reading and writing zip files"
    URL "https://stachenov.github.io/quazip/"
    TYPE REQUIRED
    PURPOSE "Needed for reading and writing KRA and ORA files"
)

##
## Test for KDcraw
##
if (QT_MAJOR_VERSION STREQUAL "6")
    find_package(KDcrawQt6 5.0.0)
    # The package configuration of a static KDcraw creates LibRaw::LibRaw.
    link_static_pkg_config_dependencies(LibRaw::LibRaw libraw)
    set_package_properties(KDcrawQt6 PROPERTIES
        DESCRIPTION "A thread-safe wrapper around libraw"
        URL "https://invent.kde.org/graphics/libkdcraw"
        TYPE OPTIONAL
        PURPOSE "Needed for reading RAW files"
    )
else()
    find_package(KF5KDcraw 5.0.0)
    set_package_properties(KF5KDcraw PROPERTIES
        DESCRIPTION "A thread-safe wrapper around libraw"
        URL "https://invent.kde.org/graphics/libkdcraw"
        TYPE OPTIONAL
        PURPOSE "Needed for reading RAW files"
    )
endif()

##
## Check for freetype
##
find_package(Freetype 2.11.0 REQUIRED)
link_static_pkg_config_dependencies(Freetype::Freetype freetype2)
set_package_properties(Freetype PROPERTIES
    DESCRIPTION "A library for rendering glyphs"
    URL "https://download.savannah.gnu.org/releases/freetype"
    TYPE REQUIRED
    PURPOSE "Needed for rendering text vector shapes."
)

##
## Check for HarfBuzz
##
if (QT_MAJOR_VERSION STREQUAL "6")
    find_package(HarfBuzz 2.7.4 REQUIRED)
else()
    find_package(HarfBuzz 4.0 REQUIRED)
endif()
link_static_pkg_config_dependencies(HarfBuzz::HarfBuzz harfbuzz)
set_package_properties(HarfBuzz PROPERTIES
    DESCRIPTION "OpenType text shaping engine"
    URL "https://harfbuzz.github.io"
    TYPE REQUIRED
    PURPOSE "Needed for rendering text vector shapes."
)
# Note: We now build a patched raqm from source with Krita.

##
## Check for fontconfig
##
find_package(Fontconfig 2.13.1 REQUIRED)
link_static_pkg_config_dependencies(Fontconfig::Fontconfig fontconfig)
set_package_properties(Fontconfig PROPERTIES
    TYPE REQUIRED
    PURPOSE "Needed for getting font file information."
)
##
## Check for libunibreak
##
find_package(libunibreak 5.0 REQUIRED)
set_package_properties(libunibreak PROPERTIES
    DESCRIPTION "Implementation of the line breaking and word breaking algorithms as described in Unicode Standard Annex 14 and Unicode Standard Annex 29"
    URL "https://github.com/adah1972/libunibreak"
    TYPE REQUIRED
    PURPOSE "Needed for rendering text vector shapes."
)

##
## Build vendored libraries
##

# Allow specification of a directory with pre-downloaded
# requirements. This download directory is used for 3rdparty_vendor
# download

if(DEFINED ENV{EXTERNALS_DOWNLOAD_DIR})
    set(EXTERNALS_DOWNLOAD_DIR $ENV{EXTERNALS_DOWNLOAD_DIR})
endif()

if(NOT IS_DIRECTORY ${EXTERNALS_DOWNLOAD_DIR})
    message(WARNING "No externals download dir set, default location inside build tree is used. Use -DEXTERNALS_DOWNLOAD_DIR to override")
else()
    file(TO_CMAKE_PATH "${EXTERNALS_DOWNLOAD_DIR}" EXTERNALS_DOWNLOAD_DIR)
endif()

add_subdirectory(3rdparty_vendor)

##
## Test for Atomics
##
include(CheckAtomic)

 ############################
#############################
## Add Krita helper macros ##
#############################
############################

include(KritaAddBrokenUnitTest)
include(MacroKritaAddBenchmark)

 ####################
#####################
## Define includes ##
#####################
####################

# for config.h and <toplevel/foo.h> includes (if any?)
include_directories(BEFORE ${CMAKE_CURRENT_SOURCE_DIR}
                           ${CMAKE_CURRENT_BINARY_DIR}
)

if(BUILD_TESTING)
    add_subdirectory(sdk/tests)
endif()

# The QML modules of LibrePaint install below KDE_INSTALL_QMLDIR, which some
# packages move from the default lib/qml to follow their Qt; the QML engine
# looks there relative to the application root.
if(IS_ABSOLUTE "${KDE_INSTALL_QMLDIR}")
    file(RELATIVE_PATH KRITA_QML_INSTALL_DIR "${CMAKE_INSTALL_PREFIX}" "${KDE_INSTALL_QMLDIR}")
else()
    set(KRITA_QML_INSTALL_DIR "${KDE_INSTALL_QMLDIR}")
endif()
# LibrePaint embeds its QML in resources. The deployment of Qt scans these
# source directories, which hold all code of the application, for the QML
# modules to bundle, so QML added anywhere in them is covered.
set(KRITA_QML_SOURCE_ROOTS
    ${CMAKE_SOURCE_DIR}/libs
    ${CMAKE_SOURCE_DIR}/plugins
    ${CMAKE_SOURCE_DIR}/qmlmodules
    ${CMAKE_SOURCE_DIR}/krita
)

add_subdirectory(libs)
if(NOT IOS OR KRITA_IOS_BUILD_QML_MODULES)
    add_subdirectory(qmlmodules)
endif()
if(NOT IOS OR KRITA_IOS_BUILD_PLUGINS)
    if(IOS)
        # Ignore any MODULE targets created by test scaffolding before the real
        # iOS plugin profile is entered.
        set_property(GLOBAL PROPERTY KRITA_IOS_STATIC_PLUGIN_TARGETS "")
    endif()
    add_subdirectory(plugins)
endif()
if (BUILD_TESTING)
    if(ANDROID)
        add_subdirectory(benchmarks EXCLUDE_FROM_ALL)
    else()
        add_subdirectory(benchmarks)
    endif()
endif()
if(ANDROID AND NOT QT_MAJOR_VERSION STREQUAL "6")
    message(FATAL_ERROR "Android builds require Qt 6")
endif()
add_subdirectory(krita)

if(IOS)
    if(Mlt7_FOUND)
        # MLT reads its profiles, presets and module descriptions from the
        # application bundle; the static MLT sets the paths to this place.
        get_filename_component(LIBREPAINT_IOS_MLT_DATA_DIR "${Mlt7_DIR}/../../../share/mlt" ABSOLUTE)
        if(NOT IS_DIRECTORY "${LIBREPAINT_IOS_MLT_DATA_DIR}")
            message(FATAL_ERROR "The MLT package omits its data: ${LIBREPAINT_IOS_MLT_DATA_DIR}")
        endif()
        install(DIRECTORY "${LIBREPAINT_IOS_MLT_DATA_DIR}/" DESTINATION "${KDE_INSTALL_DATADIR}/mlt-7")
    endif()
    # The frameworks and KSeExpr install their catalogs in their own prefixes;
    # the application looks them up in its share/locale, as upstream Krita's
    # packages carry them from the shared dependency prefix.
    foreach(catalog_package
            KF${KF_MAJOR}Archive
            KF${KF_MAJOR}Codecs KF${KF_MAJOR}ColorScheme KF${KF_MAJOR}Completion
            KF${KF_MAJOR}Config KF${KF_MAJOR}CoreAddons KF${KF_MAJOR}GuiAddons
            KF${KF_MAJOR}I18n KF${KF_MAJOR}ItemViews KF${KF_MAJOR}WidgetsAddons
            KSeExpr)
        # find_package() caches the directory of the package configuration.
        # kseexpr-config.cmake sets a plain KSeExpr_DIR to the prefix, which
        # hides that cache entry from ${KSeExpr_DIR}.
        if(DEFINED CACHE{${catalog_package}_DIR})
            get_filename_component(catalog_locale_dir "$CACHE{${catalog_package}_DIR}/../../../share/locale" ABSOLUTE)
            if(IS_DIRECTORY "${catalog_locale_dir}")
                install(DIRECTORY "${catalog_locale_dir}/" DESTINATION "${KDE_INSTALL_LOCALEDIR}")
            endif()
        endif()
    endforeach()
    # Qt's catalogs are platform-independent data; nix/qt-translations.nix
    # provides them. krita/main.cc loads them from the bundle's translations.
    set(LIBREPAINT_QT_TRANSLATIONS_DIR "" CACHE PATH "Directory of the Qt translation catalogs the iPadOS application carries")
    if(NOT IS_DIRECTORY "${LIBREPAINT_QT_TRANSLATIONS_DIR}")
        message(FATAL_ERROR "Set LIBREPAINT_QT_TRANSLATIONS_DIR to the Qt translation catalogs")
    endif()
    install(DIRECTORY "${LIBREPAINT_QT_TRANSLATIONS_DIR}/" DESTINATION "LibrePaint.app/translations"
        FILES_MATCHING PATTERN "qt_*.qm" PATTERN "qtbase_*.qm" PATTERN "qtdeclarative_*.qm")
    # The packages of the iPadOS application install the application with
    # this script.
    configure_file(packaging/ios/app-install.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/ios-app-install.cmake @ONLY)
endif()

configure_file(cmake/config/KoConfig.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/KoConfig.h )
configure_file(cmake/config/KoTestConfig.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/KoTestConfig.h )
configure_file(cmake/config/config_convolution.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config_convolution.h)

if(WIN32 AND KRITA_INSTALL_NSIS_INSTALLER)
    include(${CMAKE_CURRENT_LIST_DIR}/packaging/windows/installer/ConfigureInstallerNsis.cmake)
endif()

message("\nBroken tests:")
foreach(tst ${KRITA_BROKEN_TESTS})
    message("    * ${tst}")
endforeach()

if(APPLE AND NOT IOS)
    # fix macos test rpath
    macos_test_fixrpath(${KRITA_TESTS_TARGET})
endif()

# scripts/check-build-configuration.py compares this file between the builds.
feature_summary(FILENAME "${CMAKE_BINARY_DIR}/feature-summary.txt" WHAT ALL)
feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)

# A missing optional package drops its feature from the application. The
# distributed application has all of these features, so its builds enable this
# option.
option(KRITA_REQUIRE_DISTRIBUTION_FEATURES "Fail the configuration when a package of a distributed feature is missing" OFF)
if(KRITA_REQUIRE_DISTRIBUTION_FEATURES)
    set(required_packages
        FFTW3
        GIF
        GSL
        HEIF
        JPEG
        JPEGXL
        KDcrawQt6
        KSeExpr
        LibMyPaint
        Mlt7
        OpenColorIO
        OpenEXR
        OpenJPEG
        Poppler
        Qt6Quick
        Qt6QuickControls2
        Qt6QuickWidgets
        SQLite3
        TIFF
        WebP
        libjpeg-turbo
    )
    list(APPEND required_packages PyQt6 PythonLibrary SIP)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND required_packages KF6Crash Qt6DBus Qt6WaylandClient)
    endif()
    if(WIN32)
        # The icon of LibrePaint.exe.
        list(APPEND required_packages IcoTool)
    endif()
    # CMAKE_REQUIRE_FIND_PACKAGE_<name> would also apply to the searches inside
    # cmake/modules, such as the one of FindWebP.cmake that may fail.
    get_property(found_packages GLOBAL PROPERTY PACKAGES_FOUND)
    set(missing_packages ${required_packages})
    list(REMOVE_ITEM missing_packages ${found_packages})
    if(missing_packages)
        list(JOIN missing_packages ", " missing_packages)
        message(FATAL_ERROR "KRITA_REQUIRE_DISTRIBUTION_FEATURES: packages not found: ${missing_packages}")
    endif()
endif()


ki18n_install(po)
