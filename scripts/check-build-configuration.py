#!/usr/bin/env python3
"""Compare the CMake configuration of the incremental and the Nix builds.

Both builds read the same CMake files, but the presets, the Nix recipe and the
environment can still select other features.  The comparison covers what the
configuration resolved to and not the options that were passed:

  option    the options that the CMake files declare, and a few CMake settings,
  feature   the packages and features of CMake's feature summary,
  define    the macros of the generated configuration headers,
  target    the targets of the product; test directories are left out, and
  install   the directories below the prefix that receive files.

nix/build-configuration/<platform>.json records the configuration of the Nix
build, so the daily comparison reads files and does not call Nix.  An intended
difference is listed in nix/build-configuration/expected-differences.json with
its reason.  An unlisted difference fails, and so does an entry without a
reason or an entry that no longer matches a difference.

  check-build-configuration.py            compare the existing build trees
  check-build-configuration.py --nix      configure the Nix build of this host
                                          and compare it with the record
  check-build-configuration.py --update   write the record from that build
"""

from __future__ import annotations

import argparse
import fnmatch
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
from typing import Dict, List, NamedTuple, Optional, Set

TEST_DIRECTORIES = {"tests", "autotests", "benchmarks"}
CMAKE_SETTINGS = {
    "BUILD_TESTING",
    "CMAKE_BUILD_TYPE",
    "CMAKE_OSX_DEPLOYMENT_TARGET",
    "LIBREPAINT_CHANNEL",
    "MACOS_MINIMUM_VERSION",
}
# Targets that CMake, Qt or KDE's modules add to a directory.
UTILITY_TARGETS = re.compile(
    r"^(edit_cache|rebuild_cache|list_install_components|install|install/.*|test|uninstall"
    r"|benchmark|buildtests|all_.*|(po|ts)files(-.*)?|.*_autogen.*|.*_qmllint.*|.*_other_files|generate_.*)$"
)
OPTION = re.compile(r"^\s*option\s*\(\s*(\w+)", re.MULTILINE)
DESTINATION = re.compile(r'DESTINATION "([^"]+)"')
KINDS = ("option", "feature", "define", "target", "install")
ABSENT = "absent"

Configuration = Dict[str, Dict[str, str]]


class Difference(NamedTuple):
    kind: str
    name: str
    incremental: str
    nix: str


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
            if name == "cmake_install.cmake":
                text = Path(parent, name).read_text(encoding="utf-8", errors="replace")
                for destination in DESTINATION.findall(text):
                    for prefix in ("${CMAKE_INSTALL_PREFIX}", cache["CMAKE_INSTALL_PREFIX"]):
                        destination = destination.replace(prefix, "<prefix>")
                    configuration["install"][normalize(destination)] = "used"
            if name == "KoConfig.h" or re.match(r"config([-_].*)?\.h$", name):
                path = Path(parent, name)
                relative = path.relative_to(directory).as_posix()
                for macro, value in read_defines(path).items():
                    configuration["define"][f"{relative}:{macro}"] = normalize(value)

    targets = (directory / "CMakeFiles" / "TargetDirectories.txt").read_text(encoding="utf-8")
    for line in targets.splitlines():
        relative = line[len(build) + 1 :] if line.startswith(f"{build}/") else line
        parent, _, target = relative.rpartition("CMakeFiles/")
        target = target[: -len(".dir")] if target.endswith(".dir") else target
        if UTILITY_TARGETS.match(target) or not TEST_DIRECTORIES.isdisjoint(parent.split("/")):
            continue
        configuration["target"][f"{parent}{target}"] = "built"
    return configuration


def differences(incremental: Configuration, nix: Configuration) -> List[Difference]:
    result = []
    for kind in KINDS:
        left = incremental.get(kind, {})
        right = nix.get(kind, {})
        for name in sorted(set(left) | set(right)):
            values = (left.get(name, ABSENT), right.get(name, ABSENT))
            if values[0] != values[1]:
                result.append(Difference(kind, name, *values))
    return result


def judge(found: List[Difference], expected: List[dict], platform_name: str) -> List[str]:
    """Return a message for each difference or entry that fails the check."""
    problems = []
    entries = [entry for entry in expected if platform_name in entry["platforms"]]
    used = [False] * len(entries)
    for difference in found:
        for index, entry in enumerate(entries):
            if (
                entry["kind"] == difference.kind
                and fnmatch.fnmatchcase(difference.name, entry["name"])
                and entry.get("incremental", difference.incremental) == difference.incremental
                and entry.get("nix", difference.nix) == difference.nix
            ):
                used[index] = True
                break
        else:
            problems.append(
                f"{platform_name}: {difference.kind} {difference.name}:"
                f" incremental {difference.incremental!r}, nix {difference.nix!r}"
            )
    for entry, matched in zip(entries, used):
        if not entry.get("reason"):
            problems.append(f"{platform_name}: {entry['name']}: the entry gives no reason")
        if not matched:
            problems.append(f"{platform_name}: {entry['name']}: the entry matches no difference")
    return problems


def newer_input(root: Path, build: Path) -> Optional[Path]:
    """Return a CMake file that changed after the tree was configured."""
    configured = (build / "build.ninja").stat().st_mtime
    inputs = [root / "CMakePresets.json", *cmake_inputs(root)]
    return next((path for path in inputs if path.stat().st_mtime > configured), None)


def nix_configuration(root: Path, name: str, options: Set[str]) -> Configuration:
    system = {"linux": "x86_64-linux", "macos": "aarch64-darwin"}[name]
    attribute = f"git+file://{root}#legacyPackages.{system}.buildConfigurations.{name}"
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
    parser.add_argument("--nix", action="store_true", help="also check the record against Nix")
    parser.add_argument("--update", action="store_true", help="write the record from Nix")
    args = parser.parse_args(argv)
    root = args.root.resolve()
    records = root / "nix" / "build-configuration"
    options = declared_options(root)
    problems: List[str] = []

    if args.nix or args.update:
        host = {"Linux": "linux", "Darwin": "macos"}[platform.system()]
        current = nix_configuration(root, host, options)
        record = records / f"{host}.json"
        if args.update:
            record.write_text(json.dumps(current, indent=1, sort_keys=True) + "\n", encoding="utf-8")
            print(f"check-build-configuration: wrote {record.relative_to(root)}")
        for item in differences(current, json.loads(record.read_text(encoding="utf-8"))):
            problems.append(
                f"{host}: the record is outdated; run --update: {item.kind} {item.name}:"
                f" record {item.nix!r}, nix {item.incremental!r}"
            )

    expected = json.loads((records / "expected-differences.json").read_text(encoding="utf-8"))
    states = []
    for name in ("linux", "macos"):
        build = root / "build" / f"tdd-{name}"
        if not (build / "build.ninja").is_file():
            states.append(f"{name}: no build tree")
            continue
        newer = newer_input(root, build)
        if newer:
            states.append(f"{name}: not checked, {newer.relative_to(root)} is newer than the build tree")
            continue
        record = json.loads((records / f"{name}.json").read_text(encoding="utf-8"))
        problems += judge(
            differences(read_configuration(build, options), record), expected, name
        )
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
