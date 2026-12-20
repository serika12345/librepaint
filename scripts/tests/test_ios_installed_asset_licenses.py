# SPDX-License-Identifier: GPL-3.0-or-later
"""Every drawing asset that the iOS build installs has exactly one license."""
import fnmatch
import hashlib
import importlib.util
import json
import pathlib
import re
import unittest
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
DATA = ROOT / "krita/data"
MANIFEST = json.loads((ROOT / "packaging/ios/manifests/installed-asset-licenses.json").read_text("utf-8"))
EXCLUDED = {entry["path"] for entry in MANIFEST["excluded"]}
EMBEDDED = [entry for group in MANIFEST["license_groups"] for entry in group.get("embedded_files", [])]


SPEC = importlib.util.spec_from_file_location("check_ipa_assets", ROOT / "packaging/ios/scripts/check-ipa-assets.py")
CHECK = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(CHECK)


def installed_files():
    return CHECK.installed_files(ROOT, MANIFEST)


def packaged_files():
    """The application files of an IPA that holds every asset once."""
    data = {f"share/krita/{name}": (DATA / name).read_bytes() for name in installed_files()}
    for kind in ("bundles", "profiles", "other_files"):
        for entry in MANIFEST[kind]:
            data[f"share/{entry['path']}"] = (ROOT / entry["path"]).read_bytes()
    return data


def groups_of(name):
    return [group for group in MANIFEST["license_groups"]
            if any(fnmatch.fnmatchcase(name, pattern) for pattern in group["patterns"])]


class InstalledAssetLicenses(unittest.TestCase):
    def test_every_installed_file_has_one_group(self):
        files = installed_files()
        self.assertGreater(len(files), 350)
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

    def test_notices_are_installed(self):
        cmake = (DATA / "CMakeLists.txt").read_text("utf-8")
        for entry in MANIFEST["license_groups"] + MANIFEST["bundles"] + MANIFEST["other_files"] + EMBEDDED:
            for notice in entry["notice_paths"]:
                self.assertTrue((ROOT / notice).is_file(), notice)
                self.assertIn(notice.removeprefix("krita/data/"), cmake, notice)

    def test_bundles_and_exclusions_match_cmake(self):
        ios = (DATA / "bundles/CMakeLists.txt").read_text("utf-8").split("else()")[0]
        ios = re.sub(r"#.*", "", ios)
        for bundle in MANIFEST["bundles"]:
            self.assertIn(pathlib.PurePath(bundle["path"]).name, ios)
        for path in EXCLUDED:
            self.assertTrue((ROOT / path).is_file(), path)
            self.assertNotIn(pathlib.PurePath(path).name, ios)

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

    def test_a_complete_application_passes(self):
        count, problems = CHECK.check(ROOT, packaged_files())
        self.assertEqual(problems, [])
        self.assertGreater(count, 350)

    def test_a_renamed_asset_is_found_by_its_content(self):
        files = packaged_files()
        name = next(name for name in files if name.endswith(".kra"))
        files[str(pathlib.PurePath(name).parent / ".source" / pathlib.PurePath(name).name)] = files.pop(name)
        self.assertEqual(CHECK.check(ROOT, files)[1], [])

    def test_a_missing_and_an_unknown_asset_fail(self):
        files = packaged_files()
        del files["share/krita/brushes/triangle.svg"]
        files["share/krita/brushes/unlisted.gbr"] = b"unlisted"
        self.assertEqual(
            CHECK.check(ROOT, files)[1],
            ["missing: krita/data/brushes/triangle.svg", "unknown: share/krita/brushes/unlisted.gbr"],
        )


if __name__ == "__main__":
    unittest.main()
