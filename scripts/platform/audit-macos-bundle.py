#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Audit a deployed macOS application bundle."""

from __future__ import annotations

import argparse
from collections import defaultdict
from dataclasses import dataclass
import hashlib
from pathlib import Path
import re
import subprocess
import sys


MACH_O_MAGICS = frozenset(
    {
        b"\xca\xfe\xba\xbe",
        b"\xbe\xba\xfe\xca",
        b"\xca\xfe\xba\xbf",
        b"\xbf\xba\xfe\xca",
        b"\xce\xfa\xed\xfe",
        b"\xcf\xfa\xed\xfe",
        b"\xfe\xed\xfa\xce",
        b"\xfe\xed\xfa\xcf",
    }
)
SYSTEM_PREFIXES = (
    "/System/Library/Frameworks/",
    "/System/Library/PrivateFrameworks/",
    "/usr/lib/",
)
# x264 and Xvid enter the bundle with an FFmpeg that is not limited to
# nix/ffmpeg/codec-allowlist.json, such as one that another library links.
UNALLOWED_CODEC_LIBRARY_PATTERN = re.compile(r"^lib(?:x264|xvidcore)[.-]")
ICONV_API_SYMBOLS = frozenset(
    {
        "_iconv",
        "_iconv_close",
        "_iconv_open",
        "_libiconv",
        "_libiconv_close",
        "_libiconv_open",
    }
)
PLUGINS = "Contents/PlugIns"
RESOURCES = "Contents/Resources"
PYTHON = "Contents/Frameworks/Python.framework/Versions/Current/lib/python*.*"
# The application loads these files by name at run time. No build or link
# step fails without them: CMake skips a plugin whose optional dependency it
# does not find, and the deployment copies what the runtime closure holds.
REQUIRED_FILES = (
    *(
        f"{PLUGINS}/kritaplugins/{name}.so"
        for name in (
            "krita_gmic_qt",
            "kritaqmic",
            "kritaexrimport",
            "kritaheifimport",
            "kritajpegimport",
            "kritajxlimport",
            "kritatiffimport",
            "kritawebpimport",
        )
    ),
    f"{PLUGINS}/mlt/libmltavformat.so",
    f"{PLUGINS}/mlt/libmltsdl2.so",
    f"{PLUGINS}/platforms/libqcocoa.dylib",
    f"{PLUGINS}/LibrePaintThumbnail.appex/Contents/MacOS/LibrePaintThumbnail",
    f"{PLUGINS}/LibrePaintPreview.appex/Contents/MacOS/LibrePaintPreview",
    "Contents/Library/Spotlight/LibrePaintSpotlight.mdimporter/Contents/MacOS/LibrePaintSpotlight",
    f"{RESOURCES}/mlt/profiles/atsc_1080p_25",
    f"{RESOURCES}/share/gmic/gmic_cluts.gmz",
    f"{RESOURCES}/share/locale/**/*.mo",
    f"{RESOURCES}/share/icons/**/*",
    *(
        f"{RESOURCES}/qml/{module}/qmldir"
        for module in (
            "QtQml",
            "QtQuick",
            "QtQuick/Controls",
            "QtQuick/Layouts",
            "Qt5Compat/GraphicalEffects",
            "org/krita/components",
        )
    ),
    f"{PYTHON}/encodings/__init__.py",
    *(
        f"{PYTHON}/site-packages/PyQt6/{module}*.so"
        for module in ("QtCore", "QtGui", "QtNetwork", "QtQml", "QtWidgets", "QtXml", "sip")
    ),
)
# The deployment replaces the store paths in these files; a remaining one
# names a file that is absent on the user's Mac.
RELOCATED_FILES = (
    "Contents/MacOS/LibrePaint",
    "Contents/MacOS/kritarunner",
    f"{PYTHON}/subprocess.py",
    f"{PYTHON}/mimetypes.py",
)


class AuditError(RuntimeError):
    pass


@dataclass(frozen=True)
class MachORecord:
    path: Path
    install_name: str | None
    dependencies: tuple[str, ...]
    rpaths: tuple[str, ...]


def _is_mach_o(path: Path) -> bool:
    try:
        with path.open("rb") as stream:
            return stream.read(4) in MACH_O_MAGICS
    except OSError:
        return False


def _run_tool(*command: str | Path) -> str:
    return subprocess.run(command, capture_output=True, text=True, check=True).stdout


def _parse_dependencies(output: str) -> tuple[str, ...]:
    dependencies = []
    for line in output.splitlines()[1:]:
        if not line[:1].isspace():
            continue
        dependency = line.strip().split(" (", 1)[0]
        if dependency:
            dependencies.append(dependency)
    return tuple(dependencies)


