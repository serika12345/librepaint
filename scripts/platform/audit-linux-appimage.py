#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Audit the root directory of a Linux AppImage."""

from __future__ import annotations

import argparse
from collections import defaultdict
import os
from pathlib import Path
import re
import subprocess
import sys


NIX_HASH_CHARS = rb"[0-9abcdfghijklmnpqrsvwxyz]"
STORE_REFERENCE_PATTERN = re.compile(rb"/nix/store/(" + NIX_HASH_CHARS + rb"{32})-")
# Qt keeps some QLibraryInfo paths, such as the translation directory, as
# UTF-16LE, so the same store reference also occurs with a zero byte after
# every character.
STORE_REFERENCE_UTF16LE_PATTERN = re.compile(
    rb"/\x00n\x00i\x00x\x00/\x00s\x00t\x00o\x00r\x00e\x00/\x00"
    rb"((?:" + NIX_HASH_CHARS + rb"\x00){32})"
    rb"-\x00"
)
NEEDED_PATTERN = re.compile(r"Shared library: \[([^]]+)\]")
RPATH_PATTERN = re.compile(r"Library (?:rpath|runpath): \[([^]]*)\]")
INTERPRETER_PATTERN = re.compile(r"Requesting program interpreter: ([^]]+)\]")
# x264 and Xvid enter the closure with an FFmpeg that is not limited to
# nix/ffmpeg/codec-allowlist.json, such as one that another library links.
FORBIDDEN_STORE_ITEMS = ("-x264-", "-xvidcore-")
APPLICATION = "nix/store/*-librepaint-linux-unwrapped-*"
# The application loads these files by name at run time. No build or link
# step fails without them: CMake skips a plugin whose optional dependency it
# does not find, and the other files reach the image through the closure.
REQUIRED_FILES = (
    *(
        f"{APPLICATION}/lib/kritaplugins/{name}.so"
        for name in (
            "kritapykrita",
            "kritajpegimport",
            "kritajpegexport",
            "kritaexrimport",
            "kritaexrexport",
            "kritatiffimport",
            "kritatiffexport",
            "kritawebpimport",
            "kritawebpexport",
            "kritaheifimport",
            "kritaheifexport",
            "kritajxlimport",
            "kritajxlexport",
        )
    ),
    f"{APPLICATION}/lib/krita-python-libs/krita/__init__.py",
    f"{APPLICATION}/share/locale/*/LC_MESSAGES/krita.mo",
    "nix/store/*/lib/kritaplugins/krita_gmic_qt.so",
    "nix/store/*/share/gmic/gmic_cluts.gmz",
    "nix/store/*/bin/ffmpeg",
    "nix/store/*/bin/ffprobe",
    "nix/store/*/lib/mlt-*/libmltavformat.so",
    "nix/store/*/lib/qt-6/plugins/platforms/libqxcb.so",
    "nix/store/*/lib/qt-6/plugins/platforms/libqwayland.so",
    "nix/store/*/share/icons/breeze/index.theme",
    "nix/store/*/etc/fonts/fonts.conf",
    "nix/store/*/bin/appimageupdatetool",
)


class AuditError(RuntimeError):
    pass


def _relative(root: Path, path: Path) -> str:
    return path.relative_to(root).as_posix()


def _store_target(root: Path, target: str) -> Path:
    return root / target.removeprefix("/")


def _packaged_search_directory(root: Path, origin: Path, value: str) -> Path | None:
    expanded = value.replace("${ORIGIN}", str(origin)).replace("$ORIGIN", str(origin))
    root_text = str(root)
    if expanded == root_text or expanded.startswith(root_text + os.sep):
        candidate = Path(expanded)
    elif expanded.startswith("/"):
        candidate = _store_target(root, expanded)
    else:
        return None
    candidate = Path(os.path.normpath(candidate))
    return candidate if candidate == root or root in candidate.parents else None


def _packaged_interpreter(root: Path, value: str) -> Path | None:
    if not value.startswith("/"):
        return None
    try:
        candidate = _store_target(root, value).resolve()
    except (OSError, RuntimeError):
        return None
    return candidate if root in candidate.parents and candidate.is_file() else None


def _is_linked_elf(path: Path) -> bool:
    """Tell whether the file is a 64-bit little-endian executable or library."""
    with path.open("rb") as stream:
        header = stream.read(18)
    return (
        len(header) == 18
        and header.startswith(b"\x7fELF\x02\x01")
        and int.from_bytes(header[16:18], "little") in (2, 3)
    )


def _symlink_resolves_in_package(root: Path, path: Path) -> bool:
    current = path
    seen: set[Path] = set()
    while current.is_symlink():
        if current in seen:
            return False
        seen.add(current)
        target = os.readlink(current)
        if target.startswith("/etc/") or target == "/etc/environment":
            return True
        current = (
            _store_target(root, target)
            if target.startswith("/")
            else Path(os.path.normpath(current.parent / target))
        )
        if current == root / "etc" or root / "etc" in current.parents:
            return True
        if current != root and root not in current.parents:
            return False
    return current.exists()


def _referenced_store_hashes(path: Path) -> set[bytes]:
    references: set[bytes] = set()
    overlap = b""
    with path.open("rb") as stream:
        while chunk := stream.read(1024 * 1024):
            data = overlap + chunk
            references.update(STORE_REFERENCE_PATTERN.findall(data))
            references.update(
                match.replace(b"\x00", b"")
                for match in STORE_REFERENCE_UTF16LE_PATTERN.findall(data)
            )
            overlap = data[-100:]
    return references


