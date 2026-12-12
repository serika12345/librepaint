#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Break the reference application's pen input-to-display delay into intervals.

The runs come from scripts/perf/ipad-pen/run-ipad.sh with the probe
application in reference mode (local.librepaint.pencilprobe with
-reference <mode>) as the measured application, one invocation per mode. A
run directory holds probe.csv, inject.csv, capture.csv and the two
clock-*.json calibrations.

PenReference writes two kinds of probe rows:

    ios_pencil_sample  x/y = the touch in window points, extra = UITouch.timestamp
                       in microseconds of the iOS uptime
    ref_commit         the time the application handed a frame to the system,
                       on the same uptime clock

The capture analyzer gives, for every captured ink frame, the time the pen was
at the displayed position (input) and the captured frame's time (display),
both on the Mac clock. The commit is the first one after the application
recorded the input, and it precedes the display. Input -> commit is the part
inside the application; commit -> display is the wait for the display and the
capture. A frame whose first commit after the recorded input is later than the
display is left out, which keeps the frames that show predicted ink committed
before that input arrived out of the two intervals.

The probe rows also give input -> app: the touch timestamp to the row the
application wrote, for the newest touch of each dispatch. This is the part
before the application draws.

pencilkit has no commit time, so its input -> commit and commit -> display are
reported as 記録なし (not recorded).

Every display time is a captured frame of a 60 Hz capture, so it is up to
16.7 ms after the frame it shows; the capture interval section reports that
quantization.

The ref_mode row holds the code of the drawing path (ReferenceMode.code in
PenReference.swift); report names it with MODE_NAMES.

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

# The names of the drawing paths, keyed by the code in the ref_mode rows.
MODE_NAMES = {
    0: "metal-immediate",
    1: "metal-displaylink",
    2: "metal-predicted",
    3: "pencilkit",
    4: "metal-lowlatency",
    5: "metal-immediate-present",
}


def mode_name(code):
    """The drawing path name for a ref_mode code, or the number when unknown."""
    return MODE_NAMES.get(code, str(code))

# The rows of one touch event are written within a few microseconds of each
# other; touches that arrive in one dispatch are this close.
DISPATCH_GROUP_NS = 200_000


def ios_to_mac(time_ns, calibration):
    return int(time_ns) + offset_at(calibration, int(time_ns) / 1e9)


def dispatch_ms(events):
    """Touch timestamp to the probe row, for the newest touch of each event.

    Coalesced touches carry older timestamps than the event that delivers
    them; the newest touch is the one the app received at the dispatch, so its
    difference is the delivery time of the input. LibrePaint writes the rows
    from its Qt event, the reference from its touch callback, so both are the
    time the application learns of the touch.
    """
    rows = events.get("ios_pencil_sample", [])
    groups = []
    for entry in rows:
        if groups and entry[0] - groups[-1][-1][0] <= DISPATCH_GROUP_NS:
            groups[-1].append(entry)
        else:
            groups.append([entry])
    return [(group[-1][0] - group[-1][3] * 1000) / 1e6 for group in groups]


def input_records(events, calibration):
    """The time the application recorded each touch, keyed by the touch time.

    A later event can report an older touch again, so the earliest row that
    carries a touch is the dispatch that delivered it. The capture samples
    give the time the pen was at the shown position, which falls between two
    touches; the latest touch at or before that time is the input the
    application had drawn from.
    """
    records = {}
    for entry in events.get("ios_pencil_sample", []):
        touch_ns = ios_to_mac(entry[3] * 1000, calibration)
        row_ns = ios_to_mac(entry[0], calibration)
        if touch_ns not in records or row_ns < records[touch_ns]:
            records[touch_ns] = row_ns
    return records


def commit_after_input(commits, touch_times, record_times, input_ns):
    """The first commit after the application recorded the input, or None."""
    index = bisect.bisect_right(touch_times, input_ns)
    if index == 0:
        return None
    commit_index = bisect.bisect_right(commits, record_times[index - 1])
    if commit_index == len(commits):
        return None
    return commits[commit_index]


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
    records = input_records(events, calibration)
    touch_times = sorted(records)
    record_times = [records[touch] for touch in touch_times]
    frame_times, _, _, samples = capture_analyze.frame_samples(directory)

    values = {"input_to_display": [], "input_to_commit": [], "commit_to_display": []}
    for sample in samples:
        display_ns, input_ns = sample[1], sample[2]
        values["input_to_display"].append((display_ns - input_ns) / 1e6)
        commit_ns = commit_after_input(commits, touch_times, record_times, input_ns)
        if commit_ns is not None and commit_ns <= display_ns:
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
        "dispatch": describe_ms(dispatch_ms(events)),
        "capture_interval": describe_ms(capture_intervals),
    }


def format_report(runs):
    lines = []
    for number, run in enumerate(runs, 1):
        metrics = run["metrics"]
        lines.append("run %d %s mode %s samples %d commits %d" % (
            number, run["name"], mode_name(run["mode"]), run["samples"], run["commits"]))
        lines.append("  clock offset %.3f s slope %.1f ns/s" % (
            run["clock"]["offset_ns"] / 1e9, run["clock"]["slope_ns_per_s"]))
        for key in ("input_to_display", "input_to_commit", "commit_to_display"):
            entry = metrics[key]
            lines.append("  %-18s n=%d p50=%s p95=%s" % (
                key, entry["n"],
                "-" if entry["median_ms"] is None else "%.2f" % entry["median_ms"],
                "-" if entry["p95_ms"] is None else "%.2f" % entry["p95_ms"]))
        entry = run["dispatch"]
        lines.append("  %-18s n=%d p50=%s p95=%s" % (
            "input_to_app", entry["n"],
            "-" if entry["median_ms"] is None else "%.2f" % entry["median_ms"],
            "-" if entry["p95_ms"] is None else "%.2f" % entry["p95_ms"]))
    lines.append("")
    lines.extend(format_ms_table("interval", merge_ms(
        [run["metrics"] for run in runs]), runs))
    lines.append("")
    lines.extend(format_ms_table("dispatch", merge_ms(
        [{"input_to_app": run["dispatch"]} for run in runs]), runs))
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
        "dispatch": merge_ms([{"input_to_app": run["dispatch"]}
                              for run in runs]),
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