def _parse_rpaths(output: str) -> tuple[str, ...]:
    rpaths = []
    expecting_path = False
    for line in output.splitlines():
        stripped = line.strip()
        if stripped == "cmd LC_RPATH":
            expecting_path = True
            continue
        if expecting_path and stripped.startswith("path "):
            rpaths.append(stripped.removeprefix("path ").rsplit(" (offset ", 1)[0])
            expecting_path = False
    return tuple(rpaths)


def _iconv_symbols(path: Path, flag: str) -> frozenset[str]:
    return frozenset(
        fields[-1]
        for line in _run_tool("nm", flag, path).splitlines()
        if (fields := line.split()) and fields[-1] in ICONV_API_SYMBOLS
    )


def _inspect_mach_o(root: Path, path: Path) -> MachORecord:
    identifiers = [
        line.strip() for line in _run_tool("otool", "-D", path).splitlines()[1:] if line.strip()
    ]
    install_name = identifiers[0] if identifiers else None
    return MachORecord(
        path=path.relative_to(root),
        install_name=install_name,
        dependencies=tuple(
            dependency
            for dependency in _parse_dependencies(_run_tool("otool", "-L", path))
            if dependency != install_name
        ),
        rpaths=_parse_rpaths(_run_tool("otool", "-l", path)),
    )


def _inside(root: Path, path: Path) -> bool:
    try:
        path.resolve(strict=False).relative_to(root)
    except ValueError:
        return False
    return True


def _expand_token_path(root: Path, record: MachORecord, value: str) -> Path | None:
    token_bases = (
        ("@loader_path", (root / record.path).parent),
        ("@executable_path", root / "Contents/MacOS"),
    )
    for token, base in token_bases:
        if value == token:
            return base
        prefix = f"{token}/"
        if value.startswith(prefix):
            return base / value[len(prefix) :]
    return None


def _resolve_dependency(
    root: Path,
    record: MachORecord,
    dependency: str,
    records_by_real_path: dict[Path, MachORecord],
) -> MachORecord | None:
    """Return the bundled Mach-O that dyld loads; None is a system library."""
    if dependency.startswith(SYSTEM_PREFIXES):
        return None
    if dependency.startswith("/"):
        raise AuditError(
            f"non-system absolute dependency {dependency}: {record.path.as_posix()}"
        )
    if dependency.startswith("@rpath/"):
        suffix = dependency.removeprefix("@rpath/")
        candidates = [
            expanded / suffix
            for rpath in record.rpaths
            if (expanded := _expand_token_path(root, record, rpath)) is not None
        ]
    else:
        expanded = _expand_token_path(root, record, dependency)
        candidates = [] if expanded is None else [expanded]
    for candidate in candidates:
        if _inside(root, candidate) and candidate.is_file():
            resolved = records_by_real_path.get(candidate.resolve())
            if resolved is not None:
                return resolved
    raise AuditError(
        f"unresolved Mach-O dependency {dependency}: {record.path.as_posix()}"
    )


def _invalid_symlinks(root: Path) -> list[str]:
    diagnostics = []
    for path in sorted(root.rglob("*")):
        if not path.is_symlink():
            continue
        relative = path.relative_to(root).as_posix()
        try:
            target = path.resolve(strict=True)
        except (FileNotFoundError, RuntimeError):
            diagnostics.append(f"{relative}: missing or cyclic target")
            continue
        if not _inside(root, target):
            diagnostics.append(f"{relative}: target escapes bundle")
    return diagnostics