def inspect_root(root: Path, readelf: str) -> None:
    root = root.resolve()
    store = root / "nix/store"
    store_items = sorted(store.iterdir())
    store_hashes = frozenset(path.name[:32].encode() for path in store_items)
    entries = sorted(root.rglob("*"))
    files = [path for path in entries if not path.is_symlink() and path.is_file()]
    diagnostics: list[str] = []

    forbidden_store_items = [
        item.name
        for item in store_items
        if any(marker in item.name for marker in FORBIDDEN_STORE_ITEMS)
    ]
    if forbidden_store_items:
        diagnostics.append(
            "codec libraries outside the FFmpeg codec allowlist: "
            + ", ".join(forbidden_store_items)
        )

    missing_files = [
        pattern for pattern in REQUIRED_FILES if not any(root.glob(pattern))
    ]
    if missing_files:
        diagnostics.append("missing runtime files: " + ", ".join(missing_files))

    # The exclusions of nix/linux/appimage.nix can remove the target of a
    # link, such as the file behind a library's soname.
    broken_links = [
        f"{_relative(root, path)} -> {os.readlink(path)}"
        for path in entries
        if path.is_symlink() and not _symlink_resolves_in_package(root, path)
    ]
    if broken_links:
        diagnostics.append("broken symlinks: " + ", ".join(broken_links[:20]))

    # A store path that a packaged file names but the exclusions removed is
    # absent when the image runs.
    broken_references: dict[bytes, Path] = {}
    for path in files:
        for reference in _referenced_store_hashes(path) - store_hashes:
            broken_references.setdefault(reference, path)
    if broken_references:
        diagnostics.append(
            "missing Nix store references: "
            + ", ".join(
                f"{reference.decode()}: {_relative(root, path)}"
                for reference, path in sorted(broken_references.items())[:20]
            )
        )

    # Every executable and library finds its interpreter and its NEEDED
    # libraries inside the image.
    elf_records = []
    for path in files:
        if not _is_linked_elf(path):
            continue
        output = subprocess.run(
            [readelf, "--program-headers", "--dynamic", str(path)],
            capture_output=True,
            text=True,
            check=True,
        ).stdout
        # glibc ignores an empty tag; empty colon-separated entries search the cwd.
        rpaths = [
            entry
            for match in RPATH_PATTERN.findall(output)
            if match
            for entry in match.split(":")
        ]
        interpreter = INTERPRETER_PATTERN.search(output)
        elf_records.append(
            (
                path,
                NEEDED_PATTERN.findall(output),
                rpaths,
                interpreter.group(1) if interpreter else None,
            )
        )
    # Nix glibc searches its own lib directory by default. Only interpreters
    # actually selected by packaged executables establish this runtime path.
    glibc_default_directories = frozenset(
        packaged.parent
        for _path, _needed, _rpaths, interpreter in elf_records
        if interpreter
        and (packaged := _packaged_interpreter(root, interpreter)) is not None
        and packaged.name == "ld-linux-x86-64.so.2"
        and packaged.parent.name == "lib"
        and packaged.parent.parent.parent == store
        and "-glibc-" in packaged.parent.parent.name
    )
    missing_interpreters: list[str] = []
    missing_libraries: dict[str, list[str]] = defaultdict(list)
    for path, needed_libraries, rpaths, interpreter in elf_records:
        relative = _relative(root, path)
        search_directories = [
            directory
            for rpath in rpaths
            if (directory := _packaged_search_directory(root, path.parent, rpath))
            is not None
            and directory.is_dir()
        ]
        if interpreter and _packaged_interpreter(root, interpreter) is None:
            missing_interpreters.append(f"{relative}: {interpreter}")
        for needed in needed_libraries:
            if needed.startswith("/"):
                resolved = _store_target(root, needed)
                found = resolved.exists() or resolved.is_symlink()
            elif "/" in needed:
                found = False
            else:
                found = any(
                    (directory / needed).exists() or (directory / needed).is_symlink()
                    for directory in search_directories
                ) or any(
                    (directory / needed).is_file()
                    for directory in glibc_default_directories
                )
            if not found:
                missing_libraries[needed].append(relative)
    if missing_interpreters:
        diagnostics.append("missing ELF interpreters: " + ", ".join(missing_interpreters))
    if missing_libraries:
        diagnostics.append("missing ELF dependencies:")
        diagnostics.extend(
            f"  {name}: {', '.join(consumers[:10])}"
            for name, consumers in sorted(missing_libraries.items())
        )

    if diagnostics:
        raise AuditError("\n".join(diagnostics))


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Verify the runtime closure and payload of a Linux AppImage"
    )
    parser.add_argument("root", type=Path)
    parser.add_argument("--readelf", default="readelf")
    options = parser.parse_args()
    try:
        inspect_root(options.root, options.readelf)
    except (AuditError, OSError) as error:
        print(f"audit-linux-appimage: {error}", file=sys.stderr)
        return 1
    except subprocess.CalledProcessError as error:
        print(f"audit-linux-appimage: {error}\n{error.stderr}", file=sys.stderr)
        return 1
    print(f"Linux AppImage verified: {options.root}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
