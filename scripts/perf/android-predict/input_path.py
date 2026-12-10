#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Print the stages of the Android kernel-to-input-manager delay and its stalls.

Reads latency.sh run directories. Every android_ink_input row is one kernel
input sample and its extra is the kernel event time in nanoseconds. The
android_java_receive, android_ui_dispatched and android_qt_dequeue rows carry
the same kernel event time, so the sample is the row with that value. The
stages are:

- kernel_to_java: kernel event time -> android_java_receive (the Activity's
  dispatchTouchEvent on the Android UI thread)
- java_to_ui: android_java_receive -> android_ui_dispatched (the view
  dispatch on the UI thread, which returns after Qt appended the event to the
  window system event queue)
- ui_to_qt: android_ui_dispatched -> android_qt_dequeue (the wait in Qt's
  window system event queue)
- qt_to_ink: android_qt_dequeue -> android_ink_input (the Qt widget dispatch
  on the Qt GUI thread up to the input manager)

A run recorded before these marks has no android_ui_dispatched or
android_qt_dequeue rows; those samples are counted as missing and left out.

For every run the script reports the P99 of kernel_to_ink, the samples at or
above that P99 and the samples within 5 % of the run's median, then the
median of every stage of both pooled groups. For the P99 samples it reports
which stage was longest and, inside that stage, the stall pairs
(android_ui_stall and android_qt_stall) that overlap it, the thread that was
stalled, and the probe marks the stalled thread wrote inside the stall.

