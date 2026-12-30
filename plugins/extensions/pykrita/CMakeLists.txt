if (HAVE_PYQT${QT_MAJOR_VERSION} AND HAVE_SIP AND HAVE_PYTHONLIBS)

    include_directories(${CMAKE_CURRENT_SOURCE_DIR} ${PYTHON_INCLUDE_PATH})

    # Android packages the share directory as assets, which the application
    # unpacks into its files directory where Python reads them, and its lib
    # directory as the native libraries that the system loads. The iPadOS
    # bundle carries the share directory.
    if (ANDROID OR IOS)
        set(KRITA_PYTHON_LIBS_INSTALL_DIR ${KDE_INSTALL_DATADIR}/krita-python-libs)
    else()
        set(KRITA_PYTHON_LIBS_INSTALL_DIR ${KDE_INSTALL_LIBDIR}/krita-python-libs)
    endif()

    IF(${SIP_VERSION_STR} VERSION_LESS 5)
        include_directories(${SIP_INCLUDE_DIR})
    ENDIF(${SIP_VERSION_STR} VERSION_LESS 5)
    add_subdirectory(sip)
    add_subdirectory(plugin)

    if (IOS)
        # The bundle carries the pure Python part of the standard library and
        # of PyQt6; the executable holds the extension modules.
        get_filename_component(_python_prefix "${Python_INCLUDE_DIR}/../.." ABSOLUTE)
        set(_python_directory "python${Python_VERSION_MAJOR}.${Python_VERSION_MINOR}")
        install(DIRECTORY "${_python_prefix}/share/${_python_directory}/"
            DESTINATION "${KDE_INSTALL_DATADIR}/${_python_directory}")
        find_path(PYQT6_PACKAGE_DIR PyQt6/__init__.py
            PATH_SUFFIXES "share/${_python_directory}/site-packages" REQUIRED)
        install(DIRECTORY "${PYQT6_PACKAGE_DIR}/PyQt6"
            DESTINATION "${KDE_INSTALL_DATADIR}/${_python_directory}/site-packages")
    endif()
    # An Android or iPadOS application cannot start a command line program.
    if (NOT ANDROID AND NOT IOS)
        add_subdirectory(kritarunner)
    endif()

endif ()
