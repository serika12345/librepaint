#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the AOSP model and Kalman predictors on one recorded stroke file.

Usage:
    compare_predictors.py RECORD.json --horizons H [H ...] --binary PATH
                         [--work-dir DIRECTORY]

The script converts the record with ``stroke_record.py to-replay-csv``, runs
``KisStrokePredictionReplay`` with the macOS default arguments for the AOSP
model and Kalman at every horizon, measures both with
``real_curve_metrics.py``, and prints one markdown table with a row per
predictor and horizon.
"""

import argparse
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
STROKE_RECORD = Path(__file__).with_name("stroke_record.py")
REAL_METRICS = Path(__file__).with_name("real_curve_metrics.py")
MODEL = ROOT / "krita" / "data" / "predictor" / "motion_predictor_model.tflite"

DEFAULTS = [
    "--anchor-ms", "24",
    "--diameter", "40",
    "--cap-diameters", "8",
    "--decel", "on",
    "--expiry", "fixed",
    "--expiry-ms", "20",
    "--frame-ms", "16.667",
    "--pipeline-ms", "0",
    "--pixel-scale", "2",
]


def horizon_text(horizon):
    return "%g" % horizon


def run_command(command, env=None):
    result = subprocess.run(
        command,
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    if result.returncode != 0:
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(result.returncode)
    return result.stdout


def triple(stat):
    if not stat or stat.get("n", 0) == 0:
        return "- / - / -"
    return "%.3f / %.3f / %.3f" % (stat["p50"], stat["p95"], stat["max"])


def compare(record_path, horizons, binary_path, work_dir):
    work = Path(work_dir)
    work.mkdir(parents=True, exist_ok=True)

    replay_csv = work / "replay.csv"
    run_command([
        sys.executable,
        str(STROKE_RECORD),
        "to-replay-csv",
        str(record_path),
        str(replay_csv),
    ])

    env = os.environ.copy()
    if not env.get("LIBREPAINT_AOSP_MODEL_FILE") and MODEL.exists():
        env["LIBREPAINT_AOSP_MODEL_FILE"] = str(MODEL)

    rows = []
    for predictor in ("aosp-model", "kalman"):
        for horizon in horizons:
            tag = "%s_h%s" % (predictor, horizon_text(horizon))
            report_json = work / (tag + ".json")
            predictions_csv = work / (tag + "_predictions.csv")
            metrics_json = work / (tag + "_metrics.json")

            command = [
                str(binary_path),
                "--input", str(replay_csv),
                "--output", str(report_json),
                "--predictor", predictor,
                "--horizon-ms", horizon_text(horizon),
            ] + DEFAULTS + ["--dump-predictions", str(predictions_csv)]
            run_command(command, env=env)

            run_command([
                sys.executable,
                str(REAL_METRICS),
                str(replay_csv),
                str(predictions_csv),
                "--horizon-ms", horizon_text(horizon),
                "--output", str(metrics_json),
            ])

            with open(metrics_json, encoding="utf-8") as handle:
                metrics = json.load(handle)
            convex = metrics["convex"]
            all_samples = metrics["all"]
            rows.append((
                predictor,
                horizon_text(horizon),
                convex["n"],
                triple(convex["outward"]),
                triple(convex["along"]),
                all_samples["n"],
                triple(all_samples["error"]),
            ))

    lines = [
        "| 予測器 | 予測の長さms | 凸部n | 凸部外向き 中央値 / P95 / 最大 | "
        "凸部進行方向 中央値 / P95 / 最大 | 全サンプルn | 予測誤差 中央値 / P95 / 最大 |",
        "| --- | --- | --- | --- | --- | --- | --- |",
    ]
    for row in rows:
        lines.append("| %s | %s | %d | %s | %s | %d | %s |" % row)
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Compare AOSP model and Kalman prediction errors on a recorded stroke file."
    )
    parser.add_argument("record", help="JSON file that KisStrokeRecorder wrote")
    parser.add_argument(
        "--horizons",
        nargs="+",
        type=float,
        required=True,
        help="prediction lengths in ms",
    )
    parser.add_argument("--binary", required=True, help="path to KisStrokePredictionReplay")
    parser.add_argument("--work-dir", help="keep the intermediate files in this directory")
    arguments = parser.parse_args(argv)

    binary = Path(arguments.binary)
    if not binary.exists():
        parser.error(f"missing replay binary: {binary}")

    if arguments.work_dir:
        print(compare(arguments.record, arguments.horizons, binary, arguments.work_dir))
    else:
        with tempfile.TemporaryDirectory() as directory:
            print(compare(arguments.record, arguments.horizons, binary, directory))
    return 0


if __name__ == "__main__":
    sys.exit(main())
