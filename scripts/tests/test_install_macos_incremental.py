#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

from __future__ import annotations

from importlib.machinery import SourceFileLoader
import importlib.util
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
    def test_restaging_qt_plugins_keeps_application_extensions(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            plugins = Path(directory) / "PlugIns"
            (plugins / "LibrePaintThumbnail.appex/Contents/MacOS").mkdir(parents=True)
            (plugins / "LibrePaintThumbnail.appex/Contents/MacOS/LibrePaintThumbnail").write_text("x")
            (plugins / "imageformats").mkdir()
            (plugins / "imageformats/libqsvg.dylib").write_text("stale")
            (plugins / "stale.txt").write_text("stale")

            install.clear_qt_plugins(plugins)

            self.assertEqual(
                sorted(path.name for path in plugins.iterdir()),
                ["LibrePaintThumbnail.appex"],
            )
            self.assertTrue(
                (plugins / "LibrePaintThumbnail.appex/Contents/MacOS/LibrePaintThumbnail").is_file()
            )

    def test_first_staging_creates_the_plugin_directory(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            plugins = Path(directory) / "PlugIns"
            install.clear_qt_plugins(plugins)
            self.assertTrue(plugins.is_dir())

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
