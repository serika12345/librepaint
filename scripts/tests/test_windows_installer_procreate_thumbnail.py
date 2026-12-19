# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the installer rule for the .procreate thumbnail provider.

.procreate belongs to another application: the installer registers the
LibrePaint provider only where nothing handles the type yet, and the
uninstaller removes only what the installer wrote.
"""

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHELL_INTEGRATION = ROOT / "packaging/windows/installer/librepaint_shell_integration.nsh"
INSTALLER = ROOT / "packaging/windows/installer/installer_krita.nsi"
HANDLER_KEY = ".procreate\\shellex\\{E357FCCD-A995-4576-B01F-234630154E96}"


def macro(text: str, name: str) -> str:
    match = re.search(r"!macro " + name + r"\n(.*?)!macroend", text, re.S)
    if match is None:
        raise AssertionError(f"macro {name} is missing")
    return match.group(1)


class ProcreateThumbnailInstallerTest(unittest.TestCase):
    def setUp(self) -> None:
        self.text = SHELL_INTEGRATION.read_text(encoding="utf-8")

    def test_registration_checks_existing_handlers_before_writing(self) -> None:
        body = macro(self.text, "LibrePaint_RegisterProcreateThumbnail_Macro")
        first_write = min(body.index("WriteRegStr"), body.index("File "))
        checks = body[:first_write]
        self.assertIn(f'ReadRegStr $R9 HKCR "{HANDLER_KEY}"', checks)
        self.assertIn('ReadRegStr $R9 HKCR ".procreate" ""', checks)
        self.assertIn('ReadRegStr $R9 HKCR "$R9\\shellex\\{E357FCCD-A995-4576-B01F-234630154E96}"', checks)
        self.assertIn("$R9 != \"${LIBREPAINT_CLSID_PROCREATETHUMBNAIL}\"", checks)
        self.assertIn('${If} $R8 == ""', checks)

    def test_registration_writes_no_default_program(self) -> None:
        body = macro(self.text, "LibrePaint_RegisterProcreateThumbnail_Macro")
        self.assertNotRegex(body, r'WriteRegStr HKCR "\.procreate" ')
        self.assertNotIn("OpenWithProgIds", body)

    def test_unregistration_removes_only_its_own_handler(self) -> None:
        body = macro(self.text, "LibrePaint_UnregisterProcreateThumbnail_Macro")
        read = body.index(f'ReadRegStr $R9 HKCR "{HANDLER_KEY}"')
        delete = body.index(f'DeleteRegKey HKCR "{HANDLER_KEY}"')
        self.assertLess(read, delete)
        self.assertIn('${If} $R9 == "${LIBREPAINT_CLSID_PROCREATETHUMBNAIL}"', body[read:delete])

    def test_installer_uses_both_macros(self) -> None:
        installer = INSTALLER.read_text(encoding="utf-8")
        self.assertIn("${LibrePaint_RegisterProcreateThumbnail}", installer)
        self.assertIn("${LibrePaint_UnregisterProcreateThumbnail}", installer)


if __name__ == "__main__":
    unittest.main()
