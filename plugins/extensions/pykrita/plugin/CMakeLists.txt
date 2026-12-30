# NOTE Disable trivial Qt keywords due conflicts w/ some Python.h header
# (at least version 3.3 of it has a member PyType_Spec::slots)
add_definitions(-DQT_NO_KEYWORDS)
configure_file(config.h.cmake ${CMAKE_CURRENT_BINARY_DIR}/config.h)

set(SOURCES
    utilities.cpp
    PykritaModule.cpp
    PythonPluginManager.cpp
    PythonPluginsModel.cpp
)

ki18n_wrap_ui(SOURCES
    info.ui
    manager.ui
)

kis_add_library(pykrita STATIC ${SOURCES})

target_include_directories(pykrita SYSTEM PUBLIC "${PYTHON_INCLUDE_DIRS}")

target_link_libraries(
    pykrita
    ${PYTHON_LIBRARY}
    kritaapplicationui
    kritalibkis
  )

if (QT_MAJOR_VERSION STREQUAL "6")
    target_link_libraries(pykrita KF6::ColorScheme)
endif()

if (IOS)
    # iPadOS loads no extension module from a file. The executable links the
    # krita module, PyQt6 and the extension modules of the interpreter, and
    # utilities.cpp registers the modules as built-in modules.
    foreach(_module QtCore QtGui QtWidgets QtXml sip)
        find_library(PYQT6_${_module}_LIBRARY PyQt6_${_module} REQUIRED)
        target_link_libraries(pykrita ${PYQT6_${_module}_LIBRARY})
    endforeach()
    # The ctypes, zlib and bz2 modules of the interpreter call libffi, zlib
    # and the libbz2 of the SDK.
    find_library(LIBFFI_LIBRARY ffi REQUIRED)
    target_link_libraries(pykrita python_module_PyKrita_krita ${LIBFFI_LIBRARY} ZLIB::ZLIB bz2)
    target_compile_definitions(pykrita PRIVATE LIBREPAINT_PYTHON_BUILTIN_MODULES)
endif()

kis_add_library(kritapykrita MODULE
    plugin.cpp
    pyqtpluginsettings.cpp
  )

target_link_libraries(
    kritapykrita
    kritaapplication
    pykrita
  )

if (MINGW)
    target_compile_definitions(pykrita PRIVATE _hypot=hypot)
endif()
if (WIN32)
    # Banish Python 3.8 from mucking up Boost.Assert use of snprintf.
    # https://github.com/boostorg/system/issues/32
    target_compile_definitions(pykrita PRIVATE HAVE_SNPRINTF=1)
endif (WIN32)

install(TARGETS kritapykrita ${KRITA_PLUGIN_INSTALL_ARGS})

# Install "built-in" api
install(
    DIRECTORY krita
    DESTINATION ${KRITA_PYTHON_LIBS_INSTALL_DIR}
    FILES_MATCHING PATTERN "*.py"
)
