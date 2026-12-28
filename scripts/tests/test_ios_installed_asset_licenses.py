# SPDX-License-Identifier: GPL-3.0-or-later
"""Every drawing asset that the iOS build installs has exactly one license."""
import fnmatch
import hashlib
import importlib.util
import json
import pathlib
import unittest
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
DATA = ROOT / "krita/data"
MANIFEST = json.loads((ROOT / "packaging/ios/manifests/installed-asset-licenses.json").read_text("utf-8"))
EMBEDDED = [entry for group in MANIFEST["license_groups"] for entry in group.get("embedded_files", [])]


SPEC = importlib.util.spec_from_file_location("check_ipa_assets", ROOT / "packaging/ios/scripts/check-ipa-assets.py")
CHECK = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(CHECK)


def installed_files():
    return CHECK.installed_files(ROOT, MANIFEST)


def groups_of(name):
    return [group for group in MANIFEST["license_groups"]
            if any(fnmatch.fnmatchcase(name, pattern) for pattern in group["patterns"])]


class InstalledAssetLicenses(unittest.TestCase):
    def test_every_installed_file_has_one_group(self):
        files = installed_files()
        self.assertTrue(files)
        wrong = {name: [group["id"] for group in groups_of(name)]
                 for name in files if len(groups_of(name)) != 1}
        self.assertEqual(wrong, {})

    def test_bundle_identical_files_match_their_bundles(self):
        group = next(g for g in MANIFEST["license_groups"] if "identical_to_entry_of" in g)
        known = set()
        for bundle in group["identical_to_entry_of"]:
            with zipfile.ZipFile(ROOT / bundle) as archive:
                self.assertIn('meta:name="license" meta:value="CC-0"', archive.read("meta.xml").decode())
                known |= {hashlib.sha256(archive.read(name)).digest() for name in archive.namelist()}
        for name in installed_files():
            if groups_of(name) == [group]:
                self.assertIn(hashlib.sha256((DATA / name).read_bytes()).digest(), known, name)

    def test_embedded_files_are_unchanged(self):
        for entry in EMBEDDED:
            with zipfile.ZipFile(ROOT / entry["path"]) as archive:
                data = archive.read(entry["entry"])
            self.assertEqual(hashlib.sha256(data).hexdigest(), entry["sha256"])

    def test_profiles_carry_their_permission(self):
        for entry in MANIFEST["profiles"]:
            data = (ROOT / entry["path"]).read_bytes()
            tag = entry["copyright_tag"]
            self.assertTrue(tag.encode() in data or tag.encode("utf-16-be") in data, entry["path"])


if __name__ == "__main__":
    unittest.main()
