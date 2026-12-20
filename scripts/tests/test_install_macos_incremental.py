#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

from __future__ import annotations

from contextlib import redirect_stderr
from importlib.machinery import SourceFileLoader
import importlib.util
import io
from pathlib import Path
import tempfile
import unittest
from unittest import mock


SCRIPT = Path(__file__).resolve().parents[2] / "scripts/platform/install-macos-incremental"
LOADER = SourceFileLoader("install_macos_incremental", str(SCRIPT))
SPEC = importlib.util.spec_from_loader(LOADER.name, LOADER)
assert SPEC is not None
install = importlib.util.module_from_spec(SPEC)
LOADER.exec_module(install)


class InstallMacOSIncrementalTest(unittest.TestCase):
    def test_the_previous_output_is_replaced(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory) / "LibrePaint"
            (prefix / "bin/LibrePaint.app").mkdir(parents=True)
            (prefix / "share").mkdir()

            install.remove_previous(prefix)

            self.assertFalse(prefix.exists())

    def test_another_directory_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory) / "documents"
            prefix.mkdir()
            (prefix / "drawing.kra").write_text("x")

            with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()):
                install.remove_previous(prefix)

            self.assertTrue((prefix / "drawing.kra").is_file())

    def test_the_package_programs_assemble_the_staged_application(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            tools = root / "tools"
            with mock.patch.object(install.subprocess, "run") as run:
                install.assemble(root / "build", root / "work", root / "out/LibrePaint", tools)

        self.assertEqual(
            [call.args[0] for call in run.call_args_list],
            [
                ["cmake", "--install", str(root / "build"), "--prefix", str(root / "work/application")],
                [
                    str(tools / "bin/librepaint-macos-build-gmic"),
                    str(root / "work/application"),
                    str(root / "work/gmic-build"),
                    str(root / "work/gmic"),
                ],
                [
                    str(tools / "bin/librepaint-macos-assemble-app"),
                    str(root / "work/application"),
                    str(root / "work/gmic"),
                    str(root / "out/LibrePaint"),
                ],
            ],
        )

    def test_application_extensions_are_signed_with_the_sandbox_entitlement(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            plugins = Path(directory) / "PlugIns"
            for name in ("LibrePaintThumbnail.appex", "LibrePaintPreview.appex", "platforms"):
                (plugins / name).mkdir(parents=True)
            entitlements = Path(directory) / "appex_sandbox.entitlements"

            with mock.patch.object(install.subprocess, "run") as run:
                signed = install.sign_app_extensions(plugins, entitlements)

        expected = [plugins / "LibrePaintPreview.appex", plugins / "LibrePaintThumbnail.appex"]
        self.assertEqual(list(signed), expected)
        self.assertEqual(
            run.call_args_list,
            [
                mock.call(
                    [
                        "/usr/bin/codesign",
                        "--force",
                        "--sign",
                        "-",
                        "--entitlements",
                        str(entitlements),
                        str(extension),
                    ],
                    check=True,
                )
                for extension in expected
            ],
        )

    def test_spotlight_importers_receive_a_bundle_signature(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            contents = Path(directory) / "Contents"
            importer = contents / "Library/Spotlight/LibrePaintSpotlight.mdimporter"
            importer.mkdir(parents=True)

            with mock.patch.object(install.subprocess, "run") as run:
                signed = install.sign_spotlight_importers(contents)

        self.assertEqual(signed, (importer,))
        run.assert_called_once_with(
            ["/usr/bin/codesign", "--force", "--sign", "-", str(importer)],
            check=True,
        )

    def test_sandbox_entitlement_file_is_in_the_source_tree(self) -> None:
        self.assertTrue(install.APP_EXTENSION_ENTITLEMENTS.is_file())


if __name__ == "__main__":
    unittest.main()
