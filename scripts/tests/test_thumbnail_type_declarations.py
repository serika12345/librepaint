#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Contract between the document types of the applications and the extensions.

The thumbnail and preview extensions are selected by type, so the application
declares every type they support. The .procreate type belongs to Procreate.
On macOS, where Procreate does not exist, LibrePaint borrows the declaration
and claims no association. The .clip type belongs to CLIP STUDIO PAINT, which
exists on macOS: LibrePaint imports a type of its own, which gives way to the
exported one, and claims no association. On iPadOS, where two extensions for
one type compete without a defined order, LibrePaint leaves both types alone.
"""

from __future__ import annotations

from pathlib import Path
import plistlib
import unittest


KRITA = Path(__file__).resolve().parents[2] / "krita"
# The types of other applications' formats, by file name extension.
FOREIGN_TYPES = {
    "clip": "io.github.serika12345.librepaint.clip-document",
    "procreate": "si.savage.procreate.document",
}
# Application property list, the extensions built for the same system, and the
# formats they cover.
SYSTEMS = {
    "macOS": (
        "Info.plist.template",
        ("thumbnail/Info.plist.in", "preview/Info.plist.in"),
        ["clip", "kra", "krz", "ora", "procreate"],
    ),
    "iPadOS": ("Info.ios.plist.in", ("thumbnail/Info.ios.plist.in",), ["kra", "krz", "ora"]),
}


def load(path: Path) -> dict:
    with path.open("rb") as stream:
        return plistlib.load(stream)


def declared(info: dict, key: str) -> dict[str, list[str]]:
    return {
        entry["UTTypeIdentifier"]: entry["UTTypeTagSpecification"]["public.filename-extension"]
        for entry in info.get(key, [])
    }


class ThumbnailTypeDeclarationsTest(unittest.TestCase):
    def test_extensions_cover_the_document_formats_with_declared_types(self) -> None:
        for system, (application, extensions, formats) in SYSTEMS.items():
            info = load(KRITA / application)
            types = declared(info, "UTExportedTypeDeclarations")
            types.update(declared(info, "UTImportedTypeDeclarations"))
            for extension in extensions:
                with self.subTest(system=system, extension=extension):
                    attributes = load(KRITA / "integration" / extension)["NSExtension"]["NSExtensionAttributes"]
                    supported = attributes["QLSupportedContentTypes"]
                    self.assertLessEqual(set(supported), set(types))
                    suffixes = sorted(suffix for name in supported for suffix in types[name])
                    self.assertEqual(suffixes, formats)

    def test_the_foreign_types_have_no_association(self) -> None:
        for system, (application, _extensions, formats) in SYSTEMS.items():
            info = load(KRITA / application)
            imported = declared(info, "UTImportedTypeDeclarations")
            exported = declared(info, "UTExportedTypeDeclarations")
            for suffix, foreign_type in FOREIGN_TYPES.items():
                with self.subTest(system=system, suffix=suffix):
                    self.assertEqual(imported.get(foreign_type), [suffix] if suffix in formats else None)
                    for identifier, suffixes in {**exported, **imported}.items():
                        if identifier != foreign_type:
                            self.assertNotIn(suffix, suffixes)
                    self.assertNotIn(foreign_type, exported)
                    for document_type in info["CFBundleDocumentTypes"]:
                        self.assertNotIn(foreign_type, document_type.get("LSItemContentTypes", []))
                        self.assertNotIn(suffix, document_type.get("CFBundleTypeExtensions", []))

    def test_the_identifier_of_clip_studio_paint_is_not_used(self) -> None:
        for application, extensions, _formats in SYSTEMS.values():
            for path in (KRITA / application, *(KRITA / "integration" / extension for extension in extensions)):
                with self.subTest(path=path.name):
                    self.assertNotIn("jp.co.celsys", path.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