Usage: input_path.py RUN_DIR [RUN_DIR ...]
"""

import argparse
import bisect
import collections
import csv
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PEN_LATENCY = os.path.normpath(os.path.join(HERE, "..", "pen-latency"))
sys.path.insert(0, PEN_LATENCY)

import analyze  # noqa: E402

STAGES = ("kernel_to_java", "java_to_ui", "ui_to_qt", "qt_to_ink")
STAGE_MARKS = {
    "kernel_to_java": "android_java_receive",
    "java_to_ui": "android_ui_dispatched",
    "ui_to_qt": "android_qt_dequeue",
}
MARK_FIELDS = {
    "android_java_receive": "java_receive",
    "android_ui_dispatched": "ui_dispatched",
    "android_qt_dequeue": "qt_dequeue",
}
SAMPLE_MARK = "android_ink_input"
STALL_EVENTS = ("android_ui_stall", "android_qt_stall")
SPAN_FIELDS = ("kernel", "java_receive", "ui_dispatched", "qt_dequeue", "ink")
MS = 1e6


def load_events(directory):
    """Return the probe rows of one run as event -> sorted (time, x, y, extra, thread)."""
    path = os.path.join(directory, "latency.csv")
    with open(path, encoding="utf-8-sig") as handle:
        lines = handle.read().splitlines()
    events = collections.defaultdict(list)
    for row in csv.DictReader(line for line in lines if not line.startswith("#")):
        events[row["event"]].append((int(row["time"]), float(row["x"]), float(row["y"]),
                                     int(row["extra"]), int(row["thread"])))
    for series in events.values():
        series.sort()
    return events


def collect_samples(events):
    """Return one stage record per ink input and the number of samples without marks."""
    pending = {}
    for stage, name in STAGE_MARKS.items():
        by_kernel = collections.defaultdict(list)
        for entry in events.get(name, []):
            by_kernel[entry[3]].append(entry)
        pending[stage] = by_kernel

    samples = []
    missing = 0
    for entry in events.get(SAMPLE_MARK, []):
        kernel = entry[3]
        times = {"kernel": kernel}
        history = 0.0
        for stage, name in STAGE_MARKS.items():
            queue = pending[stage].get(kernel)
            if not queue:
                times = None
                break
            mark = queue.pop(0)
            times[MARK_FIELDS[name]] = mark[0]
            if name == "android_java_receive":
                history = mark[1]
        if times is None:
            missing += 1
            continue
        times["ink"] = entry[0]
        values = {}
        for stage in STAGES:
            values[stage] = (times[SPAN_FIELDS[STAGES.index(stage) + 1]]
                             - times[SPAN_FIELDS[STAGES.index(stage)]]) / MS
        values["total"] = (times["ink"] - times["kernel"]) / MS
        samples.append({"times": times, "values": values, "history": history})
    return samples, missing


def group_samples(samples):
    """Return the P99, the median and both sample groups of one run."""
    values = [sample["values"]["total"] for sample in samples]
    p99 = analyze.percentile(values, 0.99)
    median = statistics.median(values)
    above = [sample for sample in samples if sample["values"]["total"] >= p99]
    middle = [sample for sample in samples
              if 0.95 * median <= sample["values"]["total"] <= 1.05 * median]
    return p99, median, above, middle


def stage_span(sample, stage):
    """Return the absolute start and end of one stage of a sample."""
    index = STAGES.index(stage)
    return sample["times"][SPAN_FIELDS[index]], sample["times"][SPAN_FIELDS[index + 1]]


def longest_stage(sample):
    return max(STAGES, key=lambda stage: sample["values"][stage])


def stall_intervals(events):
    """Return one record per stall pair (name, thread, begin, end, gap_ms)."""
    intervals = []
    for name in STALL_EVENTS:
        for entry in events.get(name + "_end", []):
            gap = int(round(entry[1] * 1000))
            intervals.append({"name": name, "thread": entry[4],
                              "begin": entry[0] - gap, "end": entry[0],
                              "gap_ms": gap / MS})
    return intervals


def overlapping(stalls, begin, end):
    return [stall for stall in stalls if stall["begin"] < end and stall["end"] > begin]


def marks_inside(events, thread, begin, end):
    """Return the probe mark names the thread wrote inside [begin, end).

    The window ends before the mark that closes it, so a dequeue mark at the
    end of the wait is not counted as the work the thread did while the event
    waited.
    """
    counts = collections.Counter()
    for name, series in events.items():
        if name.startswith(STALL_EVENTS[0]) or name.startswith(STALL_EVENTS[1]):
            continue
        for entry in series:
            if entry[4] != thread:
                continue
            if begin <= entry[0] < end:
                counts[name] += 1
    return counts


def median(values):
    return statistics.median(values) if values else 0.0


def thread_marks(events, thread):
    """Return the (time, name) of the thread's non-stall marks, sorted by time."""
    marks = []
    for name, series in events.items():
        if name.startswith(STALL_EVENTS[0]) or name.startswith(STALL_EVENTS[1]):
            continue
        for entry in series:
            if entry[4] == thread:
                marks.append((entry[0], name))
    marks.sort()
    return marks


def neighbours(marks, times, begin, end):
    """Return the last mark before a stall and the first mark after it."""
    left = bisect.bisect_left(times, begin)
    right = bisect.bisect_left(times, end)
    before = marks[left - 1][1] if left else "-"
    after = marks[right][1] if right < len(marks) else "-"
    return before, after


def print_run(name, samples, missing):
    p99, run_median, above, middle = group_samples(samples)
    print("== %s samples=%d missing=%d p99=%.2fms above=%d median=%.2fms middle=%d"
          % (name, len(samples), missing, p99, len(above), run_median, len(middle)))
    for group_name, group in (("P99+", above), ("median", middle)):
        print("   %-7s %s history=%.1f" % (group_name, " ".join(
            "%s=%.2f" % (stage, median([sample["values"][stage] for sample in group]))
            for stage in STAGES + ("total",)),
            median([sample["history"] for sample in group])))
    return above, middle


def print_group(name, samples):
    print("-- %s samples=%d" % (name, len(samples)))
    print("stage             median_ms")
    for stage in STAGES:
        print("%-17s %9.2f" % (stage, median([sample["values"][stage] for sample in samples])))
    print("%-17s %9.2f" % ("total", median([sample["values"]["total"] for sample in samples])))


