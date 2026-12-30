"""Write the CMake project that compiles the generated PyQt6 bindings.

nix/ios/python.nix runs sip-build, whose builder records each module of the
bindings as module.json in the build directory of the module. This script
reads those records and prints a CMakeLists.txt that builds every module as a
static library named libPyQt6_<module>.a.

Usage: pyqt6-cmake.py BUILD_DIR MODULE...
"""

import json
import os
import sys

# The Qt packages whose headers each module includes. The QtGui bindings
# include rhi/qrhi.h, which Qt installs with the private headers, and the
# QtWidgets bindings include the QtGui bindings.
QT_COMPONENTS = {
    "QtCore": ["Core"],
    "QtGui": ["Core", "Gui", "GuiPrivate"],
    "QtWidgets": ["Core", "Gui", "GuiPrivate", "Widgets"],
    "QtXml": ["Core", "Xml"],
}


def cmake_path(path):
    return '"' + path.replace("\\", "/").replace('"', '\\"') + '"'


def main():
    build_dir = os.path.abspath(sys.argv[1])
    modules = sys.argv[2:]
    components = sorted({c for m in modules for c in QT_COMPONENTS[m]})

    lines = [
        "cmake_minimum_required(VERSION 3.21)",
        "project(PyQt6Static LANGUAGES CXX)",
        "set(CMAKE_CXX_STANDARD 17)",
        "set(CMAKE_CXX_STANDARD_REQUIRED ON)",
        "set(CMAKE_AUTOMOC ON)",
        "find_package(Qt6 REQUIRED COMPONENTS {})".format(" ".join(components)),
    ]

    for module in modules:
        with open(os.path.join(build_dir, module, "module.json")) as f:
            record = json.load(f)
        directory = record["directory"]

        def absolute(path):
            return path if os.path.isabs(path) else os.path.join(directory, path)

        target = "PyQt6_" + module
        files = [absolute(p) for p in record["sources"] + record["headers"]]
        lines.append("add_library({} STATIC {})".format(
            target, " ".join(cmake_path(p) for p in files)))
        includes = [directory, build_dir] + [absolute(p) for p in record["include_dirs"]]
        lines.append("target_include_directories({} PRIVATE {})".format(
            target, " ".join(cmake_path(p) for p in includes)))
        if record["define_macros"]:
            lines.append("target_compile_definitions({} PRIVATE {})".format(
                target, " ".join(record["define_macros"])))
        lines.append("target_link_libraries({} PRIVATE {})".format(
            target, " ".join("Qt6::" + c for c in QT_COMPONENTS[module])))
        lines.append("install(TARGETS {} ARCHIVE DESTINATION lib)".format(target))

    print("\n".join(lines))


if __name__ == "__main__":
    main()