def _verify_signature(root: Path) -> None:
    """Require a valid signature, with the sandbox entitlement on extensions.

    The system refuses to load an extension whose signature lacks it.
    """
    result = subprocess.run(
        ["codesign", "--verify", "--deep", "--strict", "--verbose=2", str(root)],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        diagnostic = result.stderr.strip() or result.stdout.strip()
        raise AuditError(f"invalid macOS code signature: {diagnostic}")
    unsandboxed = []
    for extension in sorted((root / "Contents/PlugIns").glob("*.appex")):
        result = subprocess.run(
            ["codesign", "-d", "--entitlements", "-", "--xml", str(extension)],
            capture_output=True,
            text=True,
            check=False,
        )
        if (
            result.returncode != 0
            or "com.apple.security.app-sandbox" not in result.stdout
        ):
            unsandboxed.append(extension.name)
    if unsandboxed:
        raise AuditError(
            "application extensions signed without the sandbox entitlement: "
            + ", ".join(unsandboxed)
        )


def inspect_bundle(root: Path, *, verify_signature: bool = True) -> int:
    root = root.resolve()
    regular_files = sorted(
        path for path in root.rglob("*") if path.is_file() and not path.is_symlink()
    )
    records = tuple(
        _inspect_mach_o(root, path) for path in regular_files if _is_mach_o(path)
    )
    diagnostics = []

    # A search path on the build host, such as the Nix store, is absent on
    # the user's Mac.
    host_rpaths = [
        f"  {record.path.as_posix()}: {rpath}"
        for record in records
        for rpath in record.rpaths
        if rpath.startswith("/") and not rpath.startswith(SYSTEM_PREFIXES)
    ]
    if host_rpaths:
        diagnostics.append("RPATH entries of the build host:")
        diagnostics.extend(host_rpaths)

    # Two builds of one library under the same install name: dyld loads one
    # of them for every consumer.
    install_name_records: dict[str, list[MachORecord]] = defaultdict(list)
    for record in records:
        if record.install_name is not None:
            install_name_records[record.install_name].append(record)
    for install_name, grouped_records in sorted(install_name_records.items()):
        if len(grouped_records) < 2:
            continue
        hashes = {
            hashlib.sha256((root / record.path).read_bytes()).hexdigest()
            for record in grouped_records
        }
        if len(hashes) > 1:
            paths = ", ".join(sorted(record.path.as_posix() for record in grouped_records))
            diagnostics.append(f"conflicting Mach-O install name {install_name}: {paths}")

    # Every Mach-O dependency resolves to a bundled Mach-O or a system
    # library; the bundle runs on a Mac without the Nix store.
    records_by_real_path = {
        (root / record.path).resolve(): record for record in records
    }
    undefined_iconv: dict[Path, frozenset[str]] = {}
    exported_iconv: dict[Path, frozenset[str]] = {}
    for record in records:
        for dependency in record.dependencies:
            try:
                resolved = _resolve_dependency(
                    root, record, dependency, records_by_real_path
                )
            except AuditError as error:
                diagnostics.append(str(error))
                continue
            # The deployment points users of Nix's Apple iconv shim at the
            # system library; GNU libiconv exports other symbol names.
            if Path(dependency).name != "libiconv.2.dylib":
                continue
            if record.path not in undefined_iconv:
                undefined_iconv[record.path] = _iconv_symbols(root / record.path, "-u")
            if resolved is None:
                provided = frozenset(
                    symbol for symbol in ICONV_API_SYMBOLS if symbol.startswith("_iconv")
                )
                provider_path = dependency
            else:
                if resolved.path not in exported_iconv:
                    exported_iconv[resolved.path] = _iconv_symbols(
                        root / resolved.path, "-gU"
                    )
                provided = exported_iconv[resolved.path]
                provider_path = resolved.path.as_posix()
            missing = sorted(undefined_iconv[record.path] - provided)
            if missing:
                diagnostics.append(
                    "iconv ABI mismatch: "
                    f"{', '.join(missing)} required by "
                    f"{record.path.as_posix()} but not provided by "
                    f"{provider_path}"
                )

    codec_libraries = sorted(
        path.relative_to(root).as_posix()
        for path in regular_files
        if UNALLOWED_CODEC_LIBRARY_PATTERN.match(path.name)
    )
    if codec_libraries:
        diagnostics.append(
            "codec libraries outside the FFmpeg codec allowlist: "
            + ", ".join(codec_libraries)
        )

    # A link into the Nix store or to a removed file is dangling on the
    # user's Mac.
    invalid_links = _invalid_symlinks(root)
    if invalid_links:
        diagnostics.append("invalid bundle symlinks: " + "; ".join(invalid_links))

    missing_files = [
        pattern for pattern in REQUIRED_FILES if not any(root.glob(pattern))
    ]
    if missing_files:
        diagnostics.append("missing runtime files: " + ", ".join(missing_files))

    store_references = sorted(
        path.relative_to(root).as_posix()
        for pattern in RELOCATED_FILES
        for path in root.glob(pattern)
        if path.is_file() and b"/nix/store/" in path.read_bytes()
    )
    if store_references:
        diagnostics.append("Nix store paths remain in: " + ", ".join(store_references))

    if diagnostics:
        raise AuditError("\n".join(diagnostics))
    if verify_signature:
        _verify_signature(root)
    return len(records)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Verify the runtime closure and payload of a macOS app bundle"
    )
    parser.add_argument("bundle", type=Path)
    parser.add_argument("--skip-signature", action="store_true")
    options = parser.parse_args()

    try:
        count = inspect_bundle(
            options.bundle, verify_signature=not options.skip_signature
        )
    except AuditError as error:
        print(f"audit-macos-bundle: {error}", file=sys.stderr)
        return 1
    except subprocess.CalledProcessError as error:
        print(f"audit-macos-bundle: {error}\n{error.stderr}", file=sys.stderr)
        return 1

    print(f"macOS bundle verified: {count} Mach-O files")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
