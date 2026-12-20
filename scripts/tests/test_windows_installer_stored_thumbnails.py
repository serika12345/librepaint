# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the installer rule for the .procreate and .clip thumbnail providers.

The formats belong to other applications: the installer registers the
LibrePaint provider only where nothing handles the type yet, and the
uninstaller removes only what the installer wrote.
"""

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHELL_INTEGRATION = ROOT / "packaging/windows/installer/librepaint_shell_integration.nsh"
INSTALLER = ROOT / "packaging/windows/installer/installer_krita.nsi"
HANDLER_KEY = "${EXTENSION}\\shellex\\{E357FCCD-A995-4576-B01F-234630154E96}"


def macro(text: str, name: str) -> str:
    match = re.search(r"!macro " + name + r"\b[^\n]*\n(.*?)!macroend", text, re.S)
    if match is None:
        raise AssertionError(f"macro {name} is missing")
    return match.group(1)


class StoredThumbnailInstallerTest(unittest.TestCase):
    def setUp(self) -> None:
        self.text = SHELL_INTEGRATION.read_text(encoding="utf-8")

    def test_registration_checks_existing_handlers_before_writing(self) -> None:
        body = macro(self.text, "LibrePaint_RegisterStoredThumbnail_Macro")
        first_write = min(body.index("WriteRegStr"), body.index("File "))
        checks = body[:first_write]
        self.assertIn(f'ReadRegStr $R9 HKCR "{HANDLER_KEY}"', checks)
        self.assertIn('ReadRegStr $R9 HKCR "${EXTENSION}" ""', checks)
        self.assertIn('ReadRegStr $R9 HKCR "$R9\\shellex\\{E357FCCD-A995-4576-B01F-234630154E96}"', checks)
        self.assertIn("$R9 != \"${CLSID}\"", checks)
        self.assertIn('${If} $R8 == ""', checks)

    def test_registration_writes_no_default_program(self) -> None:
        body = macro(self.text, "LibrePaint_RegisterStoredThumbnail_Macro")
        self.assertNotRegex(body, r'WriteRegStr HKCR "\$\{EXTENSION\}" ')
        self.assertNotIn("OpenWithProgIds", body)

    def test_unregistration_removes_only_its_own_handler(self) -> None:
        body = macro(self.text, "LibrePaint_UnregisterStoredThumbnail_Macro")
        read = body.index(f'ReadRegStr $R9 HKCR "{HANDLER_KEY}"')
        delete = body.index(f'DeleteRegKey HKCR "{HANDLER_KEY}"')
        self.assertLess(read, delete)
        self.assertIn('${If} $R9 == "${CLSID}"', body[read:delete])

    def test_installer_registers_and_unregisters_each_format(self) -> None:
        installer = INSTALLER.read_text(encoding="utf-8")
        for extension, name in ((".procreate", "PROCREATE"), (".clip", "CLIP")):
            provider = (
                f'"{extension}" "${{LIBREPAINT_CLSID_{name}THUMBNAIL}}" "${{LIBREPAINT_{name}THUMBNAIL_DLL}}"'
            )
            with self.subTest(extension=extension):
                self.assertIn("${LibrePaint_RegisterStoredThumbnail} " + provider, installer)
                self.assertIn("${LibrePaint_UnregisterStoredThumbnail} " + provider, installer)
                self.assertIn(f"!define LIBREPAINT_CLSID_{name}THUMBNAIL ", self.text)

    def test_registration_does_not_depend_on_the_krita_shell_extension(self) -> None:
        # Krita on the machine switches SEC_shellex off, and neither format has
        # a handler there yet.
        installer = INSTALLER.read_text(encoding="utf-8")
        sections = dict(re.findall(r'^Section "([^"]+)"[^\n]*\n(.*?)^SectionEnd', installer, re.S | re.M))
        for name in ("$(SectionShellEx)", "un.$(SectionShellEx)"):
            self.assertNotIn("StoredThumbnail}", sections[name])
        registration = sections["-Main_stored_thumbnails"]
        self.assertIn('${OrIf} $ForeignThumbnailProvider != ""', registration)
        self.assertEqual(registration.count("${LibrePaint_RegisterStoredThumbnail}"), 2)
        removal = sections["un.Main_stored_thumbnails"]
        self.assertNotIn("UninstallShellExInstalled", removal)
        self.assertEqual(removal.count("${LibrePaint_UnregisterStoredThumbnail}"), 2)

    def test_in_use_check_closes_the_file_it_opened(self) -> None:
        # An error left by an earlier registry read must not skip FileClose:
        # the uninstaller could then not delete LibrePaint.exe.
        text = (ROOT / "packaging/windows/installer/include/IsFileInUse.nsh").read_text(encoding="utf-8")
        body = macro(text, "_IsFileInUse")
        steps = [line.split()[0] for line in body.splitlines() if line.strip()]
        start = steps.index("IfFileExists")
        self.assertEqual(
            steps[start:], ["IfFileExists", "ClearErrors", "FileOpen", "IfErrors", "FileClose", "StrCmp"]
        )
        self.assertIn("`0` +5", body)

    def test_class_identifiers_match_the_sources(self) -> None:
        for name, source in (("PROCREATE", "Procreate"), ("CLIP", "Clip")):
            with self.subTest(format=source):
                code = (ROOT / f"packaging/windows/thumbnails/LibrePaint{source}Thumbnail.cpp").read_text()
                values = re.search(r"thumbnailClassId =\s*(\{.*?\}\});", code, re.S).group(1)
                digits = "".join(re.findall(r"0x([0-9a-f]+)", values)).upper()
                identifier = re.search(rf"LIBREPAINT_CLSID_{name}THUMBNAIL \"\{{(.*?)\}}\"", self.text).group(1)
                self.assertEqual(identifier.replace("-", ""), digits)


if __name__ == "__main__":
    unittest.main()
