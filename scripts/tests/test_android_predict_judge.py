#!/usr/bin/env python3

# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

"""Contract of the Android stylus prediction check (scripts/perf/android-predict/judge.py).

The judge reads a latency record written by the app on the device. These cases
cover the two rules that need the pen-lift event and the availability of the
OS predictor:

- a prediction point after the time of the pen lift is an anomaly, even when
  the last clear before it had another reason;
- an availability mark recorded during a stroke, such as one from a finger
  DOWN, does not become the availability of the next pen stroke.

Each case builds a small record, runs the judge, and reads its output.
"""

from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = REPO_ROOT / "scripts/perf/android-predict/judge.py"

HEADER = "# frequency=1000000000\ntime,event,x,y,extra,thread"
ONE_MS = 1_000_000


def row(time: int, event: str, x: float = 0.0, y: float = 0.0,
        extra: int = 0, thread: int = 1) -> str:
    return f"{time},{event},{x:.2f},{y:.2f},{extra},{thread}"


def stroke(time: int, *, source: int, availability: int | None,
           point_after_up: bool = False) -> tuple[list[str], int]:
    """A stroke with five moves, one prediction point, a pen lift and a clear."""
    lines: list[str] = []
    if availability is not None:
        lines.append(row(time, "prediction_os_available", extra=availability))
    time += ONE_MS
    lines.append(row(time, "prediction_source", extra=source))
    for key in range(5):
        time += ONE_MS
        lines.append(row(time, "prediction_update", extra=key))
    time += ONE_MS
    lines.append(row(time, "prediction_point", extra=1000))
    time += ONE_MS
    lines.append(row(time, "qt_event", x=4))
    if point_after_up:
        time += ONE_MS
        lines.append(row(time, "prediction_point", extra=1000))
    time += ONE_MS
    lines.append(row(time, "prediction_clear", extra=1))
    return lines, time


def write_record(path: Path, lines: list[str]) -> None:
    path.write_text("\n".join([HEADER, *lines]) + "\n", encoding="utf-8")


class AndroidPredictJudgeTest(unittest.TestCase):
    def run_judge(self, record: Path, *arguments: str) -> subprocess.CompletedProcess[str]:
        logcat = record.with_suffix(".logcat")
        logcat.write_text("", encoding="utf-8")
        return subprocess.run(
            [sys.executable, str(SCRIPT), str(record), str(logcat), *arguments],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )

    def test_a_point_after_the_pen_lift_is_an_anomaly(self):
        lines, _time = stroke(0, source=2, availability=0, point_after_up=True)
        with tempfile.TemporaryDirectory() as directory:
            record = Path(directory) / "latency.csv"
            write_record(record, lines)
            result = self.run_judge(
                record,
                "--api-level", "33",
                "--min-strokes", "1",
                "--min-updates", "1",
                "--min-fast-strokes", "1",
            )

        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("1 prediction points after the pen lift", result.stderr)

    def test_a_finger_availability_mark_does_not_reach_the_next_stroke(self):
        lines: list[str] = []
        time = 0
        lines.append(row(time, "prediction_os_available", extra=1))
        time += ONE_MS
        lines.append(row(time, "prediction_source", extra=4))
        for key in range(5):
            time += ONE_MS
            lines.append(row(time, "prediction_update", extra=key))
        time += ONE_MS
        lines.append(row(time, "prediction_point", extra=1000))
        # A finger DOWN during the pen stroke. It must not become the
        # availability of the next pen stroke.
        time += ONE_MS
        lines.append(row(time, "prediction_os_available", extra=0))
        time += ONE_MS
        lines.append(row(time, "qt_event", x=4))
        time += ONE_MS
        lines.append(row(time, "prediction_clear", extra=1))

        # The next pen stroke starts without its own availability mark.
        second, _time = stroke(time, source=2, availability=None)
        with tempfile.TemporaryDirectory() as directory:
            record = Path(directory) / "latency.csv"
            write_record(record, lines + second)
            result = self.run_judge(
                record,
                "--api-level", "34",
                "--min-strokes", "2",
                "--min-updates", "2",
                "--min-fast-strokes", "2",
            )

        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn(
            "stroke 2: no prediction_os_available mark", result.stderr
        )
        self.assertIn("stroke=2 source=2 availability=None", result.stdout)


if __name__ == "__main__":
    unittest.main()
