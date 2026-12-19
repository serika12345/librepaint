#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Split the drawn point lag into its stages and count stroke activity.

The drawn point samples are the ones of lag_over_stroke.py: an input sample
whose point was drawn and whose frame reached the display scan. Each sample
is split at the job start and the stroke_drawn mark that belong to the input:

- input_to_takeout_ms: kernel input time to the stroke job taking the input
  on an updater thread (stroke_job_start),
- takeout_to_drawn_ms: stroke_job_start to stroke_drawn (the job finished
  painting the input's point),
- drawn_to_display_ms: stroke_drawn to the display scan (update_ns),
- total_ms: input_to_takeout_ms + takeout_to_drawn_ms + drawn_to_display_ms.

The samples are grouped by stroke and elapsed stroke time in bins of
--bin-ms (default 100 ms), and each bin reports the median and P95 of every
stage. A second part of the report groups, per stroke and elapsed bin, the
number of ink inputs, the number of drawn points and the duration of the
stroke job that painted each drawn point.

Usage:
  stroke_stages.py RUN_DIR [--panel FILE] [--bin-ms MS] [--json OUT]
"""

import argparse
import bisect
import collections
import json
import math
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import lag_over_stroke  # noqa: E402
import analyze  # noqa: E402
import analyze_latency  # noqa: E402

MS = 1_000_000
STAGES = (
    "input_to_takeout_ms",
    "takeout_to_drawn_ms",
    "drawn_to_display_ms",
    "total_ms",
)


def load_job_pairs(directory):
    """Return ({drawn_mark_time: (job_start, job_end)}, jobs by thread).

    stroke_job_start and stroke_job_end are written on the updater thread
    around every stroke job. Jobs on one thread run in order, so sorting the
    start and end marks per thread and zipping them pairs each job. The
    stroke_drawn mark of a painting job lies between that job's start and
    end; the map gives the job of every drawn point mark time.
    """
    starts = collections.defaultdict(list)
    ends = collections.defaultdict(list)
    drawn = []
    path = os.path.join(directory, "latency.csv")
    with open(path, encoding="utf-8-sig") as handle:
        for line in handle:
            if not line.strip() or line.startswith("#"):
                continue
            if line.startswith("time,event,"):
                continue
            if ("stroke_job_start" not in line
                    and "stroke_job_end" not in line
                    and "stroke_drawn" not in line):
                continue
            parts = line.rstrip("\r\n").split(",")
            if len(parts) < 6:
                continue
            try:
                time_ns = int(parts[0])
                thread = int(parts[5])
            except ValueError:
                continue
            event = parts[1]
            if event == "stroke_job_start":
                starts[thread].append(time_ns)
            elif event == "stroke_job_end":
                ends[thread].append(time_ns)
            elif event == "stroke_drawn":
                drawn.append((time_ns, thread))
    pairs = {}
    for thread, values in starts.items():
        start_values = sorted(values)
        end_values = sorted(ends.get(thread, []))
        pairs[thread] = list(zip(start_values, end_values))
    by_drawn = {}
    for time_ns, thread in drawn:
        job_list = pairs.get(thread, [])
        if not job_list:
            continue
        starts_on_thread = [job[0] for job in job_list]
        index = bisect.bisect_right(starts_on_thread, time_ns) - 1
        if (index >= 0 and job_list[index][0] <= time_ns
                <= job_list[index][1]):
            by_drawn[time_ns] = job_list[index]
    return by_drawn, pairs


def elapsed_bin(elapsed_s, bin_s):
    return int(math.floor(max(0.0, elapsed_s) / bin_s))


def describe(values):
    if not values:
        return {"n": 0, "p50": None, "p95": None}
    return {
        "n": len(values),
        "p50": statistics.median(values),
        "p95": analyze.percentile(values, 0.95),
    }


def stage_rows(drawn_samples, jobs_by_drawn):
    rows = []
    missing_job = 0
    for sample in drawn_samples:
        job = jobs_by_drawn.get(sample["drawn_time"])
        if job is None:
            missing_job += 1
            continue
        job_start, job_end = job
        input_ns = sample["input_ns"]
        drawn_time = sample["drawn_time"]
        update_ns = sample["update_ns"]
        rows.append({
            "stroke": sample["stroke"],
            "elapsed_s": sample["elapsed_s"],
            "input_to_takeout_ms": (job_start - input_ns) / MS,
            "takeout_to_drawn_ms": (drawn_time - job_start) / MS,
            "drawn_to_display_ms": (update_ns - drawn_time) / MS,
            "total_ms": (update_ns - input_ns) / MS,
            "job_start_ns": job_start,
            "job_end_ns": job_end,
        })
    return rows, missing_job


def bins_for_rows(rows, bin_s):
    grouped = collections.defaultdict(list)
    for row in rows:
        grouped[elapsed_bin(row["elapsed_s"], bin_s)].append(row)
    bins = []
    for key in sorted(grouped):
        entries = grouped[key]
        p50 = {}
        p95 = {}
        for stage in STAGES:
            values = [entry[stage] for entry in entries]
            p50[stage] = statistics.median(values)
            p95[stage] = analyze.percentile(values, 0.95)
        bins.append({
            "bin": key,
            "bin_start_s": key * bin_s,
            "bin_end_s": (key + 1) * bin_s,
            "n": len(entries),
            "p50": p50,
            "p95": p95,
        })
    return bins


def stage_report(rows, spans, bin_s):
    strokes = []
    for index in range(len(spans)):
        entries = [row for row in rows if row["stroke"] == index + 1]
        strokes.append({
            "stroke": index + 1,
            "n": len(entries),
            "bins": bins_for_rows(entries, bin_s),
        })
    overall = {}
    for stage in STAGES:
        overall[stage] = describe([row[stage] for row in rows])
    return {"strokes": strokes, "overall": overall}


def extract_stroke_activity(run, spans, jobs_by_drawn, bin_s):
    events = run["events"]
    inputs = events.get("android_ink_input", [])
    drawn_marks = events.get("stroke_drawn", [])
    # Assign every ink input to the stroke whose contact span contains its
    # delivery mark. A drawn point belongs to the stroke of the input whose
    # kernel time is in stroke_drawn's extra field.
    input_by_stroke = collections.defaultdict(list)
    kernel_to_stroke = {}
    for index, (start, end) in enumerate(spans):
        for entry in inputs:
            if start <= entry[0] < end:
                input_by_stroke[index].append(entry)
                kernel_to_stroke.setdefault(entry[3], index)
    strokes = []
    for index, (start, end) in enumerate(spans):
        stroke_inputs = input_by_stroke.get(index, [])
        stroke_drawn = []
        for entry in drawn_marks:
            owner = kernel_to_stroke.get(entry[3])
            if owner == index:
                stroke_drawn.append(entry)
        stroke_jobs = []
        for entry in stroke_drawn:
            job = jobs_by_drawn.get(entry[0])
            if job is not None:
                stroke_jobs.append((entry, job[1] - job[0]))
        input_bins = collections.Counter()
        drawn_bins = collections.Counter()
        job_values = collections.defaultdict(list)
        for entry in stroke_inputs:
            elapsed = (entry[3] - start) / 1e9
            input_bins[elapsed_bin(elapsed, bin_s)] += 1
        for entry, duration_ns in stroke_jobs:
            elapsed = (entry[0] - start) / 1e9
            key = elapsed_bin(elapsed, bin_s)
            drawn_bins[key] += 1
            job_values[key].append(duration_ns / MS)
        keys = sorted(set(input_bins) | set(drawn_bins))
        bins = []
        for key in keys:
            values = job_values.get(key, [])
            bins.append({
                "bin": key,
                "bin_start_s": key * bin_s,
                "bin_end_s": (key + 1) * bin_s,
                "inputs": input_bins.get(key, 0),
                "drawn": drawn_bins.get(key, 0),
                "job_ms_p50": statistics.median(values) if values else None,
                "job_ms_p95": analyze.percentile(values, 0.95) if values else None,
                "job_ms_max": max(values) if values else None,
            })
        strokes.append({
            "stroke": index + 1,
            "duration_s": (end - start) / 1e9,
            "inputs": len(stroke_inputs),
            "drawn": len(stroke_drawn),
            "bins": bins,
        })
    return {"strokes": strokes}


def analyze_run(directory, panel_path=None, bin_ms=100):
    run = lag_over_stroke.load_run(directory)
    panel = lag_over_stroke.load_panel(run, panel_path)
    _samples, drawn_samples, spans = lag_over_stroke.scan_samples(run, panel)
    jobs_by_drawn, _pairs = load_job_pairs(directory)
    rows, missing_job = stage_rows(drawn_samples, jobs_by_drawn)
    bin_s = bin_ms / 1000.0
    return {
        "run": run["name"],
        "bin_ms": bin_ms,
        "drawn_samples": len(drawn_samples),
        "missing_job": missing_job,
        "stages": stage_report(rows, spans, bin_s),
        "activity": extract_stroke_activity(
            run, spans, jobs_by_drawn, bin_s),
    }


def format_number(value):
    return "-" if value is None else "%.3f" % value


def print_report(result):
    print("run: %s bin_ms=%d drawn_samples=%d missing_job=%d" % (
        result["run"], result["bin_ms"], result["drawn_samples"],
        result["missing_job"]))
    print("overall:")
    for stage in STAGES:
        stats = result["stages"]["overall"][stage]
        print("  %-24s n=%d p50=%s p95=%s" % (
            stage, stats["n"], format_number(stats["p50"]),
            format_number(stats["p95"])))
    for stroke in result["stages"]["strokes"]:
        print("stroke %d stages: n=%d" % (stroke["stroke"], stroke["n"]))
        for entry in stroke["bins"]:
            print("  bin %s..%ss n=%d" % (
                format_number(entry["bin_start_s"]),
                format_number(entry["bin_end_s"]), entry["n"]))
            for stage in STAGES:
                print("    %-24s p50=%s p95=%s" % (
                    stage, format_number(entry["p50"][stage]),
                    format_number(entry["p95"][stage])))
    for stroke in result["activity"]["strokes"]:
        print("stroke %d activity: inputs=%d drawn=%d duration=%.2fs" % (
            stroke["stroke"], stroke["inputs"], stroke["drawn"],
            stroke["duration_s"]))
        for entry in stroke["bins"]:
            print("  bin %s..%ss inputs=%d drawn=%d job_p50=%s job_p95=%s job_max=%s" % (
                format_number(entry["bin_start_s"]),
                format_number(entry["bin_end_s"]), entry["inputs"],
                entry["drawn"], format_number(entry["job_ms_p50"]),
                format_number(entry["job_ms_p95"]),
                format_number(entry["job_ms_max"])))


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("path", help="run directory")
    parser.add_argument("--panel",
                        help="dumpsys SurfaceFlinger text of the app during a stroke")
    parser.add_argument("--bin-ms", type=int, default=100)
    parser.add_argument("--json")
    args = parser.parse_args(argv[1:])
    if args.bin_ms <= 0:
        parser.error("--bin-ms must be positive")
    result = analyze_run(args.path, args.panel, args.bin_ms)
    print_report(result)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump(result, handle, indent=2, sort_keys=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