def print_longest(samples):
    counts = collections.Counter(longest_stage(sample) for sample in samples)
    print("-- longest stage of the P99 samples")
    print("stage             samples")
    for stage in STAGES:
        if counts[stage]:
            print("%-17s %7d" % (stage, counts[stage]))


def print_stalls(entries):
    """Report the stalls that overlap the longest stage of the P99 samples.

    @p entries pairs one run's probe events with the P99 samples of that run,
    because a stall interval only spans marks of its own run. A stall that
    several samples cross is counted once, and the samples column counts the
    samples that meet it.
    """
    print("-- stalls inside the longest stage of the P99 samples")
    print("stage             stall                  thread  samples  stalls  stall_ms")
    per_stage = collections.defaultdict(list)
    for events, samples in entries:
        stalls = stall_intervals(events)
        for sample in samples:
            stage = longest_stage(sample)
            begin, end = stage_span(sample, stage)
            per_stage[stage].append((events, overlapping(stalls, begin, end)))
    for stage in STAGES:
        if stage not in per_stage:
            continue
        grouped = collections.defaultdict(dict)
        for events, sample_stalls in per_stage[stage]:
            for stall in sample_stalls:
                grouped[(stall["name"], stall["thread"])][(stall["thread"], stall["begin"])] = stall
        for (stall_name, thread), distinct in sorted(grouped.items()):
            samples = sum(1 for _events, sample_stalls in per_stage[stage]
                          if any(stall["name"] == stall_name and stall["thread"] == thread
                                 for stall in sample_stalls))
            print("%-17s %-22s %7d %8d %7d %8.2f"
                  % (stage, stall_name, thread, samples, len(distinct),
                     median([stall["gap_ms"] for stall in distinct.values()])))

    print("-- marks inside those stalls, by the stalled thread")
    print("thread  event                         count")
    per_thread = collections.defaultdict(collections.Counter)
    counted = set()
    for stage, sample_stalls in per_stage.items():
        for events, stalls_of_sample in sample_stalls:
            for stall in stalls_of_sample:
                key = (stall["thread"], stall["begin"])
                if key in counted:
                    continue
                counted.add(key)
                per_thread[stall["thread"]].update(
                    marks_inside(events, stall["thread"], stall["begin"], stall["end"]))
    for thread in sorted(per_thread):
        for event, count in sorted(per_thread[thread].items(),
                                   key=lambda item: (-item[1], item[0])):
            print("%6d  %-28s %6d" % (thread, event, count))

    print("-- the mark before and after each stall, by the stalled thread")
    print("thread  before                        after                         stalls")
    pairs = collections.Counter()
    seen = set()
    for stage, sample_stalls in per_stage.items():
        for events, stalls_of_sample in sample_stalls:
            for stall in stalls_of_sample:
                key = (stall["thread"], stall["begin"])
                if key in seen:
                    continue
                seen.add(key)
                marks = thread_marks(events, stall["thread"])
                before, after = neighbours(marks, [time for time, _name in marks],
                                           stall["begin"], stall["end"])
                pairs[(stall["thread"], before, after)] += 1
    for (thread, before, after), count in sorted(pairs.items()):
        if count:
            print("%6d  %-29s %-29s %6d" % (thread, before, after, count))


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("runs", nargs="+", help="latency.sh run directories")
    arguments = parser.parse_args()

    pooled_above = []
    pooled_middle = []
    for directory in arguments.runs:
        events = load_events(directory)
        samples, missing = collect_samples(events)
        name = os.path.basename(os.path.normpath(directory))
        above, middle = print_run(name, samples, missing)
        if above:
            pooled_above.append((events, above))
        for sample in middle:
            pooled_middle.append(sample)

    print()
    print("== pooled stage medians")
    print_group("P99 or more", [sample for _events, samples in pooled_above
                                for sample in samples])
    print_group("within 5 % of the median", pooled_middle)

    print_longest([sample for _events, samples in pooled_above for sample in samples])
    if pooled_above:
        print_stalls(pooled_above)


if __name__ == "__main__":
    main()
