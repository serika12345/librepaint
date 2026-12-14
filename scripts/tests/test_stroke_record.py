#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Contract of the stroke record summary (scripts/perf/strokes/stroke_record.py).

The cases build small records that hold the same JSON as the application
writes, run the summary, and read the tables. One stroke with a corner and a
stop checks the values; the other cases check the rejections of the format
that ``fromJson`` rejects.
"""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = REPO_ROOT / "scripts/perf/strokes/stroke_record.py"

COLUMNS = [
    "event_ms",
    "mono_ns",
    "kind",
    "x",
    "y",
    "pressure",
    "x_tilt",
    "y_tilt",
    "rotation",
    "tangential",
    "buttons",
    "pointer_type",
    "device_type",
]
KINDS = [
    "tablet_press",
    "tablet_move",
    "tablet_release",
    "tablet_enter",
    "tablet_leave",
    "mouse_press",
    "mouse_move",
    "mouse_release",
]


def row(event_ms, mono_ns, kind, x, y, pressure, buttons=1):
    return [event_ms, mono_ns, kind, x, y, pressure, 0, 0, 0, 0, buttons, 0, 0]


def record(rows, **overrides):
    document = {
        "format": "librepaint-stroke-record",
        "version": 1,
        "recorded_at": "2026-12-14T00:00:00.000Z",
        "source": {
            "os": "macOS",
            "commit": "741cb93",
            "view_width": 1000,
            "view_height": 800,
            "device_pixel_ratio": 2,
            "zoom": 1,
            "brush_size": 20,
        },
        "columns": list(COLUMNS),
        "rows": rows,
    }
    document.update(overrides)
    return document


# One stroke: right 20 px, then down 20 px, then a stop of 70 ms before the
# release. The corner turns 90 degrees and the last segment is a stop.
ONE_STROKE = [
    row(0, 1_000_000_000, "tablet_press", 0, 0, 0.4),
    row(10, 1_010_000_000, "tablet_move", 10, 0, 0.5),
    row(20, 1_020_000_000, "tablet_move", 20, 0, 0.6),
    row(30, 1_030_000_000, "tablet_move", 20, 20, 0.5),
    row(100, 1_100_000_000, "tablet_release", 20, 20, 0.2),
]


class StrokeRecordSummaryTest(unittest.TestCase):
    def run_summary(self, document):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "record.json"
            path.write_text(json.dumps(document), encoding="utf-8")
            return self.run_path(path)

    def run_path(self, path):
        return subprocess.run(
            [sys.executable, "-I", str(SCRIPT), "summary", str(path)],
            capture_output=True,
            text=True,
            check=False,
        )

    def parse_table(self, text, heading):
        part = text.split(f"## {heading}", 1)[1]
        part = part.split("\n## ", 1)[0]
        values = {}
        for line in part.splitlines():
            line = line.strip()
            if not line.startswith("|"):
                continue
            cells = [cell.strip() for cell in line.strip("|").split("|")]
            if len(cells) != 2:
                continue
            if cells[0] in ("item", "kind", "---"):
                continue
            values[cells[0]] = cells[1]
        return values

    def test_counts_every_kind(self):
        result = self.run_summary(record(ONE_STROKE))
        self.assertEqual(result.returncode, 0, result.stderr)
        counts = self.parse_table(result.stdout, "samples")
        self.assertEqual(set(counts), set(KINDS))
        self.assertEqual(counts["tablet_press"], "1")
        self.assertEqual(counts["tablet_move"], "3")
        self.assertEqual(counts["tablet_release"], "1")
        self.assertEqual(counts["tablet_enter"], "0")
        self.assertEqual(counts["mouse_move"], "0")

    def test_reports_the_pressed_interval(self):
        result = self.run_summary(record(ONE_STROKE))
        self.assertEqual(result.returncode, 0, result.stderr)
        metrics = self.parse_table(result.stdout, "pressed intervals")

        self.assertEqual(metrics["pressed_intervals"], "1")
        self.assertAlmostEqual(float(metrics["duration_median_ms"]), 100.0)
        self.assertAlmostEqual(float(metrics["duration_max_ms"]), 100.0)
        for clock in ("event_ms", "mono_ns"):
            self.assertAlmostEqual(float(metrics[f"{clock}_interval_median_ms"]), 10.0)
            self.assertAlmostEqual(float(metrics[f"{clock}_interval_p95_ms"]), 70.0)
            self.assertAlmostEqual(float(metrics[f"{clock}_interval_max_ms"]), 70.0)

    def test_reports_the_movement(self):
        result = self.run_summary(record(ONE_STROKE))
        self.assertEqual(result.returncode, 0, result.stderr)
        metrics = self.parse_table(result.stdout, "pressed intervals")

        self.assertAlmostEqual(float(metrics["movement_px"]), 40.0)
        self.assertAlmostEqual(float(metrics["bounds_x_min"]), 0.0)
        self.assertAlmostEqual(float(metrics["bounds_y_min"]), 0.0)
        self.assertAlmostEqual(float(metrics["bounds_width"]), 20.0)
        self.assertAlmostEqual(float(metrics["bounds_height"]), 20.0)
        # 20 px in 10 ms is the fastest segment.
        self.assertAlmostEqual(float(metrics["max_speed_px_s"]), 2000.0)
        self.assertAlmostEqual(float(metrics["pressure_min"]), 0.2)
        self.assertAlmostEqual(float(metrics["pressure_max"]), 0.6)

    def test_counts_the_corner_and_the_stop(self):
        result = self.run_summary(record(ONE_STROKE))
        self.assertEqual(result.returncode, 0, result.stderr)
        metrics = self.parse_table(result.stdout, "pressed intervals")

        self.assertEqual(metrics["direction_changes_gt_60deg"], "1")
        self.assertEqual(metrics["stops_ge_50ms"], "1")

    def test_summarizes_an_empty_record(self):
        result = self.run_summary(record([]))
        self.assertEqual(result.returncode, 0, result.stderr)
        counts = self.parse_table(result.stdout, "samples")
        metrics = self.parse_table(result.stdout, "pressed intervals")
        self.assertEqual(set(counts.values()), {"0"})
        self.assertEqual(metrics["pressed_intervals"], "0")
        self.assertEqual(metrics["movement_px"], "-")

    def test_rejects_a_foreign_format(self):
        result = self.run_summary(record(ONE_STROKE, format="other"))
        self.assertEqual(result.returncode, 1)
        self.assertIn("format is not librepaint-stroke-record", result.stderr)

    def test_rejects_another_version(self):
        result = self.run_summary(record(ONE_STROKE, version=2))
        self.assertEqual(result.returncode, 1)
        self.assertIn("version is not 1", result.stderr)

    def test_rejects_other_columns(self):
        columns = list(COLUMNS)
        columns[0], columns[1] = columns[1], columns[0]
        result = self.run_summary(record(ONE_STROKE, columns=columns))
        self.assertEqual(result.returncode, 1)
        self.assertIn("columns do not match", result.stderr)

    def test_rejects_a_short_row(self):
        result = self.run_summary(record([ONE_STROKE[0][:-1]]))
        self.assertEqual(result.returncode, 1)
        self.assertIn("row 0 has 12 columns", result.stderr)

    def test_rejects_a_broken_json(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "record.json"
            path.write_text("{", encoding="utf-8")
            result = self.run_path(path)
        self.assertEqual(result.returncode, 1)
        self.assertIn("json parse error", result.stderr)


if __name__ == "__main__":
    unittest.main()
