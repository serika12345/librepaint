#!/usr/bin/env python3
"""Compare the CMake configuration of the incremental and the Nix builds.

Both builds read the same CMake files, but the presets, the Nix recipe and the
environment can still select other features.  The comparison covers what the
configuration resolved to:

  option    the options that the CMake files declare, and a few CMake settings,
  feature   the packages and features of CMake's feature summary, and
  define    the macros of the generated configuration headers.

nix/build-configuration/<platform>.json records the configuration of the Nix
build, so the comparison of a build tree reads files and does not call Nix.
An intended difference is listed with its reason in
nix/build-configuration/expected-differences.json; any other difference fails.

Linux, Windows and Android build on the Linux host; macOS and iOS on the macOS
host.

  check-build-configuration.py --platform P --build-tree DIR
                                              compare the tree of platform P;
                                              the incremental builds run this
  check-build-configuration.py --nix          configure the Nix builds of this
                                              host and compare them with the records
  check-build-configuration.py --update       write the records from those builds
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
from typing import Dict, List, NamedTuple, Set

TEST_DIRECTORIES = {"tests", "autotests", "benchmarks"}
CMAKE_SETTINGS = {
    "BUILD_TESTING",
    "CMAKE_BUILD_TYPE",
    "CMAKE_OSX_DEPLOYMENT_TARGET",
    "LIBREPAINT_CHANNEL",
    "MACOS_MINIMUM_VERSION",
}
# Its macros hold the file name of the Python library and the version of sip,
# which change with every update of nixpkgs.
VERSION_HEADERS = {"plugins/extensions/pykrita/plugin/config.h"}
OPTION = re.compile(r"^\s*option\s*\(\s*(\w+)", re.MULTILINE)
KINDS = ("option", "feature", "define")
ABSENT = "absent"

Configuration = Dict[str, Dict[str, str]]


def cmake_inputs(root: Path) -> List[Path]:
    """Return the CMake files of the product."""
    paths = [root / "CMakeLists.txt"]
    for directory in ("cmake", "krita", "libs", "plugins", "3rdparty_vendor", "qmlmodules"):
        for pattern in ("CMakeLists.txt", "*.cmake"):
            paths += (root / directory).rglob(pattern)
    return [path for path in paths if path.is_file()]


def declared_options(root: Path) -> Set[str]:
    """Return the names of the options that the CMake files declare."""
    names: Set[str] = set()
    for path in cmake_inputs(root):
        names.update(OPTION.findall(path.read_text(encoding="utf-8", errors="replace")))
    return names


def read_cache(path: Path) -> Dict[str, str]:
    cache = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        match = re.match(r"([A-Za-z_][\w.-]*):\w+=(.*)$", line)
        if match:
            cache[match.group(1)] = match.group(2)
    return cache


def read_features(path: Path) -> Dict[str, str]:
    """Parse the sections and the ' * name' entries of a feature summary."""
    features: Dict[str, str] = {}
    state = ""
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        entry = re.match(r"\s*\* ([^,(]+)", line)
        if entry and state:
            features[entry.group(1).strip()] = state
        elif "The following" in line:
            lowered = line.lower()
            missing = "not been found" in lowered or "disabled" in lowered
            state = "off" if missing else "on"
    return features


def read_defines(path: Path) -> Dict[str, str]:
    defines = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        defined = re.match(r"\s*#\s*define\s+(\w+)(?:\s+(.*?))?\s*$", line)
        undefined = re.match(r"\s*/\*\s*#\s*undef\s+(\w+)\s*\*/", line)
        if defined:
            defines[defined.group(1)] = defined.group(2) or ""
        elif undefined:
            defines[undefined.group(1)] = "undefined"
    return defines


def read_configuration(directory: Path, options: Set[str]) -> Configuration:
    """Read the configuration of a build tree or of a copy of its files."""
    cache = read_cache(directory / "CMakeCache.txt")
    build = cache["CMAKE_CACHEFILE_DIR"]
    source = cache["CMAKE_HOME_DIRECTORY"]

    def normalize(value: str) -> str:
        value = value.replace(build, "<build>").replace(source, "<source>")
        # The store names carry versions and the name of the derivation itself.
        return re.sub(r"/nix/store/[a-z0-9]{32}-[^/\"]+", "<store>", value)

    configuration: Configuration = {kind: {} for kind in KINDS}
    for name in sorted((options | CMAKE_SETTINGS) & set(cache)):
        value = cache[name]
        if value.upper() in {"ON", "TRUE", "YES", "1"}:
            value = "ON"
        elif value.upper() in {"OFF", "FALSE", "NO", "0"}:
            value = "OFF"
        configuration["option"][name] = normalize(value)

    configuration["feature"] = read_features(directory / "feature-summary.txt")

    for parent, children, files in os.walk(directory):
        children[:] = [
            child
            for child in children
            if child != "CMakeFiles"
            and not child.endswith("_autogen")
            and child not in TEST_DIRECTORIES
        ]
        for name in files:
            if name != "KoConfig.h" and not re.match(r"config([-_].*)?\.h$", name):
                continue
            path = Path(parent, name)
            relative = path.relative_to(directory).as_posix()
            if relative in VERSION_HEADERS:
                continue
            for macro, value in read_defines(path).items():
                configuration["define"][f"{relative}:{macro}"] = normalize(value)
    return configuration


def differences(incremental: Configuration, nix: Configuration) -> List[dict]:
    result = []
    for kind in KINDS:
        left = incremental.get(kind, {})
        right = nix.get(kind, {})
        for name in sorted(set(left) | set(right)):
            found = {
                "kind": kind,
                "name": name,
                "incremental": left.get(name, ABSENT),
                "nix": right.get(name, ABSENT),
            }
            if found["incremental"] != found["nix"]:
                result.append(found)
    return result


def unexpected(found: List[dict], expected: List[dict], platform_name: str) -> List[str]:
    """Return a message for each difference that expected-differences.json does not list."""
    listed = [
        {key: entry[key] for key in ("kind", "name", "incremental", "nix")}
        for entry in expected
        if platform_name in entry["platforms"]
    ]
    return [
        f"{platform_name}: {difference['kind']} {difference['name']}:"
        f" incremental {difference['incremental']!r}, nix {difference['nix']!r}"
        for difference in found
        if difference not in listed
    ]


class Platform(NamedTuple):
    name: str
    host: str
    system: str


PLATFORMS = (
    Platform("linux", "Linux", "x86_64-linux"),
    Platform("windows", "Linux", "x86_64-linux"),
    Platform("android", "Linux", "x86_64-linux"),
    Platform("android-x86_64", "Linux", "x86_64-linux"),
    Platform("macos", "Darwin", "aarch64-darwin"),
    Platform("ios", "Darwin", "aarch64-darwin"),
)


def nix_configuration(root: Path, item: Platform, options: Set[str]) -> Configuration:
    attribute = f"git+file://{root}#legacyPackages.{item.system}.buildConfigurations.{item.name}"
    output = subprocess.run(
        ["nix", "build", "--no-link", "--print-out-paths", attribute],
        check=True,
        stdout=subprocess.PIPE,
        text=True,
    ).stdout.strip()
    return read_configuration(Path(output), options)


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--nix", action="store_true", help="compare the records with Nix")
    parser.add_argument("--update", action="store_true", help="write the records from Nix")
    parser.add_argument(
        "--platform",
        action="append",
        default=[],
        choices=[item.name for item in PLATFORMS],
        help="check only this platform",
    )
    parser.add_argument("--build-tree", type=Path, help="the build tree of the one --platform")
    args = parser.parse_args(argv)
    if (args.build_tree is None) != (args.nix or args.update):
        parser.error("give either --build-tree or one of --nix and --update")
    if args.build_tree is not None and len(args.platform) != 1:
        parser.error("--build-tree needs exactly one --platform")
    root = args.root.resolve()
    selected = [item for item in PLATFORMS if not args.platform or item.name in args.platform]
    records = root / "nix" / "build-configuration"
    options = declared_options(root)
    problems: List[str] = []
    states = []

    if args.nix or args.update:
        for item in selected:
            if item.host != platform.system():
                continue
            current = nix_configuration(root, item, options)
            record = records / f"{item.name}.json"
            if args.update:
                record.write_text(
                    json.dumps(current, indent=1, sort_keys=True) + "\n", encoding="utf-8"
                )
            for found in differences(current, json.loads(record.read_text(encoding="utf-8"))):
                problems.append(
                    f"{item.name}: the record is outdated; run --update:"
                    f" {found['kind']} {found['name']}:"
                    f" record {found['nix']!r}, nix {found['incremental']!r}"
                )
            states.append(f"{item.name}: {'written' if args.update else 'record matches Nix'}")
    else:
        expected = json.loads((records / "expected-differences.json").read_text(encoding="utf-8"))
        name = selected[0].name
        record = json.loads((records / f"{name}.json").read_text(encoding="utf-8"))
        found = differences(read_configuration(args.build_tree.resolve(), options), record)
        problems = unexpected(found, expected, name)
        states.append(f"{name}: checked")

    for problem in problems:
        print(problem, file=sys.stderr)
    if problems:
        print(f"check-build-configuration: {len(problems)} violation(s)", file=sys.stderr)
        return 1
    print(f"check-build-configuration: OK ({'; '.join(states)})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
