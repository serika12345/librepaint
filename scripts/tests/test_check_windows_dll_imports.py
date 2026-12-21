#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock


SCRIPT = (
    Path(__file__).resolve().parents[1]
    / "platform/check-windows-dll-imports.py"
)
SPEC = importlib.util.spec_from_file_location(
    "check_windows_dll_imports", SCRIPT
)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"cannot import {SCRIPT}")
check = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = check
SPEC.loader.exec_module(check)


def pe_report(imports: dict[str, tuple[str, ...]], exports: tuple[str, ...]) -> str:
    lines = [
        "sample.dll:     file format pei-x86-64",
        "",
        "The Import Tables (interpreted .idata section contents)",
    ]
    for index, (dll_name, symbols) in enumerate(imports.items()):
        lines.append("")
        lines.append(f"\tDLL Name: {dll_name}")
        lines.append("\tvma:     Ordinal  Hint  Member-Name  Bound-To")
        for symbol_index, symbol in enumerate(symbols):
            lines.append(
                f"\t{index:08x}  <none>  {symbol_index:04x}  {symbol}"
            )
    lines.append("")
    lines.append("[Ordinal/Name Pointer] Table -- Ordinal Base 1")
    lines.append("\t          Ordinal   Hint Name")
    for index, symbol in enumerate(exports):
        lines.append(f"\t[   {index}] +base[   {index + 1}]  {index:04x} {symbol}")
    return "\n".join(lines) + "\n"


class CheckWindowsDllImportsTest(unittest.TestCase):
    def check_reports(
        self, reports: dict[str, str]
    ) -> check.Report:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in reports:
                (root / name).write_bytes(b"PE fixture")

            def fake_objdump(path: Path, _objdump: str) -> str:
                return reports[path.name]

            with mock.patch.object(check, "read_objdump", side_effect=fake_objdump):
                return check.check_directory(root, "objdump")

    def test_reports_symbol_missing_from_dependency(self) -> None:
        report = self.check_reports(
            {
                "LibrePaint.exe": pe_report(
                    {"libkritaglobal.dll": ("missingSymbol",)}, ()
                ),
                "libkritaglobal.dll": pe_report(
                    {"KERNEL32.dll": ("ExitProcess",)}, ("presentSymbol",)
                ),
            }
        )
        self.assertEqual(report.checked, 2)
        self.assertEqual(
            report.missing,
            (
                check.MissingSymbol(
                    "LibrePaint.exe", "libkritaglobal.dll", "missingSymbol"
                ),
            ),
        )

    def test_reports_nothing_when_imports_resolve(self) -> None:
        report = self.check_reports(
            {
                "kritadefaultpaintops.dll": pe_report(
                    {"libkritaglobal.dll": ("presentSymbol",)}, ()
                ),
                "libkritaglobal.dll": pe_report(
                    {"KERNEL32.dll": ("ExitProcess",)}, ("presentSymbol",)
                ),
            }
        )
        self.assertEqual(report.checked, 2)
        self.assertEqual(report.missing, ())


if __name__ == "__main__":
    unittest.main()
