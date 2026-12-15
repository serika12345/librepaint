#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/kritarc_preset.py."""

import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
SCRIPT = os.path.join(ANDROID_PREDICT, "kritarc_preset.py")
sys.path.insert(0, ANDROID_PREDICT)
import kritarc_preset  # noqa: E402


KRITARC = """canvasState=OPENGL_SUCCESS
LastPreset_131=b) Basic-5 Size Opacity
LastEraser_131=erase_soft
[KisResourceItemChooser_paintoppresets]
folder=brushes
[MainWindow]
State=abc
"""


class KritarcPresetTest(unittest.TestCase):
    def test_existing_last_preset_keys_get_the_preset(self):
        result, changed = kritarc_preset.update_preset(
            KRITARC, "c) Pencil-5 Tilted")
        self.assertEqual(changed, 1)
        self.assertIn("LastPreset_131=c) Pencil-5 Tilted\n", result)
        self.assertIn("LastEraser_131=erase_soft\n", result)
        self.assertIn('canvasState=OPENGL_SUCCESS\n', result)

    def test_all_last_preset_keys_are_updated(self):
        text = KRITARC + "LastPreset_132=other\n"
        result, changed = kritarc_preset.update_preset(text, "c) Pencil-5 Tilted")
        self.assertEqual(changed, 2)
        self.assertIn("LastPreset_131=c) Pencil-5 Tilted\n", result)
        self.assertIn("LastPreset_132=c) Pencil-5 Tilted\n", result)

    def test_explicit_device_id_creates_a_root_key_before_sections(self):
        result, changed = kritarc_preset.update_preset(
            KRITARC, "c) Pencil-5 Tilted", "137")
        self.assertEqual(changed, 1)
        self.assertIn("LastPreset_137=c) Pencil-5 Tilted\n", result)
        self.assertLess(result.index("LastPreset_137="),
                        result.index("[KisResourceItemChooser_paintoppresets]"))
        self.assertIn("LastPreset_131=b) Basic-5 Size Opacity\n", result)

    def test_explicit_device_id_replaces_only_that_key(self):
        result, changed = kritarc_preset.update_preset(
            KRITARC, "c) Pencil-5 Tilted", "131")
        self.assertEqual(changed, 1)
        self.assertIn("LastPreset_131=c) Pencil-5 Tilted\n", result)
        self.assertNotIn("LastPreset_137=", result)

    def test_a_missing_key_without_an_id_writes_nothing(self):
        text = "canvasState=OPENGL_SUCCESS\n[MainWindow]\nState=abc\n"
        result, changed = kritarc_preset.update_preset(
            text, "c) Pencil-5 Tilted")
        self.assertEqual(changed, 0)
        self.assertEqual(result, text)

    def test_cli_writes_the_output_file(self):
        with tempfile.TemporaryDirectory() as directory:
            source = os.path.join(directory, "kritarc")
            dest = os.path.join(directory, "kritarc.new")
            with open(source, "w", encoding="utf-8") as handle:
                handle.write(KRITARC)
            completed = subprocess.run(
                [sys.executable, SCRIPT, source, dest, "--preset",
                 "c) Pencil-5 Tilted", "--id", "137"],
                check=True, capture_output=True, text=True)
            self.assertEqual(completed.stdout.strip(), "1")
            with open(dest, encoding="utf-8") as handle:
                content = handle.read()
            self.assertIn("LastPreset_137=c) Pencil-5 Tilted\n", content)
            self.assertIn("LastPreset_131=b) Basic-5 Size Opacity\n", content)


if __name__ == "__main__":
    unittest.main()
