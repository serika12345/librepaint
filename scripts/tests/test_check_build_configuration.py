import importlib.util
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "check_build_configuration", ROOT / "scripts" / "check-build-configuration.py"
)
MODULE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = MODULE
SPEC.loader.exec_module(MODULE)

SUMMARY = """
-- The following features have been enabled:

 * Precompiled Headers, makes the build faster

-- The following OPTIONAL packages have been found:

 * GSL (required version >= 1.7), GNU Scientific Library

-- The following OPTIONAL packages have not been found:

 * SIP, Support for generating bindings
"""


class CheckBuildConfigurationTest(unittest.TestCase):
    def tree(self, directory, option="ON", macro="#define HAVE_GSL 1", targets=("libs/kritaui",),
             destination="${CMAKE_INSTALL_PREFIX}/lib/qml"):
        build = Path(directory)
        (build / "CMakeFiles").mkdir(parents=True)
        (build / "libs/tests").mkdir(parents=True)
        (build / "CMakeCache.txt").write_text(
            f"CMAKE_CACHEFILE_DIR:INTERNAL={build}\n"
            "CMAKE_HOME_DIRECTORY:INTERNAL=/source\n"
            "CMAKE_INSTALL_PREFIX:PATH=/nix/store/out\n"
            f"ENABLE_UPDATERS:BOOL={option}\n"
            "Qt6_DIR:PATH=/nix/store/x\n",
            encoding="utf-8",
        )
        (build / "feature-summary.txt").write_text(SUMMARY, encoding="utf-8")
        (build / "config-gsl.h").write_text(f"{macro}\n/* #undef OTHER */\n", encoding="utf-8")
        (build / "KoConfig.h").write_text(f'#define DIR "{build}"\n', encoding="utf-8")
        (build / "cmake_install.cmake").write_text(
            f'file(INSTALL DESTINATION "{destination}" TYPE FILE FILES "/source/a.qml")\n',
            encoding="utf-8",
        )
        (build / "libs/tests/config.h").write_text("#define TEST 1\n", encoding="utf-8")
        lines = []
        for target in (*targets, "libs/tests/kis_test", "libs/edit_cache"):
            parent, _, name = target.rpartition("/")
            lines.append(f"{build}/{parent}/CMakeFiles/{name}.dir")
        (build / "CMakeFiles/TargetDirectories.txt").write_text("\n".join(lines), encoding="utf-8")
        return MODULE.read_configuration(build, {"ENABLE_UPDATERS"})

    def pair(self, **changed):
        with tempfile.TemporaryDirectory() as left, tempfile.TemporaryDirectory() as right:
            return MODULE.differences(
                self.tree(Path(left) / "a", **changed), self.tree(Path(right) / "b")
            )

    def test_reads_the_product_configuration(self):
        with tempfile.TemporaryDirectory() as directory:
            configuration = self.tree(Path(directory) / "build")
        self.assertEqual(configuration["option"], {"ENABLE_UPDATERS": "ON"})
        self.assertEqual(
            configuration["feature"], {"Precompiled Headers": "on", "GSL": "on", "SIP": "off"}
        )
        self.assertEqual(
            configuration["define"],
            {
                "config-gsl.h:HAVE_GSL": "1",
                "config-gsl.h:OTHER": "undefined",
                "KoConfig.h:DIR": '"<build>"',
            },
        )
        self.assertEqual(configuration["target"], {"libs/kritaui": "built"})

    def test_two_trees_of_one_configuration_are_equal(self):
        self.assertEqual(self.pair(), [])

    def test_an_absolute_destination_equals_a_relative_one(self):
        self.assertEqual(self.pair(destination="/nix/store/out/lib/qml"), [])

    def test_reports_an_install_directory(self):
        found = self.pair(destination="/nix/store/out/lib/qt-6/qml")
        self.assertEqual([item.name for item in found], ["<prefix>/lib/qml", "<prefix>/lib/qt-6/qml"])

    def test_reports_an_option_a_macro_and_a_target(self):
        found = self.pair(option="FALSE", macro="/* #undef HAVE_GSL */", targets=())
        self.assertEqual(
            [(item.kind, item.incremental, item.nix) for item in found],
            [("option", "OFF", "ON"), ("define", "undefined", "1"), ("target", "absent", "built")],
        )

    def judge(self, **changes):
        difference = MODULE.Difference("option", "ENABLE_UPDATERS", "OFF", "ON")
        entry = {
            "platforms": ["linux"],
            "kind": "option",
            "name": "ENABLE_UPDATERS",
            "incremental": "OFF",
            "nix": "ON",
            "reason": "intended",
        }
        entry.update(changes)
        return MODULE.judge([difference], [entry], "linux")

    def test_an_entry_with_a_reason_allows_its_difference(self):
        self.assertEqual(self.judge(), [])

    def test_an_entry_allows_only_its_values_and_platform(self):
        self.assertEqual(len(self.judge(nix="dev")), 2)
        self.assertEqual(len(self.judge(platforms=["macos"])), 1)

    def test_an_entry_needs_a_reason_and_a_difference(self):
        self.assertIn("no reason", self.judge(reason="")[0])
        entry = {"platforms": ["linux"], "kind": "option", "name": "X", "reason": "intended"}
        self.assertIn("no difference", MODULE.judge([], [entry], "linux")[0])

    def test_only_the_native_trees_depend_on_the_presets(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            build = root / "build"
            build.mkdir()
            (build / "build.ninja").write_text("", encoding="utf-8")
            presets = root / "CMakePresets.json"
            presets.write_text("{}", encoding="utf-8")
            configured = (build / "build.ninja").stat().st_mtime
            os.utime(presets, (configured + 10, configured + 10))
            self.assertEqual(MODULE.newer_input(root, build, True), presets)
            self.assertIsNone(MODULE.newer_input(root, build, False))

    def test_a_named_build_tree_replaces_the_newest_one(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            item = next(item for item in MODULE.PLATFORMS if item.name == "android-x86_64")
            older = root / "build/android/x86_64/older"
            newer = root / "build/android/x86_64/newer"
            for tree in (older, newer):
                tree.mkdir(parents=True)
                (tree / "build.ninja").write_text("", encoding="utf-8")
            stamp = (older / "build.ninja").stat().st_mtime
            os.utime(newer / "build.ninja", (stamp + 10, stamp + 10))
            self.assertEqual(MODULE.build_tree(root, item), newer)
            self.assertEqual(MODULE.build_tree(root, item, older), older)
            self.assertIsNone(MODULE.build_tree(root, item, root / "missing"))

    def test_the_expected_differences_give_a_reason(self):
        path = ROOT / "nix" / "build-configuration" / "expected-differences.json"
        for entry in json.loads(path.read_text(encoding="utf-8")):
            self.assertTrue(entry["reason"], entry["name"])
            self.assertIn(entry["kind"], set(MODULE.KINDS))


if __name__ == "__main__":
    unittest.main()
