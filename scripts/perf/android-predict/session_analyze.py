#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Report session lag alongside pen speed, pressure and tilt.

The lag part calls lag_over_stroke.py so both the drawn point metric and the
andlag1 metric are reported per stroke and per one-second bin. The pen part
reads the getevent -lt recording of the session and puts the median speed,
pressure and tilt of the same one-second bins next to those latency bins.

Usage:
  session_analyze.py SESSION_DIR [--getevent FILE] [--device NAME_OR_PATH]
                     [--panel FILE] [--register-from PLAN] [--json OUT]
  session_analyze.py --app-state SESSION_DIR [--pen-device-id ID]
                     [--preset NAME]
"""

import argparse
import collections
import json
import math
import os
import statistics
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import analyze_latency  # noqa: E402
import getevent_to_plan  # noqa: E402
import lag_over_stroke  # noqa: E402

BTN_TOUCH = getevent_to_plan.BTN_TOUCH
MATCH_TOLERANCE_NS = 200 * 1_000_000


def display_size(run, panel):
    display = run["meta"].get("display", "")
    try:
        width, height = (int(value) for value in display.lower().split("x"))
        if width > 0 and height > 0:
            return width, height
    except ValueError:
        pass
    return panel["width"], panel["height"]


def contact_intervals(events):
    """Return [(start_ns, end_ns)] of BTN_TOUCH contact from pen events."""
    intervals = []
    start = None
    last_ns = None
    for event in events:
        time_ns = int(event.time * 1_000_000_000)
        last_ns = time_ns
        if event.type_code != getevent_to_plan.EV_KEY:
            continue
        if event.code != BTN_TOUCH:
            continue
        if event.value and start is None:
            start = time_ns
        elif not event.value and start is not None:
            intervals.append((start, time_ns))
            start = None
    if start is not None and last_ns is not None:
        intervals.append((start, last_ns + 1_000_000_000))
    return intervals


def match_intervals(spans, intervals, tolerance_ns=MATCH_TOLERANCE_NS):
    """Return one interval per latency stroke by nearest start time."""
    matched = []
    used = set()
    for span in spans:
        best_index = None
        best_distance = None
        for index, interval in enumerate(intervals):
            if index in used:
                continue
            distance = abs(interval[0] - span[0])
            if best_distance is None or distance < best_distance:
                best_index = index
                best_distance = distance
        if best_index is not None and best_distance <= tolerance_ns:
            used.add(best_index)
            matched.append(intervals[best_index])
        else:
            matched.append(None)
    return matched


def pen_frames(events):
    """Return state snapshots of SYN_REPORT frames with x and y."""
    snapshots = []
    state = {"x": None, "y": None, "pressure": None,
             "tilt_x": None, "tilt_y": None}
    for group_time, group in getevent_to_plan.group_events(events):
        for event in group:
            if event.type_code != getevent_to_plan.EV_ABS:
                continue
            if event.code == 0x0:
                state["x"] = event.value
            elif event.code == 0x1:
                state["y"] = event.value
            elif event.code == 0x18:
                state["pressure"] = event.value
            elif event.code == 0x1a:
                state["tilt_x"] = event.value
            elif event.code == 0x1b:
                state["tilt_y"] = event.value
        if state["x"] is None or state["y"] is None:
            continue
        snapshots.append({
            "time_ns": int(group_time * 1_000_000_000),
            "x": state["x"],
            "y": state["y"],
            "pressure": state["pressure"],
            "tilt_x": state["tilt_x"],
            "tilt_y": state["tilt_y"],
        })
    return snapshots


def raw_to_pixels(x, y, display, axes=None):
    if axes is None:
        axes = getevent_to_plan.PEN_AXES
    width, height = display
    x_min, x_max = axes[0x0]
    y_min, y_max = axes[0x1]
    x_px = (x - x_min) * width / float(x_max - x_min)
    y_px = (y - y_min) * height / float(y_max - y_min)
    return x_px, y_px


def pen_bins(snapshots, interval, span_start_ns, display, axes=None):
    """Return the per-second pen speed, pressure and tilt of one stroke."""
    if interval is None:
        return []
    start_ns, end_ns = interval
    samples = [snapshot for snapshot in snapshots
               if start_ns <= snapshot["time_ns"] < end_ns]
    bins = collections.defaultdict(lambda: {
        "pressures": [], "tilt_x": [], "tilt_y": [], "speeds": []})
    previous = None
    for snapshot in samples:
        second = int(math.floor(
            max(0.0, (snapshot["time_ns"] - span_start_ns) / 1e9)))
        entry = bins[second]
        if snapshot["pressure"] is not None:
            entry["pressures"].append(snapshot["pressure"])
        if snapshot["tilt_x"] is not None:
            entry["tilt_x"].append(snapshot["tilt_x"])
        if snapshot["tilt_y"] is not None:
            entry["tilt_y"].append(snapshot["tilt_y"])
        if previous is not None:
            dt_ms = (snapshot["time_ns"] - previous["time_ns"]) / 1e6
            if dt_ms > 0:
                x0, y0 = raw_to_pixels(
                    previous["x"], previous["y"], display, axes)
                x1, y1 = raw_to_pixels(
                    snapshot["x"], snapshot["y"], display, axes)
                distance = math.hypot(x1 - x0, y1 - y0)
                entry["speeds"].append(distance / dt_ms)
        previous = snapshot
    described = []
    for second in sorted(bins):
        entry = bins[second]
        described.append({
            "second": second,
            "n": len(entry["pressures"]),
            "speed_n": len(entry["speeds"]),
            "speed_px_per_ms": (statistics.median(entry["speeds"])
                                if entry["speeds"] else None),
            "pressure": (statistics.median(entry["pressures"])
                         if entry["pressures"] else None),
            "tilt_x": (statistics.median(entry["tilt_x"])
                       if entry["tilt_x"] else None),
            "tilt_y": (statistics.median(entry["tilt_y"])
                       if entry["tilt_y"] else None),
        })
    return described


def analyze_session(session_dir, getevent_path=None, device="sec_e-pen",
                    panel_path=None, register_from=None):
    if getevent_path is None:
        candidate = os.path.join(session_dir, "getevent.txt")
        if os.path.exists(candidate):
            getevent_path = candidate
    run = lag_over_stroke.load_run(session_dir)
    panel = lag_over_stroke.load_panel(run, panel_path)
    result = lag_over_stroke.report(run, panel)
    spans = analyze_latency.contact_spans(run["events"])
    display = display_size(run, panel)
    axes = getevent_to_plan.PEN_AXES
    if register_from is not None:
        register = getevent_to_plan.register_from_plan(register_from)
        axes = getevent_to_plan.axes_from_register(register)

    pen = {"getevent": getevent_path, "device": device,
           "register_from": register_from,
           "strokes": len(spans), "matched_strokes": 0, "error": None}
    matched = [None] * len(spans)
    if getevent_path is not None and os.path.exists(getevent_path):
        try:
            with open(getevent_path, encoding="utf-8") as handle:
                text = handle.read()
            events = getevent_to_plan.extract_device_events(text, device)
            intervals = contact_intervals(events)
            matched = match_intervals(spans, intervals)
            snapshots = pen_frames(events)
            pen["matched_strokes"] = sum(1 for item in matched if item)
        except ValueError as error:
            pen["error"] = str(error)
            snapshots = []
    else:
        pen["error"] = "getevent recording is not present"

    for index in range(len(result["strokes"])):
        bins = pen_bins(snapshots, matched[index], spans[index][0], display,
                        axes) if matched[index] is not None else []
        result["strokes"][index]["pen_bins"] = bins
        result["drawn_strokes"][index]["pen_bins"] = bins
    result["pen"] = pen
    result["pen_display"] = "%dx%d" % display
    return result


def value_or_dash(value, digits=3):
    return "-" if value is None else ("%." + str(digits) + "f") % value


def print_report(result):
    print("run: %s" % result["run"])
    print("normal present row: %s" % result["normal_present_row"])
    pen = result["pen"]
    print("getevent: %s device=%s register_from=%s matched_strokes=%d/%d "
          "error=%s" % (
              pen["getevent"] or "-", pen["device"],
              pen.get("register_from") or "sec_e-pen",
              pen["matched_strokes"], pen["strokes"],
              pen["error"] or "-"))
    for index, stroke in enumerate(result["strokes"]):
        drawn = result["drawn_strokes"][index]
        for label, entry in (("stroke %d" % stroke["stroke"], stroke),
                             ("stroke %d drawn" % drawn["stroke"], drawn)):
            print("%s: samples=%d duration=%.2fs slope=%s ms/s "
                  "first2=%s last2=%s diff=%s last_input_to_update=%s ms" % (
                      label, entry["n"], entry["duration_s"],
                      value_or_dash(entry["slope_ms_per_s"]),
                      value_or_dash(entry["first2_median_ms"]),
                      value_or_dash(entry["last2_median_ms"]),
                      value_or_dash(entry["last2_minus_first2_ms"]),
                      value_or_dash(
                          entry["last_input_to_last_update_ms"])))
        old_bins = {bin_entry["second"]: bin_entry
                    for bin_entry in stroke["bins"]}
        drawn_bins = {bin_entry["second"]: bin_entry
                      for bin_entry in drawn["bins"]}
        pen_bins_by_second = {bin_entry["second"]: bin_entry
                              for bin_entry in stroke.get("pen_bins", [])}
        seconds = sorted(set(old_bins) | set(drawn_bins)
                         | set(pen_bins_by_second))
        print("  second old_n old_p50 old_p95 drawn_n drawn_p50 drawn_p95 "
              "pen_n speed_px_per_ms pressure tilt_x tilt_y")
        for second in seconds:
            old = old_bins.get(second)
            new = drawn_bins.get(second)
            values = pen_bins_by_second.get(second)
            print("  %6d %5s %7s %7s %7s %9s %9s %5s %15s %8s %6s %6s" % (
                second,
                old["n"] if old else "-",
                value_or_dash(old["p50"]) if old else "-",
                value_or_dash(old["p95"]) if old else "-",
                new["n"] if new else "-",
                value_or_dash(new["p50"]) if new else "-",
                value_or_dash(new["p95"]) if new else "-",
                values["n"] if values else "-",
                value_or_dash(values["speed_px_per_ms"])
                if values else "-",
                value_or_dash(values["pressure"], 1) if values else "-",
                value_or_dash(values["tilt_x"], 1) if values else "-",
                value_or_dash(values["tilt_y"], 1) if values else "-"))


def png_size(path):
    try:
        with open(path, "rb") as handle:
            header = handle.read(24)
        if header[:8] != b"\x89PNG\r\n\x1a\n" or header[12:16] != b"IHDR":
            return None
        width, height = struct.unpack(">II", header[16:24])
        return "%dx%d" % (width, height)
    except OSError:
        return None


def read_kritarc(path):
    values = {}
    try:
        with open(path, encoding="utf-8", errors="replace") as handle:
            for line in handle:
                line = line.rstrip("\r\n")
                if line.startswith("["):
                    break
                if "=" in line:
                    key, value = line.split("=", 1)
                    values[key] = value
    except OSError:
        return values
    return values


def app_state(session_dir, pen_device_id=None, preset=None):
    values = read_kritarc(os.path.join(session_dir, "kritarc.txt"))
    kritarc_path = os.path.join(session_dir, "kritarc.txt")
    preset_from_kritarc = None
    if pen_device_id is not None:
        preset_from_kritarc = values.get("LastPreset_%s" % pen_device_id)
    last_presets = sorted(
        (key, value) for key, value in values.items()
        if key.startswith("LastPreset_"))
    document_size = png_size(os.path.join(session_dir, "canvas.png"))
    return {
        "kritarc_file": kritarc_path,
        "kritarc_present": os.path.exists(kritarc_path),
        "brush_preset": preset_from_kritarc or "読めない",
        "brush_preset_argument": preset or "なし",
        "brush_preset_key": ("LastPreset_%s" % pen_device_id
                             if pen_device_id is not None else "なし"),
        "last_presets": last_presets,
        "brush_size": "読めない",
        "brush_size_reason": "kritarc に項目がない",
        "document_size": document_size or "読めない",
        "document_size_source": "start が開いた canvas.png の大きさ",
        "zoom": "読めない",
        "zoom_reason": "kritarc に項目がない",
    }


def write_app_state(path, state):
    lines = []
    for key, value in state.items():
        if key == "last_presets":
            continue
        lines.append("%s=%s" % (key, value))
    lines.append("kritarc_last_presets=%s" % (
        ";".join("%s=%s" % item for item in state["last_presets"]) or "なし"))
    with open(path, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("session_dir", nargs="?")
    parser.add_argument("--getevent")
    parser.add_argument("--device", default="sec_e-pen")
    parser.add_argument("--panel")
    parser.add_argument("--register-from",
                        help="plan file whose register axes map coordinates")
    parser.add_argument("--json")
    parser.add_argument("--app-state", action="store_true")
    parser.add_argument("--pen-device-id")
    parser.add_argument("--preset")
    args = parser.parse_args(argv[1:])

    if args.app_state:
        if not args.session_dir:
            print("error: --app-state needs SESSION_DIR", file=sys.stderr)
            return 2
        state = app_state(args.session_dir, args.pen_device_id, args.preset)
        write_app_state(os.path.join(args.session_dir, "app-state.txt"), state)
        for key, value in state.items():
            if key != "last_presets":
                print("%s=%s" % (key, value))
        return 0

    if not args.session_dir:
        print("error: SESSION_DIR is required", file=sys.stderr)
        return 2
    try:
        result = analyze_session(args.session_dir, args.getevent,
                                 args.device, args.panel,
                                 args.register_from)
    except (OSError, ValueError) as error:
        print("error: %s" % error, file=sys.stderr)
        return 1
    print_report(result)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump(result, handle, indent=2, sort_keys=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
