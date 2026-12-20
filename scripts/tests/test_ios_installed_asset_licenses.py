# SPDX-License-Identifier: GPL-3.0-or-later
"""Every drawing asset that the iOS build installs has exactly one license."""
import fnmatch
import hashlib
import json
import pathlib
import re
import unittest
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
DATA = ROOT / "krita/data"
MANIFEST = json.loads((ROOT / "packaging/ios/manifests/installed-asset-licenses.json").read_text("utf-8"))
EXCLUDED = {entry["path"] for entry in MANIFEST["excluded"]}


def installed_files():
    """Files of the asset directories that their CMakeLists.txt names."""
    files = set()
    for directory in MANIFEST["directories"]:
        for cmake in (DATA / directory).rglob("CMakeLists.txt"):
            text = re.sub(r"#.*", "", cmake.read_text("utf-8")).replace("\\)", "\0")
            names = {name.replace("\0", ")").strip('"') for name in re.findall(r'"[^"]+"|[^\s()]+', text)}
            # The animation templates are listed without their suffixes.
            names |= {name + suffix for name in names for suffix in (".kra", ".desktop")}
            for name in names:
                path = cmake.parent / name
                if path.is_file() and str(path.relative_to(ROOT)) not in EXCLUDED:
                    files.add(path.relative_to(DATA).as_posix())
    return files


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
        for entry in MANIFEST["license_groups"] + MANIFEST["bundles"]:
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
        animation = (DATA / "templates/animation/CMakeLists.txt").read_text("utf-8")
        self.assertIn("if(NOT IOS)", animation.split("Anim-Jp-EN")[0])


if __name__ == "__main__":
    unittest.main()
