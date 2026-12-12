#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Check that a Windows build tree has no unresolved DLL imports."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import shutil
import subprocess
import sys


REPO_ROOT = Path(__file__).resolve().parents[2]
OBJDUMP_NAME = "x86_64-w64-mingw32-objdump"
MINGW_BINUTILS = "nixpkgs#pkgsCross.mingwW64.buildPackages.binutils"
DLL_NAME_PATTERN = re.compile(r"^\s*DLL Name:\s*(\S+)\s*$")
IMPORT_PATTERN = re.compile(
    r"^\t[0-9a-fA-F]{8}\s+<none>\s+[0-9a-fA-F]{4}\s+(\S+)\s*$"
)
EXPORT_HEADER = "[Ordinal/Name Pointer] Table"
EXPORT_PATTERN = re.compile(
    r"^\s*\[\s*\d+\]\s+\+base\[\s*\d+\]\s+[0-9a-fA-F]+\s+(\S+)\s*$"
)


class CheckError(RuntimeError):
    pass


@dataclass(frozen=True)
class MissingSymbol:
    consumer: str
    dll: str
    symbol: str


@dataclass(frozen=True)
class Report:
    checked: int
    missing: tuple[MissingSymbol, ...]


def parse_imports(output: str) -> dict[str, tuple[str, ...]]:
    imports: dict[str, list[str]] = {}
    current: str | None = None
    for line in output.splitlines():
        name_match = DLL_NAME_PATTERN.match(line)
        if name_match is not None:
            current = name_match.group(1).casefold()
            imports.setdefault(current, [])
            continue
        if current is None:
            continue
        import_match = IMPORT_PATTERN.match(line)
        if import_match is not None:
            imports[current].append(import_match.group(1))
            continue
        if line and not line[0].isspace():
            current = None
    return {name: tuple(symbols) for name, symbols in imports.items()}


def parse_exports(output: str) -> frozenset[str]:
    exports: set[str] = set()
    in_table = False
    for line in output.splitlines():
        if EXPORT_HEADER in line:
            in_table = True
            continue
        if not in_table:
            continue
        export_match = EXPORT_PATTERN.match(line)
        if export_match is not None:
            exports.add(export_match.group(1))
            continue
        if line and not line[0].isspace():
            in_table = False
    return frozenset(exports)


def is_target(name: str) -> bool:
    lowered = name.casefold()
    if lowered == "librepaint.exe":
        return True
    return lowered.endswith(".dll") and (
        lowered.startswith("krita") or lowered.startswith("libkrita")
    )


def read_objdump(path: Path, objdump: str) -> str:
    result = subprocess.run(
        [objdump, "-p", str(path)],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        diagnostic = result.stderr.strip() or result.stdout.strip()
        raise CheckError(f"objdump could not inspect {path.name}: {diagnostic}")
    return result.stdout


def check_directory(directory: Path, objdump: str) -> Report:
    if not directory.is_dir():
        raise CheckError(f"directory does not exist: {directory}")

    files = {
        path.name.casefold(): path
        for path in directory.iterdir()
        if path.is_file()
    }
    targets = sorted(
        (path for name, path in files.items() if is_target(name)),
        key=lambda path: path.name.casefold(),
    )
    if not targets:
        raise CheckError(
            f"directory has no krita DLLs or LibrePaint.exe: {directory}"
        )

    missing: list[MissingSymbol] = []
    exports_cache: dict[Path, frozenset[str]] = {}
    for target in targets:
        imports = parse_imports(read_objdump(target, objdump))
        for dll_name, symbols in sorted(imports.items()):
            dependency = files.get(dll_name)
            if dependency is None:
                continue
            if dependency not in exports_cache:
                exports_cache[dependency] = parse_exports(
                    read_objdump(dependency, objdump)
                )
            exported = exports_cache[dependency]
            for symbol in symbols:
                if symbol not in exported:
                    missing.append(
                        MissingSymbol(target.name, dependency.name, symbol)
                    )

    missing.sort(key=lambda item: (item.consumer, item.dll, item.symbol))
    return Report(checked=len(targets), missing=tuple(missing))


def default_bin_directory() -> Path:
    result = subprocess.run(
        [str(REPO_ROOT / "scripts/build-incremental"), "windows", "path"],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        diagnostic = result.stderr.strip() or result.stdout.strip()
        raise CheckError(f"cannot determine the Windows build tree: {diagnostic}")
    lines = [line.strip() for line in result.stdout.splitlines() if line.strip()]
    if not lines:
        raise CheckError("build-incremental windows path printed no directory")
    return Path(lines[-1]) / "bin"


def resolve_objdump(explicit: str | None) -> str:
    if explicit:
        return explicit
    found = shutil.which(OBJDUMP_NAME)
    if found:
        return found
    result = subprocess.run(
        [
            "nix",
            "shell",
            MINGW_BINUTILS,
            "-c",
            "bash",
            "-lc",
            f"command -v {OBJDUMP_NAME}",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    lines = [line.strip() for line in result.stdout.splitlines() if line.strip()]
    if result.returncode != 0 or not lines:
        diagnostic = result.stderr.strip() or "objdump is unavailable"
        raise CheckError(
            f"cannot find {OBJDUMP_NAME} from {MINGW_BINUTILS}: {diagnostic}"
        )
    return lines[-1]


def main() -> int:
    parser = argparse.ArgumentParser(
        description=(
            "Report imports that a Windows build tree's own DLLs do not export"
        )
    )
    parser.add_argument(
        "directory",
        nargs="?",
        type=Path,
        help=(
            "directory of DLLs and LibrePaint.exe "
            "(default: bin of the incremental Windows build tree)"
        ),
    )
    parser.add_argument("--objdump", default=None)
    options = parser.parse_args()

    try:
        directory = options.directory or default_bin_directory()
        objdump = resolve_objdump(options.objdump)
        report = check_directory(directory, objdump)
    except CheckError as error:
        print(f"check-windows-dll-imports: {error}", file=sys.stderr)
        return 2

    for item in report.missing:
        print(
            f"{item.consumer}: {item.symbol} is not exported by {item.dll}"
        )
    print(
        f"checked {report.checked} files, "
        f"{len(report.missing)} missing symbols"
    )
    return 1 if report.missing else 0


if __name__ == "__main__":
    raise SystemExit(main())
