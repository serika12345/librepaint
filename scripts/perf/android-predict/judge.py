#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Judge the Android stylus prediction check of scripts/perf/android-predict/check.sh.

The check draws strokes with a uinput stylus and records the latency probe of
the app. This tool reads the probe record and the logcat and answers, per
stroke:

- which predictor was chosen (own predictor below API 34, AndroidSystem on
  API 34 and later when the OS reports the stroke as predictable);
- whether the prediction was drawn (a prediction_point row);
- whether it was cleared at the pen lift and no point was drawn after the
  pen-lift event of the stroke;
- whether the injected move events stayed within the 20 ms gap of the Kalman
  history for enough strokes;
- that at least one stroke paused before the pen lift and its prediction
  expired during the pause;
- that logcat has no crash or ANR.

The reader and the clear-reason counting come from
scripts/perf/ios_prediction_check.py, which owns the record format.

Usage:
  judge.py RECORD.csv LOGCAT.txt --api-level 33 [--pause-stroke 4]
"""

from __future__ import annotations

import argparse
import collections
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from ios_prediction_check import read_rows  # noqa: E402

OWN_SOURCES = {1, 2, 5, 6}  # Linear, Kalman, KalmanJerk, AospModel
ANDROID_SOURCE = 4
POLICY_NAMES = {
    0: "enabled",
    1: "setting_off",
    2: "smoothing",
    3: "paintop",
    4: "opacity",
    5: "flow",
    6: "eraser",
    7: "composite",
    8: "assistant",
    9: "tool",
}


class Stroke:
    def __init__(self, number: int, availability: int | None) -> None:
        self.number = number
        self.availability = availability
        self.source: int | None = None
        self.start_time = 0
        self.updates: list[int] = []
        self.points = 0
        self.clears: list[tuple[int, int]] = []
        self.last_event_time = 0
        self.up_time: int | None = None
        self.points_after_up = 0
        self.misses = 0
        self.row_count = 0

    def gaps_ms(self) -> list[int]:
        return [b - a for a, b in zip(self.updates, self.updates[1:])]

    def max_gap_ms(self) -> int:
        gaps = self.gaps_ms()
        return max(gaps) if gaps else 0

    def duration_ms(self) -> int:
        return max(0, (self.last_event_time - self.start_time) // 1_000_000)


def group_strokes(rows) -> tuple[list[Stroke], collections.Counter]:
    strokes: list[Stroke] = []
    current: Stroke | None = None
    availability: int | None = None
    policies = collections.Counter()

    for time, event, x, _y, extra in rows:
        if event == "prediction_os_available":
            availability = extra
            continue
        if event == "prediction_policy":
            policies[extra] += 1
            continue
        if event == "prediction_source":
            current = Stroke(len(strokes) + 1, availability)
            current.source = extra
            current.start_time = time
            current.last_event_time = time
            strokes.append(current)
            availability = None
            continue
        if event == "qt_event" and int(x) == 4:
            # The pen lift ends the stroke; a prediction point after this time
            # is an error even when an earlier clear had another reason. An
            # availability mark seen up to here belongs to another pointer
            # and must not reach the next pen stroke.
            if current is not None and current.up_time is None:
                current.up_time = time
            availability = None
            continue
        if current is None:
            continue
        current.row_count += 1
        current.last_event_time = time
        if event == "prediction_update":
            current.updates.append(extra)
        elif event == "prediction_point":
            current.points += 1
            if current.up_time is not None and time > current.up_time:
                current.points_after_up += 1
        elif event == "prediction_clear":
            current.clears.append((time, extra))
        elif event == "prediction_miss":
            current.misses += 1

    return strokes, policies


def judge(args) -> list[str]:
    rows = read_rows(Path(args.record))
    strokes, policies = group_strokes(rows)
    warmup = max(0, args.warmup_strokes)
    measured = strokes[warmup:]
    anomalies: list[str] = []

    print(f"strokes={len(strokes)}")
    print(f"measured_strokes={len(measured)}")
    if policies:
        enabled = policies.get(0, 0)
        print(f"policy_enabled={enabled}")
        for reason in sorted(policies):
            if reason != 0:
                name = POLICY_NAMES.get(reason, f"reason_{reason}")
                print(f"policy_{name}={policies[reason]}")
                if not measured:
                    anomalies.append(
                        f"prediction_policy: the strokes were denied by {name}"
                    )

    fast_strokes = 0
    pause_strokes = 0
    for stroke in measured:
        clears = ",".join(str(reason) for _time, reason in stroke.clears) or "-"
        reasons = {reason for _time, reason in stroke.clears}
        final_clear = stroke.clears[-1][1] if stroke.clears else None
        print(
            f"stroke={stroke.number} source={stroke.source} "
            f"availability={stroke.availability} updates={len(stroke.updates)} "
            f"points={stroke.points} clears={clears} misses={stroke.misses} "
            f"pen_up={stroke.up_time is not None} "
            f"max_gap_ms={stroke.max_gap_ms()} duration_ms={stroke.duration_ms()}"
        )

        if stroke.source == ANDROID_SOURCE:
            if args.api_level < 34:
                anomalies.append(
                    f"stroke {stroke.number}: AndroidSystem chosen on API {args.api_level}"
                )
            elif stroke.availability != 1:
                anomalies.append(
                    f"stroke {stroke.number}: AndroidSystem without availability"
                )
        else:
            if args.api_level >= 34 and stroke.availability is None:
                anomalies.append(
                    f"stroke {stroke.number}: no prediction_os_available mark"
                )
            if args.api_level >= 34 and stroke.availability == 1:
                anomalies.append(
                    f"stroke {stroke.number}: source {stroke.source} although the OS "
                    "reported the stroke as predictable"
                )
            if args.expected_source and stroke.source not in args.expected_source:
                anomalies.append(
                    f"stroke {stroke.number}: source {stroke.source} is not in "
                    f"{sorted(args.expected_source)}"
                )

        if len(stroke.updates) < 5:
            anomalies.append(
                f"stroke {stroke.number}: only {len(stroke.updates)} move events"
            )
        if stroke.points == 0:
            anomalies.append(f"stroke {stroke.number}: no prediction was drawn")
        if final_clear not in (1, 3):
            anomalies.append(
                f"stroke {stroke.number}: no pen-lift clear, last clear is {final_clear}"
            )
        if stroke.points > 0 and stroke.up_time is None:
            anomalies.append(
                f"stroke {stroke.number}: no pen-up event, so a point after it "
                "cannot be checked"
            )
        if stroke.points_after_up:
            anomalies.append(
                f"stroke {stroke.number}: {stroke.points_after_up} prediction "
                "points after the pen lift"
            )
        if stroke.max_gap_ms() <= args.max_gap_ms and len(stroke.updates) >= 5:
            fast_strokes += 1

        if args.pause_stroke == stroke.number:
            pause_strokes += 1
            if 4 not in reasons:
                anomalies.append(
                    f"stroke {stroke.number}: the pause did not expire the prediction"
                )
            if stroke.duration_ms() < args.pause_ms:
                anomalies.append(
                    f"stroke {stroke.number}: duration {stroke.duration_ms()} ms, "
                    f"below the {args.pause_ms} ms pause"
                )

    print(f"fast_strokes={fast_strokes}")
    if len(measured) < args.min_strokes:
        anomalies.append(
            f"strokes: {len(measured)}, fewer than {args.min_strokes}"
        )
    total_updates = sum(len(stroke.updates) for stroke in measured)
    print(f"updates={total_updates}")
    if total_updates < args.min_updates:
        anomalies.append(
            f"updates: {total_updates}, fewer than {args.min_updates}"
        )
    if fast_strokes < args.min_fast_strokes:
        anomalies.append(
            f"fast_strokes: {fast_strokes}, fewer than {args.min_fast_strokes} "
            f"strokes under {args.max_gap_ms} ms"
        )
    if args.pause_stroke and pause_strokes == 0:
        anomalies.append(f"pause stroke {args.pause_stroke} was not recorded")

    logcat = Path(args.logcat).read_text(encoding="utf-8", errors="replace")
    if re.search(r"FATAL EXCEPTION|ANR in\s", logcat):
        anomalies.append("logcat: a crash or ANR is recorded")
    if args.package and re.search(
        rf"ANR in {re.escape(args.package)}|Process: {re.escape(args.package)},", logcat
    ):
        anomalies.append("logcat: the app crashed or stopped responding")

    for anomaly in anomalies:
        print(f"ANOMALY {anomaly}", file=sys.stderr)
    return anomalies


def main() -> int:
    parser = argparse.ArgumentParser(description="Judge the Android prediction check.")
    parser.add_argument("record", help="latency CSV pulled from the device")
    parser.add_argument("logcat", help="logcat text pulled from the device")
    parser.add_argument("--api-level", type=int, required=True)
    parser.add_argument(
        "--expected-source",
        type=int,
        action="append",
        default=None,
        help="accepted own-predictor source values (repeatable)",
    )
    parser.add_argument("--pause-stroke", type=int, default=0)
    parser.add_argument(
        "--warmup-strokes",
        type=int,
        default=0,
        help="first strokes that only switch the tool to the stylus and are not measured",
    )
    parser.add_argument("--pause-ms", type=int, default=800)
    parser.add_argument("--min-strokes", type=int, default=3)
    parser.add_argument("--min-updates", type=int, default=30)
    parser.add_argument("--max-gap-ms", type=int, default=20)
    parser.add_argument("--min-fast-strokes", type=int, default=2)
    parser.add_argument("--package", default="")
    arguments = parser.parse_args()
    if arguments.expected_source is None and arguments.api_level < 34:
        arguments.expected_source = sorted(OWN_SOURCES)
    return 1 if judge(arguments) else 0


if __name__ == "__main__":
    raise SystemExit(main())
