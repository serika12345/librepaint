# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of scripts/perf/windows-payload.sh.

A Windows payload mixes the release archive's runtime files with the
incremental build tree's DLLs. When the tree still has work, the archive's
older tool plugins stay in place, and the tool plugin calls a virtual
function through the earlier table. The script must therefore read the plan
for target all and refuse the payload before it unpacks anything, except for
the outputs the script's allow list names with a reason.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = REPO_ROOT / "scripts/perf/windows-payload.sh"

QT_ROOT_FILES = {
    "bin/Qt6Core.dll": b"qt-core",
    "bin/Qt6Gui.dll": b"qt-gui",
    "bin/Qt6Widgets.dll": b"qt-widgets",
    "lib/qt-6/plugins/platforms/qwindows.dll": b"qt-windows",
}

TOOLS = b"libkritatools from the build tree"
DEFAULT_TOOLS = b"kritadefaulttools from the build tree"
APPLICATION_UI = b"libkritaapplicationui from the build tree"
PREDICTOR_MODEL = b"motion predictor model"
AOSP_NOTICE = b"aosp predictor notice"


@unittest.skipUnless(
    all(shutil.which(name) for name in ("unzip", "zip", "sha256sum", "stat", "bash")),
    "the payload assembly needs the GNU build tools",
)
class WindowsPayloadTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.tree = self.root / "tree"
        (self.tree / "scripts").mkdir(parents=True)
        predictor = self.tree / "krita/data/predictor"
        predictor.mkdir(parents=True)
        (predictor / "motion_predictor_model.tflite").write_bytes(PREDICTOR_MODEL)
        (predictor / "AOSP-NOTICE.txt").write_bytes(AOSP_NOTICE)
        self.build_tree = self.root / "ninja"
        self.build_tree.mkdir()
        (self.build_tree / "build.ninja").write_text("", encoding="utf-8")
        self.qt_root = self.root / "qt"
        for name, data in QT_ROOT_FILES.items():
            path = self.qt_root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        (self.build_tree / "CMakeCache.txt").write_text(
            f"Qt6_DIR:PATH={self.qt_root}/lib/cmake/Qt6\n", encoding="utf-8"
        )
        for name, data in (
            ("libkritatools.dll", TOOLS),
            ("kritadefaulttools.dll", DEFAULT_TOOLS),
            ("libkritaapplicationui.dll", APPLICATION_UI),
        ):
            path = self.build_tree / "lib" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        self.plan_output = self.root / "plan.txt"
        self.plan_output.write_text("ninja: no work to do.\n", encoding="utf-8")
        self.explain_output = self.root / "explain.txt"
        self.explain_output.write_text("", encoding="utf-8")
        self.write_tree_stub()
        self.zip = self.root / "release.zip"
        with zipfile.ZipFile(self.zip, "w") as archive:
            for name, data in (
                ("bin/Qt6Core.dll", b"qt-core"),
                ("bin/Qt6Gui.dll", b"qt-gui"),
                ("bin/Qt6Widgets.dll", b"qt-widgets"),
                ("bin/plugins/platforms/qwindows.dll", b"qt-windows"),
            ):
                archive.writestr(name, data)
            archive.writestr("bin/LibrePaint.exe", b"launcher")
            archive.writestr("bin/libkritaapplicationui.dll", b"archive")
            archive.writestr("lib/kritaplugins/libkritatools.dll", b"archive")
            archive.writestr("lib/kritaplugins/kritadefaulttools.dll", b"archive")
        self.bin_dir = self.root / "bin"
        self.bin_dir.mkdir()
        direnv = self.bin_dir / "direnv"
        direnv.write_text('#!/bin/sh\nshift 2\nexec "$@"\n', encoding="utf-8")
        direnv.chmod(0o755)
        ninja = self.bin_dir / "ninja"
        ninja.write_text(
            f'#!/bin/sh\ncat {self.explain_output} >&2\nexit 0\n', encoding="utf-8"
        )
        ninja.chmod(0o755)

    def write_tree_stub(self):
        stub = self.tree / "scripts" / "build-incremental"
        stub.write_text(
            "#!/bin/sh\n"
            'case "$2" in\n'
            f"  plan) cat {self.plan_output} ;;\n"
            f"  path) echo {self.build_tree} ;;\n"
            "esac\n",
            encoding="utf-8",
        )
        stub.chmod(0o755)

    def run_script(self, out):
        environment = dict(os.environ)
        environment["PATH"] = f"{self.bin_dir}{os.pathsep}{environment['PATH']}"
        return subprocess.run(
            [
                "bash",
                str(SCRIPT),
                "--tree",
                str(self.tree),
                "--zip",
                str(self.zip),
                str(out),
            ],
            capture_output=True,
            text=True,
            env=environment,
        )

    def test_a_tree_with_work_refuses_the_payload(self):
        self.plan_output.write_text(
            "ninja: Entering directory `ninja'\n"
            "[1/2] Building CXX object libs/tools/CMakeFiles/kritatools.dir/kis_tool.cc.o\n"
            "[2/2] Linking CXX shared library lib/libkritatools.dll\n",
            encoding="utf-8",
        )
        self.explain_output.write_text(
            "ninja explain: output "
            "libs/tools/CMakeFiles/kritatools.dir/kis_tool.cc.o doesn't exist\n"
            "ninja explain: output lib/libkritatools.dll doesn't exist\n",
            encoding="utf-8",
        )
        out = self.root / "out"
        result = self.run_script(out)
        self.assertEqual(result.returncode, 6, result.stderr)
        self.assertIn("target all still has work", result.stderr)
        self.assertIn("kis_tool.cc.o", result.stderr)
        self.assertFalse(out.exists(), "the payload was assembled before the check")

    def test_a_tree_with_only_the_listed_work_assembles_the_payload(self):
        self.plan_output.write_text(
            "ninja: Entering directory `ninja'\n"
            "[1/3] Generating mo...\n"
            "[2/3] Generating ts...\n"
            "[3/3] Linking CXX shared module bin/kritawebpexport.dll\n",
            encoding="utf-8",
        )
        self.explain_output.write_text(
            "ninja explain: output CMakeFiles/pofiles-0123456789abcdef doesn't exist\n"
            "ninja explain: output CMakeFiles/tsfiles-0123456789abcdef doesn't exist\n"
            "ninja explain: output bin/kritawebpexport.dll older than most recent"
            " input auxiliary/libwebpmux.dll.a\n",
            encoding="utf-8",
        )
        out = self.root / "out"
        result = self.run_script(out)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("plan=allowed CMakeFiles/pofiles-", result.stdout)
        self.assertIn("plan=allowed CMakeFiles/tsfiles-", result.stdout)
        self.assertIn("plan=allowed bin/kritawebpexport.dll", result.stdout)
        self.assertTrue((out / "payload.zip").is_file())

    def test_a_clean_tree_replaces_the_archive_plugins(self):
        out = self.root / "out"
        result = self.run_script(out)
        self.assertEqual(result.returncode, 0, result.stderr)
        payload = out / "payload"
        self.assertEqual(
            (payload / "lib/kritaplugins/libkritatools.dll").read_bytes(), TOOLS
        )
        self.assertEqual(
            (payload / "lib/kritaplugins/kritadefaulttools.dll").read_bytes(),
            DEFAULT_TOOLS,
        )
        self.assertTrue(
            (payload / "share/krita/predictor/motion_predictor_model.tflite").is_file()
        )
        self.assertEqual(
            (
                payload / "share/krita/predictor/motion_predictor_model.tflite"
            ).read_bytes(),
            PREDICTOR_MODEL,
        )
        self.assertTrue(
            (payload / "share/krita/predictor/AOSP-NOTICE.txt").is_file()
        )
        self.assertEqual(
            (payload / "share/krita/predictor/AOSP-NOTICE.txt").read_bytes(),
            AOSP_NOTICE,
        )
        self.assertIn("plan=no work to do", result.stdout)
        self.assertTrue((out / "payload.zip").is_file())


if __name__ == "__main__":
    unittest.main()
