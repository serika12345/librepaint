#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Break the reference application's pen input-to-display delay into intervals.

The runs come from scripts/perf/ipad-pen/run-ipad.sh with PenReference (or
another application that writes ref_commit rows) as the measured application.
A run directory holds probe.csv, inject.csv, capture.csv and the two
clock-*.json calibrations.

PenReference writes two kinds of probe rows:

    ios_pencil_sample  x/y = the touch in window points, extra = UITouch.timestamp
                       in microseconds of the iOS uptime
    ref_commit         the time the application handed a frame to the system,
                       on the same uptime clock

The capture analyzer gives, for every captured ink frame, the time the pen was
at the displayed position (input) and the captured frame's time (display),
both on the Mac clock. The commit that produced the frame follows the input
and precedes the display, as in ipad_breakdown.py. Input -> commit is the part
inside the application; commit -> display is the wait for the display and the
capture.

pencilkit has no commit time, so its input -> commit and commit -> display are
reported as 記録なし (not recorded).

Every display time is a captured frame of a 60 Hz capture, so it is up to
16.7 ms after the frame it shows; the capture interval section reports that
quantization.

Usage: ipad_reference.py [--json OUT] RUN_DIR [RUN_DIR ...]
"""

import argparse
import bisect
import json
import os
import statistics
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "pen-latency"))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyze  # noqa: E402
import capture_analyze  # noqa: E402
from ipad_breakdown import (describe_ms, format_ms_table, load_calibration,  # noqa: E402
                            merge_ms, offset_at)

POINTS = ("input", "commit", "display")


def ios_to_mac(time_ns, calibration):
    return int(time_ns) + offset_at(calibration, int(time_ns) / 1e9)


def run_breakdown(directory):
    probe = os.path.join(directory, "probe.csv")
    if not os.path.exists(probe):
        raise SystemExit("%s: probe.csv is required" % directory)
    frequency, events = analyze.load_probe(probe)
    calibration = load_calibration(directory)
    if calibration is None:
        raise SystemExit("%s: clock-*.json is required" % directory)
    commits = sorted(ios_to_mac(entry[0], calibration)
                     for entry in events.get("ref_commit", []))
    modes = [int(entry[3]) for entry in events.get("ref_mode", [])]
    frame_times, _, _, samples = capture_analyze.frame_samples(directory)

    values = {"input_to_display": [], "input_to_commit": [], "commit_to_display": []}
    for sample in samples:
        display_ns, input_ns = sample[1], sample[2]
        values["input_to_display"].append((display_ns - input_ns) / 1e6)
        index = bisect.bisect_left(commits, input_ns)
        if index < len(commits) and commits[index] <= display_ns:
            commit_ns = commits[index]
            values["input_to_commit"].append((commit_ns - input_ns) / 1e6)
            values["commit_to_display"].append((display_ns - commit_ns) / 1e6)

    capture_intervals = [(end - start) / 1e6
                         for start, end in zip(frame_times, frame_times[1:])]
    return {
        "directory": directory,
        "name": os.path.basename(os.path.normpath(directory)),
        "frequency": frequency,
        "samples": len(samples),
        "commits": len(commits),
        "mode": modes[-1] if modes else None,
        "clock": {
            "offset_t0_s": calibration[0],
            "offset_ns": calibration[1],
            "slope_ns_per_s": calibration[2],
        },
        "metrics": {key: describe_ms(value) for key, value in values.items()},
        "capture_interval": describe_ms(capture_intervals),
    }


def format_report(runs):
    lines = []
    for number, run in enumerate(runs, 1):
        metrics = run["metrics"]
        lines.append("run %d %s mode %s samples %d commits %d" % (
            number, run["name"], run["mode"], run["samples"], run["commits"]))
        lines.append("  clock offset %.3f s slope %.1f ns/s" % (
            run["clock"]["offset_ns"] / 1e9, run["clock"]["slope_ns_per_s"]))
        for key in ("input_to_display", "input_to_commit", "commit_to_display"):
            entry = metrics[key]
            lines.append("  %-18s n=%d p50=%s p95=%s" % (
                key, entry["n"],
                "-" if entry["median_ms"] is None else "%.2f" % entry["median_ms"],
                "-" if entry["p95_ms"] is None else "%.2f" % entry["p95_ms"]))
    lines.append("")
    lines.extend(format_ms_table("interval", merge_ms(
        [run["metrics"] for run in runs]), runs))
    lines.append("")
    lines.extend(format_ms_table("capture", merge_ms(
        [{"capture_interval": run["capture_interval"]} for run in runs]), runs))
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--json", help="write the per-run results and the summary here")
    parser.add_argument("runs", nargs="+", help="run directories holding probe.csv")
    args = parser.parse_args(argv)
    runs = [run_breakdown(directory) for directory in args.runs]
    summary = {
        "runs": runs,
        "intervals": merge_ms([run["metrics"] for run in runs]),
        "capture": merge_ms([{"capture_interval": run["capture_interval"]}
                             for run in runs]),
    }
    if args.json:
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump(summary, handle, indent=1, ensure_ascii=False)
            handle.write("\n")
    print(format_report(runs))
    return 0


if __name__ == "__main__":
    sys.exit(main())
