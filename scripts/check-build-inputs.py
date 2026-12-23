#!/usr/bin/env python3
"""Check that the Nix build sees every source file an incremental build reads.

The Nix build compiles a filtered copy of the files git knows, while an
incremental build reads the work tree.  A file that is missing from the filter
or from git therefore builds incrementally and fails in Nix, or silently drops
out of the packaged application.

nix/build-source.json holds the filter; flake.nix reads the same file.  This
script collects the files that the existing incremental build trees read:

  deps      the headers the compiler recorded in .ninja_deps,
  manifest  the sources and the CMake inputs named in build.ninja, and
  install   the files that the generated cmake_install.cmake scripts copy.

Each file inside the repository has to match the filter of that platform and to
be known to git.  Files below a test directory are exempt when a test reads
them; check-test-gating.py covers the CMake side of that rule.

A platform without a build tree is reported as not checked.  Nothing is built
and Nix is not called.
"""

from __future__ import annotations

import argparse
import array
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
from typing import Dict, Iterable, Iterator, List, NamedTuple, Set, Tuple

DEPS_SIGNATURE = b"# ninjadeps\n"
DEPS_VERSION = 4

# Files that the Nix compilation source leaves out on purpose, with the reason.
# An entry is a file or a directory of the named platforms.
EXPECTED = (
    (
        ("linux", "macos"),
        "CMakePresets.json",
        "holds the options of the incremental native build",
    ),
    (
        ("android",),
        "packaging/android/apk",
        "nix/android/default.nix packages it as apkSource, outside the compilation",
    ),
)


class BuildTree(NamedTuple):
    platform: str
    source: Path
    build: Path


class DamagedLog(Exception):
    """A dependency log whose path ids are out of sequence."""

    def __init__(self, path: Path, offset: int) -> None:
        super().__init__(path, offset)
        self.path = path
        self.offset = offset


class Finding(NamedTuple):
    platform: str
    path: str
    problem: str


def load_filter(path: Path) -> Tuple[List[str], List[str], Dict[str, List[str]]]:
    data = json.loads(path.read_text(encoding="utf-8"))
    return data["entries"], data["testDirectories"], data["platformEntries"]


def read_ninja_deps(path: Path) -> Iterator[Tuple[str, List[str]]]:
    """Yield each output with the dependencies of its latest record."""
    data = path.read_bytes()
    if not data.startswith(DEPS_SIGNATURE):
        raise ValueError(f"{path} is not a ninja dependency log")
    offset = len(DEPS_SIGNATURE)
    (version,) = struct.unpack_from("<i", data, offset)
    if version != DEPS_VERSION:
        raise ValueError(f"{path} has version {version}; expected {DEPS_VERSION}")
    offset += 4

    paths: List[str] = []
    latest: Dict[int, Tuple[int, int]] = {}
    while offset + 4 <= len(data):
        (header,) = struct.unpack_from("<I", data, offset)
        offset += 4
        size = header & 0x7FFFFFFF
        # A build that is running or was interrupted leaves a partial record.
        if offset + size > len(data):
            break
        if header & 0x80000000:
            (output,) = struct.unpack_from("<i", data, offset)
            # The output id and its 64 bit time precede the dependency ids.
            latest[output] = (offset + 12, offset + size)
        else:
            # Ninja stores the complement of the path id.  Two ninja processes
            # in one tree write an id twice.  Ninja 1.13.2 truncates the log
            # behind that record, so every later run stops there again.
            (checksum,) = struct.unpack_from("<I", data, offset + size - 4)
            if ~checksum & 0xFFFFFFFF != len(paths):
                raise DamagedLog(path, offset - 4)
            paths.append(data[offset : offset + size - 4].rstrip(b"\0").decode("utf-8", "replace"))
        offset += size

    for output, (start, end) in latest.items():
        ids = array.array("i")
        ids.frombytes(data[start:end])
        if sys.byteorder == "big":
            ids.byteswap()
        yield paths[output], [paths[index] for index in ids]


def has_test_component(path: str, test_directories: Iterable[str]) -> bool:
    return not set(test_directories).isdisjoint(path.split("/"))


def quoted_paths(text: str, source: Path) -> Iterator[str]:
    """Yield the paths below source that a generated file names."""
    root = re.escape(str(source))
    # Ninja escapes a space as "$ "; the other characters end a path.
    for match in re.finditer(root + r"/((?:\$ |[^\s\"';|:$\\])+)", text):
        yield match.group(1).replace("$ ", " ")


def manifest_outputs(text: str) -> Set[str]:
    """Return the outputs of the build statements of a ninja manifest."""
    outputs: Set[str] = set()
    for match in re.finditer(r"^build ((?:\$.|[^:$\n])*):", text, re.MULTILINE):
        for token in re.findall(r"(?:\$.|[^ $])+", match.group(1)):
            if token != "|":
                outputs.add(re.sub(r"\$(.)", r"\1", token))
    return outputs


