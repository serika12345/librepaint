import importlib.util
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "check_build_inputs", ROOT / "scripts" / "check-build-inputs.py"
)
MODULE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = MODULE
SPEC.loader.exec_module(MODULE)

ENTRIES = ["libs", "krita"]
TEST_DIRECTORIES = ["tests"]


def ninja_deps(records):
    """Encode (output, inputs) records as a version 4 ninja dependency log."""
    data = MODULE.DEPS_SIGNATURE + struct.pack("<i", MODULE.DEPS_VERSION)
    ids = {}

    def path_id(name):
        nonlocal data
        if name not in ids:
            ids[name] = len(ids)
            encoded = name.encode()
            encoded += b"\0" * (-len(encoded) % 4)
            data += struct.pack("<I", len(encoded) + 4) + encoded
            data += struct.pack("<I", ~ids[name] & 0xFFFFFFFF)
        return ids[name]

    for output, inputs in records:
        numbers = [path_id(output), *(path_id(name) for name in inputs)]
        payload = struct.pack("<iq", numbers[0], 1)
        payload += struct.pack(f"<{len(inputs)}i", *numbers[1:])
        data += struct.pack("<I", len(payload) | 0x80000000) + payload
    return data


class CheckBuildInputsTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve() / "source"
        self.build = Path(directory.name).resolve() / "build"
        self.root.mkdir()
        self.build.mkdir()
        self.write_source("libs/a.cpp", "libs/a.h")
        (self.build / "build.ninja").write_text(
            "build libs/a.o: CXX_COMPILER\nbuild libs/tests/test.o: CXX_COMPILER\n",
            encoding="utf-8",
        )

    def write_source(self, *names):
        for name in names:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("", encoding="utf-8")

    def problems(self, tracked=("libs/a.cpp", "libs/a.h"), platform="linux"):
        tree = MODULE.BuildTree(platform, self.root, self.build)
        findings = MODULE.check(tree, self.root, ENTRIES, TEST_DIRECTORIES, set(tracked))
        return {finding.path: finding.problem for finding in findings}

    def record(self, output, *inputs):
        names = [str(self.root / name) for name in inputs]
        (self.build / ".ninja_deps").write_bytes(ninja_deps([(output, names)]))

    def test_accepts_a_tracked_file_of_the_filter(self):
        self.record("libs/a.o", "libs/a.cpp", "libs/a.h")
        self.assertEqual(self.problems(), {})

    def test_reports_a_header_outside_the_filter(self):
        self.write_source("config/updater.h")
        self.record("libs/a.o", "libs/a.cpp", "config/updater.h")
        self.assertIn("build-source.json", self.problems()["config/updater.h"])

    def test_reports_a_header_unknown_to_git(self):
        self.write_source("libs/new.h")
        self.record("libs/a.o", "libs/new.h")
        self.assertIn("git add", self.problems()["libs/new.h"])

    def test_accepts_the_name_a_case_insensitive_volume_resolves(self):
        self.write_source("libs/b.h")
        if not (self.root / "libs/B.h").exists():
            os.link(self.root / "libs/b.h", self.root / "libs/B.h")
        self.record("libs/a.o", "libs/B.h")
        tracked = ("libs/a.cpp", "libs/a.h", "libs/b.h")
        self.assertEqual(self.problems(tracked), {})

    def test_resolves_paths_relative_to_the_build_tree(self):
        self.write_source("libs/new.h")
        (self.build / ".ninja_deps").write_bytes(
            ninja_deps([("libs/a.o", ["../source/libs/new.h"])])
        )
        self.assertIn("libs/new.h", self.problems())

    def test_reports_a_test_header_only_for_a_product_object(self):
        self.write_source("libs/tests/helper.h")
        self.record("libs/tests/test.o", "libs/tests/helper.h")
        self.assertEqual(self.problems(), {})
        self.record("libs/a.o", "libs/tests/helper.h")
        self.assertIn("test directory", self.problems()["libs/tests/helper.h"])

    def test_ignores_the_record_of_an_output_the_manifest_no_longer_has(self):
        self.write_source("libs/tests/helper.h")
        self.record("krita/old.o", "libs/tests/helper.h")
        self.assertEqual(self.problems(), {})

    def test_reads_escaped_and_implicit_outputs_of_the_manifest(self):
        self.assertEqual(
            MODULE.manifest_outputs("build a$ b.o c$:d.o | e.o: CXX x.cpp || y\nrule CXX\n"),
            {"a b.o", "c:d.o", "e.o"},
        )

    def test_uses_the_latest_record_and_existing_files(self):
        self.write_source("config/old.h")
        old = str(self.root / "config" / "old.h")
        gone = str(self.root / "config" / "gone.h")
        (self.build / ".ninja_deps").write_bytes(
            ninja_deps([("libs/a.o", [old]), ("libs/a.o", [gone])])
        )
        self.assertEqual(self.problems(), {})

    def test_ignores_a_partial_last_record(self):
        self.record("libs/a.o", "libs/a.h")
        path = self.build / ".ninja_deps"
        path.write_bytes(path.read_bytes() + struct.pack("<I", 4096) + b"abc")
        self.assertEqual(self.problems(), {})

    def test_reports_a_damaged_log_and_where_to_cut_it(self):
        self.write_source("config/updater.h")
        self.record("libs/a.o", "libs/a.h")
        path = self.build / ".ninja_deps"
        intact = path.stat().st_size
        name = str(self.root / "config/updater.h").encode()
        name += b"\0" * (-len(name) % 4)
        path.write_bytes(
            path.read_bytes()
            + struct.pack("<I", len(name) + 4)
            + name
            + struct.pack("<I", ~7 & 0xFFFFFFFF)
            + struct.pack("<I", 16 | 0x80000000)
            + struct.pack("<iqi", 0, 1, 2)
        )
        self.assertIn(f"truncate -s {intact} ", self.problems()[".ninja_deps"])
        os.truncate(path, intact)
        self.assertEqual(self.problems(), {})

    def test_reports_sources_and_installed_files(self):
        self.write_source("assets/a b.svg", "assets/icon.png")
        escaped = str(self.root / "assets" / "a b.svg").replace(" ", "$ ")
        (self.build / "build.ninja").write_text(
            f"build x: RCC {escaped} | {self.root}/libs/a.cpp\n", encoding="utf-8"
        )
        (self.build / "krita").mkdir()
        (self.build / "krita" / "cmake_install.cmake").write_text(
            f'file(INSTALL DESTINATION "share" FILES "{self.root}/assets/icon.png")\n',
            encoding="utf-8",
        )
        self.assertEqual(set(self.problems()), {"assets/a b.svg", "assets/icon.png"})

    def test_accepts_an_expected_file_on_its_platform_only(self):
        self.write_source("packaging/android/apk/build.gradle")
        self.record("libs/a.o", "packaging/android/apk/build.gradle")
        self.assertEqual(self.problems(platform="android"), {})
        self.assertIn("packaging/android/apk/build.gradle", self.problems())

    def test_the_filter_names_existing_files(self):
        entries, _tests, platforms = MODULE.load_filter(ROOT / "nix" / "build-source.json")
        for entry in entries + [name for names in platforms.values() for name in names]:
            self.assertTrue((ROOT / entry).exists(), entry)


if __name__ == "__main__":
    unittest.main()
