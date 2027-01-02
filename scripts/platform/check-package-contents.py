#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Compare a final package with the contents that the Krita build installs.

The expected contents come from three sources:

  install:<path>  every file of the Krita install prefix, which is the tree
                  that install_manifest.txt lists;
  plugin:<path>   every Qt plugin of the given Qt plugin trees;
  qml:<module>    every QML module that qmlimportscanner finds for the QML
                  sources of the repository.

Each platform maps an entry to the path that its package holds, or on iPadOS
to the Qt static plugin symbol that the executable defines. An entry that the
package lacks fails the check unless packaging/<platform>/package-exclusions.json
(packaging/ios for iPadOS) names it with a reason, and an exclusion that matches no missing entry fails
as stale. The same file lists the features that README.md and README.ja.md
name as unavailable on the platform; the readme command compares them.

The features command compares the CMake feature summary of each mobile build,
as nix/build-configuration records it, with the desktop build of the machine
that builds it. A feature that the desktop build enables and the mobile build
does not fails unless the "features" list of the mobile exclusions names it.
The qt-plugins command compares the Qt plugin trees of a mobile build with the
Qt plugin trees of the desktop build in the same way, with the "qtPlugins"
list.
"""

from __future__ import annotations

import argparse
import fnmatch
import json
import os
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys
import zipfile

PLATFORMS = ("linux", "windows", "macos", "android", "ipados")
README_ROWS = {"linux": "Linux", "windows": "Windows", "macos": "macOS",
               "android": "Android", "ipados": "iPadOS"}
NONE_TEXT = {"en": "None", "ja": "なし"}
JOINERS = {"en": ", ", "ja": "、"}
# An install entry that the platform links into another file by design.
NOT_SHIPPED = ""


def c_identifier(text: str) -> str:
    return re.sub(r"[^0-9A-Za-z_]", "_", text)


def map_entry(platform: str, kind: str, root: Path, rel: str, extra: dict, abi: str):
    """Return the package path or symbol of an entry, or None if the platform has none."""
    path = PurePosixPath(rel)
    if platform == "linux":
        # The AppImage holds the Nix store paths of the closure as they are.
        return str(root / rel).lstrip("/") if kind != "qml" else f"{str(root).lstrip('/')}/{rel}/qmldir"
    if platform == "windows":
        if kind == "qml" and "installDir" in extra:
            # KisQQuickWidget adds KRITA_QML_INSTALL_DIR below the application
            # root to the QML import paths, so the modules of the install
            # prefix stay where the install put them.
            return f"{extra['installDir']}/{rel}/qmldir"
        return {"install": rel, "plugin": f"bin/plugins/{rel}", "qml": f"bin/qml/{rel}/qmldir"}[kind]
    if platform == "macos":
        if kind == "plugin":
            return f"Contents/PlugIns/{rel}"
        if kind == "qml":
            return f"Contents/Resources/qml/{rel}/qmldir"
        for source, target in (("bin/LibrePaint.app/Contents/", "Contents/"),
                               ("bin/", "Contents/MacOS/"),
                               ("lib/kritaplugins/", "Contents/PlugIns/kritaplugins/"),
                               ("lib/qt-6/qml/", "Contents/Resources/qml/"),
                               ("lib/", "Contents/Frameworks/"),
                               ("plugins/", "Contents/PlugIns/"),
                               ("share/", "Contents/Resources/share/"),
                               ("translations/", "Contents/translations/")):
            if rel.startswith(source):
                return target + rel.removeprefix(source)
        return None
    if platform == "android":
        if kind == "qml":
            plugin = extra.get("plugin")
            return f"lib/{abi}/lib{plugin}_{abi}.so" if plugin else None
        if path.suffix == ".so" and (kind == "plugin" or rel.startswith("lib/")):
            name = path.name
            if kind == "install" and path.parent.name == "mlt-7":
                # package-product stages the MLT modules under this prefix.
                return f"lib/{abi}/lib_mltplugin_{name.removeprefix('libmlt')}"
            if kind == "plugin" and not name.startswith("lib"):
                # QPluginLoader on Android looks up <category>/<name> as
                # lib<category>_<name>_<abi>.so in the native library directory.
                return f"lib/{abi}/lib{rel.removesuffix('.so').replace('/', '_')}_{abi}.so"
            return f"lib/{abi}/{name if name.startswith('lib') else 'lib_' + name}"
        for source, target in (("share/locale/", "assets/locale/"),
                               ("translations/", "assets/locale/"),
                               ("share/", "assets/"), ("etc/", "assets/etc/")):
            if rel.startswith(source):
                return target + rel.removeprefix(source)
        return None
    # iPadOS links every plugin statically and carries its data in share.
    if kind == "qml":
        classname = extra.get("classname")
        return f"symbol:qt_static_plugin_{classname}" if classname else None
    if kind == "plugin":
        return extra.get("symbol")
    if rel.startswith("lib/kritaplugins/") and path.suffix == ".so":
        return f"symbol:qt_static_plugin_{c_identifier(path.stem)}_factory"
    if rel.startswith("lib/krita-python-libs/"):
        return "share/" + rel.removeprefix("lib/")
    if rel.startswith("share/"):
        return rel
    # The desktop prefix stands in for the iPadOS install: its executables,
    # headers and libraries are linked into the iPadOS executable, which the
    # plugin and QML symbols and the otool check of nix/ios/ipa.nix cover.
    return NOT_SHIPPED


def static_plugin_symbols(binary: Path, nm: str) -> set[str]:
    """The Qt static plugin functions that a Mach-O file or archive defines."""
    output = subprocess.run([nm, "-U", str(binary)],
                            capture_output=True, text=True, check=True).stdout
    # Q_IMPORT_PLUGIN names a C++ function, _Z<length><name>v once mangled.
    return {name[:int(length)] for length, name in
            re.findall(r"_Z(\d+)(qt_static_plugin_\w+)", output)}


def expected_entries(options) -> dict[str, str | None]:
    entries: dict[str, str | None] = {}
    for prefix in options.install_prefix:
        root = prefix.resolve()
        for path in sorted(root.rglob("*")):
            if path.is_file() or path.is_symlink():
                rel = path.relative_to(root).as_posix()
                entries[f"install:{rel}"] = map_entry(options.platform, "install", root, rel, {}, options.abi)
    for tree in options.qt_plugins:
        root = tree.resolve()
        for path in sorted(root.rglob("*")):
            if not path.is_file() or path.suffix not in (".so", ".dll", ".dylib", ".a"):
                continue
            rel = path.relative_to(root).as_posix()
            if options.platform == "ipados":
                for symbol in sorted(static_plugin_symbols(path, options.nm)):
                    entries[f"plugin:{rel}:{symbol}"] = f"symbol:{symbol}"
            else:
                entries[f"plugin:{rel}"] = map_entry(options.platform, "plugin", root, rel, {}, options.abi)
    if options.qmlimportscanner:
        repo = Path(__file__).resolve().parents[2]
        command = [options.qmlimportscanner, "-rootPath", str(repo / "qmlmodules"),
                   "-rootPath", str(repo / "plugins")]
        for directory in options.qml_import_path:
            command += ["-importPath", str(directory)]
        # The scanner reports the files that an installed qmldir lists but
        # that the module compiled into its plugin.
        scan = subprocess.run(command, capture_output=True, text=True, check=True).stdout
        for module in json.loads(scan):
            if module.get("type") != "module" or not module.get("path"):
                continue
            root = Path(module["path"]).parents[len(PurePosixPath(module["relativePath"]).parts) - 1]
            for prefix in options.install_prefix:
                if root.is_relative_to(prefix.resolve()):
                    module = {**module, "installDir": root.relative_to(prefix.resolve()).as_posix()}
            entries[f"qml:{module['name']}"] = map_entry(
                options.platform, "qml", root, module["relativePath"], module, options.abi)
    return entries


def package_contents(package: Path, executable: str | None, nm: str) -> set[str]:
    if package.is_dir():
        # Follow the symbolic links of a bundle, such as Contents/lib, and
        # keep directories, which a symbolic link of the install prefix names.
        names = set()
        for directory, subdirectories, files in os.walk(package, followlinks=True):
            for name in subdirectories + files:
                names.add((Path(directory) / name).relative_to(package).as_posix())
        app = package
    else:
        with zipfile.ZipFile(package) as archive:
            names = set(archive.namelist())
        app = None
    # An IPA holds its application below Payload/<name>.app/.
    for name in list(names):
        match = re.match(r"Payload/[^/]+\.app/(.+)", name)
        if match:
            names.add(match.group(1))
    if executable:
        binary = app / executable if app else None
        if binary is None:
            with zipfile.ZipFile(package) as archive:
                member = next(n for n in archive.namelist() if n.endswith(f".app/{executable}"))
                binary = Path(os.environ.get("TMPDIR", "/tmp")) / "package-contents-executable"
                binary.write_bytes(archive.read(member))
        names |= {f"symbol:{symbol}" for symbol in static_plugin_symbols(binary, nm)}
    return names


def check_package(options) -> int:
    exclusions = json.loads(options.exclusions.read_text("utf-8"))["exclusions"]
    contents = package_contents(options.package, options.executable, options.nm)
    missing = sorted(key for key, target in expected_entries(options).items()
                     if target != NOT_SHIPPED and (target is None or target not in contents))
    return report(options.platform, "the Krita build", missing, exclusions, options.package)


def report(platform: str, label: str, missing, exclusions, package) -> int:
    used: set[int] = set()
    unexplained = []
    for key in missing:
        hits = [i for i, entry in enumerate(exclusions) if fnmatch.fnmatchcase(key, entry["match"])]
        used.update(hits)
        if not hits:
            unexplained.append(key)
    stale = [entry["match"] for i, entry in enumerate(exclusions) if i not in used]
    for key in unexplained:
        print(f"check-package-contents: {platform}: missing {key}", file=sys.stderr)
    for match in stale:
        print(f"check-package-contents: {platform}: stale exclusion {match}", file=sys.stderr)
    if unexplained or stale:
        return 1
    print(f"check-package-contents: {platform}: {package} matches {label}")
    return 0


# The desktop build that each mobile build is compared with: the one that the
# same machine builds.
DESKTOP_REFERENCE = {"android": "linux", "ipados": "macos"}


def exclusions_of(root: Path, platform: str, section: str) -> list:
    directory = "ios" if platform == "ipados" else platform
    path = root / "packaging" / directory / "package-exclusions.json"
    return json.loads(path.read_text("utf-8"))[section]


def check_features(options) -> int:
    def record(platform):
        name = "ios" if platform == "ipados" else platform
        path = options.root / "nix" / "build-configuration" / f"{name}.json"
        return json.loads(path.read_text("utf-8"))["feature"]

    status = 0
    for platform, desktop in DESKTOP_REFERENCE.items():
        mobile, reference = record(platform), record(desktop)
        missing = sorted(f"feature:{name}" for name, state in reference.items()
                         if state == "on" and mobile.get(name) != "on")
        status |= report(platform, f"the features of the {desktop} build", missing,
                         exclusions_of(options.root, platform, "features"),
                         "the feature summary")
    return status


def qt_plugin_keys(trees, abi: str = "") -> set[str]:
    """category/name of each Qt plugin of the trees, as a desktop build names it."""
    keys = set()
    for tree in trees:
        root = tree.resolve()
        for path in root.rglob("*"):
            if not path.is_file() or path.suffix not in (".so", ".dll", ".dylib", ".a"):
                continue
            category = path.parent.relative_to(root).as_posix()
            name = path.stem.removeprefix("lib")
            # Android names a plugin plugins_<category>_<name>_<abi>.
            name = name.removeprefix(f"plugins_{category.replace('/', '_')}_").removesuffix(f"_{abi}")
            keys.add(f"qt-plugin:{category}/{name.removeprefix('lib')}")
    return keys


def check_qt_plugins(options) -> int:
    missing = sorted(qt_plugin_keys(options.desktop_qt_plugins)
                     - qt_plugin_keys(options.qt_plugins, options.abi))
    desktop = DESKTOP_REFERENCE[options.platform]
    return report(options.platform, f"the Qt plugins of the {desktop} build", missing,
                  json.loads(options.exclusions.read_text("utf-8"))["qtPlugins"],
                  "the Qt build")


def check_readme(options) -> int:
    status = 0
    for language, readme in (("en", options.readme), ("ja", options.readme_ja)):
        text = readme.read_text("utf-8")
        for platform in PLATFORMS:
            directory = "ios" if platform == "ipados" else platform
            path = options.root / "packaging" / directory / "package-exclusions.json"
            features = [item[language] for item in json.loads(path.read_text("utf-8"))["unavailable"]]
            expected = JOINERS[language].join(features) or NONE_TEXT[language]
            if language == "en" and len(features) > 1:
                expected = ", ".join(features[:-1]) + ", and " + features[-1]
            row = f"| {README_ROWS[platform]} | {expected} |"
            if row not in text.splitlines():
                print(f"check-package-contents: {readme.name} lacks the row: {row}", file=sys.stderr)
                status = 1
    return status


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    package = commands.add_parser("package")
    package.add_argument("--platform", choices=PLATFORMS, required=True)
    package.add_argument("--package", type=Path, required=True)
    package.add_argument("--exclusions", type=Path, required=True)
    package.add_argument("--install-prefix", type=Path, action="append", default=[])
    package.add_argument("--qt-plugins", type=Path, action="append", default=[])
    package.add_argument("--qmlimportscanner")
    package.add_argument("--qml-import-path", type=Path, action="append", default=[])
    package.add_argument("--abi", default="")
    package.add_argument("--executable", help="iPadOS executable inside the application")
    package.add_argument("--nm", default="nm")
    features = commands.add_parser("features")
    features.add_argument("--root", type=Path, default=Path("."))
    qt_plugins = commands.add_parser("qt-plugins")
    qt_plugins.add_argument("--platform", choices=tuple(DESKTOP_REFERENCE), required=True)
    qt_plugins.add_argument("--qt-plugins", type=Path, action="append", default=[])
    qt_plugins.add_argument("--desktop-qt-plugins", type=Path, action="append", default=[])
    qt_plugins.add_argument("--abi", default="")
    qt_plugins.add_argument("--exclusions", type=Path, required=True)
    readme = commands.add_parser("readme")
    readme.add_argument("--root", type=Path, default=Path("."))
    readme.add_argument("--readme", type=Path, default=Path("README.md"))
    readme.add_argument("--readme-ja", type=Path, default=Path("README.ja.md"))
    options = parser.parse_args()
    return {"package": check_package,
            "features": check_features, "qt-plugins": check_qt_plugins,
            "readme": check_readme}[options.command](options)


if __name__ == "__main__":
    raise SystemExit(main())
