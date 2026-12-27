#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Audit the directory of the portable Windows package."""

from __future__ import annotations

import argparse
from collections import defaultdict
from pathlib import Path
import re
import subprocess
import sys


PE_SUFFIXES = frozenset({".com", ".dll", ".exe", ".pyd"})
SYSTEM_DLLS = frozenset(
    {
        "advapi32.dll",
        "authz.dll",
        "avrt.dll",
        "avicap32.dll",
        "bcrypt.dll",
        "bcryptprimitives.dll",
        "cabinet.dll",
        "cfgmgr32.dll",
        "clbcatq.dll",
        "comctl32.dll",
        "comdlg32.dll",
        "credui.dll",
        "crypt32.dll",
        "cryptbase.dll",
        "cryptui.dll",
        "d2d1.dll",
        "d3d11.dll",
        "d3d12.dll",
        "d3d9.dll",
        "dcomp.dll",
        "dbghelp.dll",
        "dhcpcsvc.dll",
        "dnsapi.dll",
        "dwmapi.dll",
        "dwrite.dll",
        "dxgi.dll",
        "dxguid.dll",
        "dxva2.dll",
        "gdi32.dll",
        "gdiplus.dll",
        "hid.dll",
        "imagehlp.dll",
        "imm32.dll",
        "iphlpapi.dll",
        "kernel32.dll",
        "ksuser.dll",
        "mf.dll",
        "mfplat.dll",
        "mfreadwrite.dll",
        "mfuuid.dll",
        "mmdevapi.dll",
        "mpr.dll",
        "mscms.dll",
        "msimg32.dll",
        "msi.dll",
        "msvcrt.dll",
        "mswsock.dll",
        "ncrypt.dll",
        "netapi32.dll",
        "normaliz.dll",
        "ntasn1.dll",
        "ntdll.dll",
        "odbc32.dll",
        "ole32.dll",
        "oleacc.dll",
        "oleaut32.dll",
        "opengl32.dll",
        "powrprof.dll",
        "propsys.dll",
        "psapi.dll",
        "rpcrt4.dll",
        "secur32.dll",
        "sensapi.dll",
        "setupapi.dll",
        "shcore.dll",
        "shell32.dll",
        "shlwapi.dll",
        "strmiids.dll",
        "user32.dll",
        "userenv.dll",
        "usp10.dll",
        "uxtheme.dll",
        "version.dll",
        "wevtapi.dll",
        "windowscodecs.dll",
        "winhttp.dll",
        "wininet.dll",
        "winmm.dll",
        "winspool.drv",
        "wintrust.dll",
        "wlanapi.dll",
        "wldap32.dll",
        "ws2_32.dll",
        "wsock32.dll",
        "wtsapi32.dll",
        "xinput1_4.dll",
    }
)
SYSTEM_DLL_PATTERNS = (
    re.compile(r"^api-ms-win-.*[.]dll$"),
    re.compile(r"^ext-ms-.*[.]dll$"),
)
IMPORT_PATTERN = re.compile(r"^\s*DLL Name:\s*(\S+)\s*$", re.MULTILINE)
# x264 and Xvid enter the package with an FFmpeg that is not limited to
# nix/ffmpeg/codec-allowlist.json, such as one that another library links.
UNALLOWED_CODEC_LIBRARY_PATTERN = re.compile(
    r"^(?:lib)?(?:x264|xvidcore)(?:-[0-9]+)?[.]dll$", re.IGNORECASE
)
# The application loads these files by name at run time. No build or link
# step fails without them: the packaging copies the Qt plugins, the Python
# packages, the MLT modules and the Fontconfig files that it finds in the
# runtime closure, and no PE import names a plugin.
REQUIRED_FILES = (
    "bin/LibrePaint.exe",
    "bin/plugins/platforms/qwindows.dll",
    "bin/libmltcore.dll",
    "bin/libmltavformat.dll",
    "bin/libmltsdl2.dll",
    "etc/fonts/fonts.conf",
    "lib/krita-python-libs/krita/__init__.py",
    "lib/site-packages/PyQt6/QtCore.pyd",
    "lib/site-packages/PyQt6/QtGui.pyd",
    "lib/site-packages/PyQt6/QtWidgets.pyd",
    "lib/site-packages/PyQt6/sip.cpython-*.dll",
    "share/gmic/gmic_cluts.gmz",
    "lib/kritaplugins/krita_gmic_qt.dll",
)


class AuditError(RuntimeError):
    pass


def _is_system_dll(name: str) -> bool:
    return name in SYSTEM_DLLS or any(
        pattern.fullmatch(name) for pattern in SYSTEM_DLL_PATTERNS
    )


def inspect_package(root: Path, objdump: str) -> int:
    root = root.resolve()
    files = sorted(path for path in root.rglob("*") if path.is_file())
    diagnostics: list[str] = []

    codec_libraries = [
        path.relative_to(root).as_posix()
        for path in files
        if UNALLOWED_CODEC_LIBRARY_PATTERN.fullmatch(path.name)
    ]
    if codec_libraries:
        diagnostics.append(
            "codec libraries outside the FFmpeg codec allowlist: "
            + ", ".join(codec_libraries)
        )

    missing_files = [
        pattern
        for pattern in REQUIRED_FILES
        if not any(path.is_file() for path in root.glob(pattern))
    ]
    if missing_files:
        diagnostics.append("missing runtime files: " + ", ".join(missing_files))

    # A PE import names a DLL without a path, so the Nix closure does not
    # carry it. Packaging places shared DLL dependencies beside LibrePaint.exe
    # and its helper executables. Plugin/module discovery paths do not add
    # directories to the process DLL search path.
    pe_files = [path for path in files if path.suffix.casefold() in PE_SUFFIXES]
    provided_names = frozenset(
        path.name.casefold()
        for path in pe_files
        if path.relative_to(root).parent.as_posix().casefold() == "bin"
    )
    missing_consumers: dict[str, list[str]] = defaultdict(list)
    for path in pe_files:
        output = subprocess.run(
            [objdump, "-p", str(path)], capture_output=True, text=True, check=True
        ).stdout
        for imported_name in IMPORT_PATTERN.findall(output):
            name = imported_name.casefold()
            if name not in provided_names and not _is_system_dll(name):
                missing_consumers[name].append(path.relative_to(root).as_posix())
    if missing_consumers:
        diagnostics.append("missing Windows runtime DLLs:")
        diagnostics.extend(
            f"  {name}: {', '.join(consumers)}"
            for name, consumers in sorted(missing_consumers.items())
        )

    if diagnostics:
        raise AuditError("\n".join(diagnostics))
    return len(pe_files)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Verify the runtime DLL closure of a Windows package"
    )
    parser.add_argument("package", type=Path)
    parser.add_argument("--objdump", default="objdump")
    options = parser.parse_args()

    try:
        count = inspect_package(options.package, options.objdump)
    except AuditError as error:
        print(f"audit-windows-package: {error}", file=sys.stderr)
        return 1
    except subprocess.CalledProcessError as error:
        print(f"audit-windows-package: {error}\n{error.stderr}", file=sys.stderr)
        return 1

    print(f"Windows package verified: {count} PE files")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