def files_read(tree: BuildTree, test_directories: List[str]) -> Set[str]:
    """Return the repository files the tree reads, relative to the source."""
    prefix = f"{tree.source}/"
    result: Set[str] = set()

    deps = tree.build / ".ninja_deps"
    if deps.is_file():
        # The log keeps the records of outputs that a target no longer has,
        # for example after a test moved to another directory, until ninja
        # compacts it.
        live = manifest_outputs(
            (tree.build / "build.ninja").read_text(encoding="utf-8", errors="replace")
        )
        product: Set[str] = set()
        for output, inputs in read_ninja_deps(deps):
            if output in live and not has_test_component(output, test_directories):
                product.update(inputs)
        for name in product:
            absolute = os.path.normpath(os.path.join(tree.build, name))
            if absolute.startswith(prefix):
                result.add(absolute[len(prefix) :])

    generated = [tree.build / "build.ninja", *tree.build.rglob("cmake_install.cmake")]
    for path in generated:
        text = path.read_text(encoding="utf-8", errors="replace")
        for relative in quoted_paths(text, tree.source):
            relative = os.path.normpath(relative)
            if not has_test_component(relative, test_directories):
                result.add(relative)

    return {relative for relative in result if not relative.startswith("..")}


def matches(path: str, entries: Iterable[str]) -> bool:
    return any(path == entry or path.startswith(f"{entry}/") for entry in entries)


def tracked_files(repository: Path) -> Set[str]:
    output = subprocess.run(
        ["git", "-C", str(repository), "ls-files", "-z"],
        check=True,
        capture_output=True,
    ).stdout
    return {os.fsdecode(name) for name in output.split(b"\0") if name}


def check(
    tree: BuildTree,
    repository: Path,
    entries: List[str],
    test_directories: List[str],
    tracked: Set[str],
) -> List[Finding]:
    expected = [entry for platforms, entry, _reason in EXPECTED if tree.platform in platforms]
    folded = {name.casefold(): name for name in tracked}
    findings = []
    try:
        read = files_read(tree, test_directories)
    except DamagedLog as damage:
        problem = (
            "two builds wrote this log at the same time, and ninja rebuilds the files"
            " behind the damage on every run; with no build running, run"
            f" truncate -s {damage.offset} {damage.path} and build again"
        )
        return [Finding(tree.platform, ".ninja_deps", problem)]
    for path in sorted(read):
        # The records of an older build name files that no longer exist.
        if not (repository / path).is_file() or matches(path, expected):
            continue
        # CMake finds FindHarfBuzz.cmake as Findharfbuzz.cmake on a volume that
        # ignores case, and records the name it asked for.
        known = folded.get(path.casefold())
        if known and (repository / known).samefile(repository / path):
            path = known
        if has_test_component(path, test_directories):
            problem = "a product file reads it from a test directory, which the Nix source leaves out"
        elif not matches(path, entries):
            problem = "outside the entries of nix/build-source.json"
        elif path not in tracked:
            problem = "unknown to git, so Nix does not see it; run git add"
        else:
            continue
        findings.append(Finding(tree.platform, path, problem))
    return findings


def newest(candidates: Iterable[Path]) -> List[Path]:
    """Return the most recently configured tree, if there is one."""
    trees = [path for path in candidates if (path / "build.ninja").is_file()]
    return sorted(trees, key=lambda path: (path / "build.ninja").stat().st_mtime)[-1:]


def find_trees(repository: Path) -> List[BuildTree]:
    """Find the newest incremental tree of each platform."""
    build = repository / "build"
    trees: List[BuildTree] = []

    def add(platform: str, candidates: Iterable[Path]) -> None:
        for path in newest(candidates):
            trees.append(BuildTree(platform, source_of(path), path.resolve()))

    add("linux", [build / "tdd-linux"])
    add("macos", [build / "tdd-macos"])
    add("android", (build / "android").glob("*/*"))
    add("windows", (build / "windows" / "x86_64").glob("*/ninja"))
    add("ios", (repository / "build-ios" / "krita" / "device-incremental").glob("*"))
    return trees


def source_of(build: Path) -> Path:
    """Return the source directory CMake recorded for a build tree."""
    with (build / "CMakeCache.txt").open(encoding="utf-8", errors="replace") as cache:
        for line in cache:
            if line.startswith("CMAKE_HOME_DIRECTORY:INTERNAL="):
                return Path(line.split("=", 1)[1].strip())
    raise ValueError(f"{build} records no source directory")


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args(argv)
    root = args.root.resolve()

    entries, test_directories, platform_entries = load_filter(root / "nix" / "build-source.json")
    trees = find_trees(root)
    tracked = tracked_files(root) if trees else set()
    findings: List[Finding] = [
        Finding("/".join(platforms), entry, "listed in EXPECTED but not in the repository")
        for platforms, entry, _reason in EXPECTED
        if not (root / entry).exists()
    ]
    for tree in trees:
        findings += check(
            tree, root, entries + platform_entries[tree.platform], test_directories, tracked
        )

    for finding in findings:
        print(f"{finding.platform}: {finding.path}: {finding.problem}", file=sys.stderr)
    if findings:
        print(f"check-build-inputs: {len(findings)} violation(s)", file=sys.stderr)
        return 1
    checked = [tree.platform for tree in trees]
    unchecked = [platform for platform in platform_entries if platform not in checked]
    print(
        f"check-build-inputs: OK (checked: {', '.join(checked) or 'none'};"
        f" no build tree: {', '.join(unchecked) or 'none'})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
