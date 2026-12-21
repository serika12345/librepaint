#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/analyze_latency.py."""

import contextlib
import glob
import io
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
import analyze_latency  # noqa: E402

MS = 1_000_000
ANDINT1 = os.path.normpath(os.path.join(
    HERE, "..", "..", "build", "perf", "android-latency",
    "andint1-20261209T045142Z"))


def write_run(directory, rows, meta, logcat=""):
    os.makedirs(directory, exist_ok=True)
    with open(os.path.join(directory, "latency.csv"), "w", encoding="utf-8") as handle:
        handle.write("# frequency=1000000000\n")
        handle.write("time,event,x,y,extra,thread\n")
        for row in rows:
            handle.write("%d,%s,%.2f,%.2f,%d,1\n" % row)
    with open(os.path.join(directory, "meta.txt"), "w", encoding="utf-8") as handle:
        for key, value in meta.items():
            handle.write("%s=%s\n" % (key, value))
    if logcat:
        with open(os.path.join(directory, "logcat.txt"), "w", encoding="utf-8") as handle:
            handle.write(logcat)


def frame_rows(frame_id, swap_ms, display_ms, latch_ms):
    return [
        (swap_ms * MS, "frame_swapped", 0, 0, 0),
        (swap_ms * MS + 10_000, "android_frame_id", frame_id, 0, 0),
        (display_ms * MS, "android_present", frame_id, display_ms * MS, latch_ms * MS),
        (display_ms * MS, "android_compose_start", frame_id, latch_ms * MS + 250_000, 0),
        (swap_ms * MS, "android_requested_present", frame_id, swap_ms * MS, 0),
        (swap_ms * MS, "android_render_complete", frame_id, (swap_ms + 2) * MS, 0),
    ]


def hover_rows():
    rows = [
        (100 * MS, "android_hover_input", 0, 0, 90 * MS),
        (101 * MS, "qt_tablet_move", 0, 0, 0),
        (102 * MS, "outline_request", 0, 0, 0),
        (103 * MS, "paintgl_begin", 0, 0, 0),
        (104 * MS, "paintgl_end", 0, 0, 0),
    ]
    rows += frame_rows(7, 105, 115, 105.5)
    return rows


def ink_stroke_rows(first_kernel_ms=190, stroke_start_ms=195, release_ms=400,
                    frames=3, latency_ms=25):
    rows = [(stroke_start_ms * MS, "stroke_begin", 0, 0, 7)]
    for index in range(frames):
        kernel = first_kernel_ms + index * 20
        delivery = kernel + 10
        rows += [
            (delivery * MS, "android_ink_input", 0, 0, kernel * MS),
            ((delivery + 1) * MS, "stroke_paint", 0, 0, 0),
            ((delivery + 2) * MS, "projection_update", 0, 0, 0),
            ((delivery + 3) * MS, "paintgl_begin", 0, 0, 0),
            ((delivery + 4) * MS, "paintgl_end", 0, 0, 0),
            ((delivery + 5) * MS, "stroke_dab", 0, 0, 0),
        ]
        rows += frame_rows(20 + index, delivery + 10, kernel + latency_ms,
                           delivery + 10.5)
    rows.append((release_ms * MS, "qt_event", 4, 0, 0))
    return rows


def long_stroke_rows(stroke_start_ms, first_kernel_ms, moves, release_ms,
                     dabs=True, first_frame=100):
    """One contact stroke with many inputs; dabs=False leaves out the paint."""
    rows = [(stroke_start_ms * MS, "stroke_begin", 0, 0, 7)]
    for index in range(moves):
        kernel = first_kernel_ms + index * 20
        delivery = kernel + 10
        rows.append((delivery * MS, "android_ink_input", 0, 0, kernel * MS))
        if not dabs:
            continue
        rows += [
            ((delivery + 1) * MS, "stroke_paint", 0, 0, 0),
            ((delivery + 2) * MS, "projection_update", 0, 0, 0),
            ((delivery + 3) * MS, "paintgl_begin", 0, 0, 0),
            ((delivery + 4) * MS, "paintgl_end", 0, 0, 0),
            ((delivery + 5) * MS, "stroke_dab", 0, 0, 0),
        ]
        rows += frame_rows(first_frame + index, delivery + 10, kernel + 25,
                           delivery + 10.5)
    rows.append((release_ms * MS, "qt_event", 4, 0, 0))
    return rows


def meta(**overrides):
    values = {"condition": "on", "warmup": "0", "display": "1752x2800"}
    values.update(overrides)
    return values


def front_buffer_stroke_rows(finish_marks=True, mode_marks=True):
    """One stroked contact run of the single-buffer contact mode.

    The contact frames carry an android_front_buffer_finish mark instead of a
    swap and a display present time, as the single buffer shows the frame
    without the buffer handoff.
    """
    rows = hover_rows()
    rows.append((195 * MS, "stroke_begin", 0, 0, 7))
    if mode_marks:
        rows.append((196 * MS, "android_front_buffer_mode", 1, 1, 0))
    for index in range(12):
        kernel = 190 + index * 20
        delivery = kernel + 10
        rows += [
            (delivery * MS, "android_ink_input", 0, 0, kernel * MS),
            ((delivery + 1) * MS, "stroke_paint", 0, 0, 0),
            ((delivery + 2) * MS, "projection_update", 0, 0, 0),
            ((delivery + 3) * MS, "paintgl_begin", 0, 0, 0),
        ]
        if finish_marks:
            rows.append(((delivery + 4) * MS, "android_front_buffer_finish",
                         0.0, 0.0, kernel * MS))
        rows.append(((delivery + 5) * MS, "stroke_dab", 0, 0, 0))
    rows.append((600 * MS, "qt_event", 4, 0, 0))
    if mode_marks:
        rows.append((601 * MS, "android_front_buffer_mode", 0, 1, 0))
    return rows


def write_strokes(path, presses):
    with open(path, "w", encoding="utf-8") as handle:
        for _ in range(presses):
            handle.write(json.dumps({
                "command": "inject",
                "id": "1",
                "events": ["0x1", "0x14a", "1", "0x1", "0x14a", "0"],
            }) + "\n")


class AnalyzeLatencyTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.run_dir = os.path.join(self.temp.name, "run-01")
        rows = hover_rows() + ink_stroke_rows()
        rows.append((500 * MS, "frame_swapped", 0, 0, 0))
        rows.append((500 * MS + 10_000, "android_frame_id", 9, 0, 0))
        rows.append((501 * MS, "android_present_missing", 9, 0, 0))
        write_run(self.run_dir, rows, meta())

    def tearDown(self):
        self.temp.cleanup()

    def test_hover_chain(self):
        result = analyze_latency.collect(analyze_latency.load_run(self.run_dir))
        hover = result["hover"]
        self.assertEqual(hover["input_to_delivery"], [10.0])
        self.assertEqual(hover["delivery_to_outline"], [2.0])
        self.assertEqual(hover["outline_to_paint"], [1.0])
        self.assertEqual(hover["paint_to_swap"], [2.0])
        self.assertEqual(hover["swap_to_latch"], [0.5])
        self.assertEqual(hover["latch_to_compose_start"], [0.25])
        self.assertEqual(hover["compose_start_to_present"], [9.25])
        self.assertEqual(hover["latch_to_present"], [9.5])
        self.assertEqual(hover["swap_to_present"], [10.0])
        self.assertEqual(hover["input_to_present"], [25.0])

    def test_ink_uses_latest_projection_stroke_and_input_per_frame(self):
        result = analyze_latency.collect(analyze_latency.load_run(self.run_dir))
        ink = result["ink"]
        self.assertEqual(ink["input_to_present"], [25.0, 25.0, 25.0])
        self.assertEqual(ink["input_to_delivery"], [10.0, 10.0, 10.0])
        self.assertEqual(ink["delivery_to_stroke"], [1.0, 1.0, 1.0])
        self.assertEqual(ink["stroke_to_projection"], [1.0, 1.0, 1.0])
        self.assertEqual(ink["projection_to_paint"], [1.0, 1.0, 1.0])
        self.assertEqual(ink["paint_to_swap"], [7.0, 7.0, 7.0])
        self.assertEqual(ink["swap_to_latch"], [0.5, 0.5, 0.5])
        self.assertEqual(ink["latch_to_compose_start"], [0.25, 0.25, 0.25])
        self.assertEqual(ink["compose_start_to_present"], [4.25, 4.25, 4.25])
        self.assertEqual(ink["latch_to_present"], [4.5, 4.5, 4.5])

    def test_stroke_start_is_separate_from_moving_contact(self):
        result = analyze_latency.collect(analyze_latency.load_run(self.run_dir))
        self.assertEqual(len(result["stroke_start"]["input_to_present"]), 1)
        self.assertEqual(len(result["contact_move"]["input_to_present"]), 2)
        self.assertEqual(result["contact_frames"], 3)

    def test_frames_and_missing(self):
        result = analyze_latency.collect(analyze_latency.load_run(self.run_dir))
        frames = result["frames"]
        self.assertEqual(frames["swaps"], 5)
        self.assertEqual(frames["frame_ids"], 5)
        self.assertEqual(frames["presented"], 4)
        self.assertEqual(frames["missing"], 1)

    def test_several_inputs_in_one_frame_count_once(self):
        rows = [(195 * MS, "stroke_begin", 0, 0, 7)]
        for index in range(3):
            rows.append(((200 + index) * MS, "android_ink_input", 0, 0,
                         (190 + index) * MS))
            rows.append(((203 + index) * MS, "stroke_paint", 0, 0, 0))
            rows.append(((206 + index) * MS, "projection_update", 0, 0, 0))
        rows += [
            (209 * MS, "paintgl_begin", 0, 0, 0),
            (210 * MS, "paintgl_end", 0, 0, 0),
        ]
        rows += frame_rows(30, 211, 220, 211.5)
        rows.append((400 * MS, "qt_event", 4, 0, 0))
        directory = os.path.join(self.temp.name, "run-02")
        write_run(directory, rows, meta())
        result = analyze_latency.collect(analyze_latency.load_run(directory))
        self.assertEqual(result["ink"]["input_to_present"], [28.0])
        self.assertEqual(result["ink"]["input_to_delivery"], [10.0])

    def test_all_inputs_count_every_input_in_the_same_frame(self):
        rows = [(195 * MS, "stroke_begin", 0, 0, 7)]
        for index in range(3):
            rows.append(((200 + index) * MS, "android_ink_input", 0, 0,
                         (190 + index) * MS))
            rows.append(((203 + index) * MS, "stroke_paint", 0, 0, 0))
            rows.append(((206 + index) * MS, "projection_update", 0, 0, 0))
        rows += [
            (209 * MS, "paintgl_begin", 0, 0, 0),
            (210 * MS, "paintgl_end", 0, 0, 0),
        ]
        rows += frame_rows(30, 211, 220, 211.5)
        rows.append((400 * MS, "qt_event", 4, 0, 0))
        directory = os.path.join(self.temp.name, "run-04")
        write_run(directory, rows, meta())
        result = analyze_latency.collect(analyze_latency.load_run(directory))
        self.assertEqual(result["all_ink"], [30.0, 29.0, 28.0])

    @unittest.skipUnless(os.path.isdir(ANDINT1),
                         "andint1 measurement data is not present")
    def test_andint1_ink_all_input_median_by_unbuffered_input(self):
        directories = sorted(glob.glob(os.path.join(ANDINT1, "run-*")))
        results = []
        for run in analyze_latency.select_runs(directories):
            all_ink, _ = analyze_latency.all_input_samples(
                run, "android_ink_input")
            all_hover, _ = analyze_latency.all_input_samples(
                run, "android_hover_input")
            results.append({
                "name": run["name"],
                "meta": run["meta"],
                "ink": {},
                "hover": {},
                "all_ink": all_ink,
                "all_hover": all_hover,
            })
        summary = analyze_latency.grouped_summary(
            results, "LIBREPAINT_ANDROID_UNBUFFERED_INPUT", ("0", "1"))
        self.assertAlmostEqual(summary["0"]["ink"]["all_input"]["p50"],
                               29.9, delta=0.1)
        self.assertAlmostEqual(summary["1"]["ink"]["all_input"]["p50"],
                               21.7, delta=0.1)

    def test_input_during_paint_waits_for_the_next_frame(self):
        rows = [(195 * MS, "stroke_begin", 0, 0, 7)]
        rows += [
            (200 * MS, "android_ink_input", 0, 0, 190 * MS),
            (201 * MS, "stroke_paint", 0, 0, 0),
            (202 * MS, "projection_update", 0, 0, 0),
            (203 * MS, "paintgl_begin", 0, 0, 0),
            (204 * MS, "paintgl_end", 0, 0, 0),
            # This input arrives while the frame at 203 is being painted.
            (209 * MS, "android_ink_input", 0, 0, 199 * MS),
            (210 * MS, "stroke_paint", 0, 0, 0),
            (211 * MS, "projection_update", 0, 0, 0),
        ]
        rows += frame_rows(31, 205, 215, 205.5)
        rows += [
            (216 * MS, "paintgl_begin", 0, 0, 0),
            (217 * MS, "paintgl_end", 0, 0, 0),
        ]
        rows += frame_rows(32, 218, 228, 218.5)
        rows.append((400 * MS, "qt_event", 4, 0, 0))
        directory = os.path.join(self.temp.name, "run-03")
        write_run(directory, rows, meta())
        result = analyze_latency.collect(analyze_latency.load_run(directory))
        self.assertEqual(result["ink"]["input_to_present"], [25.0, 29.0])
        self.assertEqual(result["stroke_start"]["input_to_present"], [25.0])

    def test_java_receive_splits_the_input_delivery(self):
        rows = ink_stroke_rows(first_kernel_ms=190, frames=1)
        # The Activity receives the 190 ms kernel event at 194 ms and the input
        # manager's ink mark follows at 200 ms.
        rows.insert(1, (194 * MS, "android_java_receive", 0, 0, 190 * MS))
        directory = os.path.join(self.temp.name, "run-12")
        write_run(directory, rows, meta())
        result = analyze_latency.collect(analyze_latency.load_run(directory))
        self.assertEqual(result["ink"]["input_to_java"], [4.0])
        self.assertEqual(result["ink"]["java_to_delivery"], [6.0])
        self.assertEqual(result["ink"]["input_to_delivery"], [10.0])

    def test_frames_without_a_new_projection_are_excluded(self):
        rows = [(195 * MS, "stroke_begin", 0, 0, 7)]
        for index in range(6):
            kernel = 200 + index * 20
            delivery = kernel + 5
            rows += [
                (delivery * MS, "android_ink_input", 0, 0, kernel * MS),
                ((kernel + 6) * MS, "stroke_paint", 0, 0, 0),
            ]
            if index < 3:
                rows.append(((kernel + 7) * MS, "projection_update", 0, 0, 0))
            rows += [
                ((kernel + 8) * MS, "paintgl_begin", 0, 0, 0),
                ((kernel + 9) * MS, "paintgl_end", 0, 0, 0),
            ]
            rows += frame_rows(60 + index, kernel + 12, kernel + 25,
                               kernel + 12.5)
        rows.append((400 * MS, "qt_event", 4, 0, 0))
        directory = os.path.join(self.temp.name, "run-10")
        write_run(directory, rows, meta())
        result = analyze_latency.collect(analyze_latency.load_run(directory))
        self.assertEqual(result["ink"]["input_to_present"], [25.0, 25.0, 25.0])
        self.assertEqual(result["ink_excluded"], 3)
        self.assertEqual(result["contact_frames"], 6)

    def test_ink_counts_the_newest_input_drawn_into_the_frame(self):
        rows = [(195 * MS, "stroke_begin", 0, 0, 7)]
        rows += [
            (200 * MS, "android_ink_input", 0, 0, 190 * MS),
            (201 * MS, "stroke_paint", 0, 0, 0),
            (202 * MS, "projection_update", 0, 0, 0),
            # A newer input reaches the stroke before the frame paints.
            (210 * MS, "android_ink_input", 0, 0, 200 * MS),
            (211 * MS, "stroke_paint", 0, 0, 0),
            (216 * MS, "paintgl_begin", 0, 0, 0),
            (217 * MS, "paintgl_end", 0, 0, 0),
        ]
        rows += frame_rows(33, 220, 230, 220.5)
        rows.append((400 * MS, "qt_event", 4, 0, 0))
        directory = os.path.join(self.temp.name, "run-11")
        write_run(directory, rows, meta())
        result = analyze_latency.collect(analyze_latency.load_run(directory))
        ink = result["ink"]
        self.assertEqual(ink["input_to_present"], [30.0])
        self.assertEqual(ink["input_to_delivery"], [10.0])
        self.assertEqual(ink["delivery_to_stroke"], [1.0])
        self.assertEqual(ink["stroke_to_projection"], [0.0])
        self.assertEqual(ink["projection_to_paint"], [5.0])
        self.assertAlmostEqual(sum(ink[link][0] for link in (
            "input_to_delivery", "delivery_to_stroke", "stroke_to_projection",
            "projection_to_paint", "paint_to_swap", "swap_to_latch",
            "latch_to_present")), 30.0)

    def test_hover_and_ink_alternate(self):
        rows = hover_rows()
        rows += ink_stroke_rows(first_kernel_ms=300, stroke_start_ms=305,
                                release_ms=500)
        rows += [
            (510 * MS, "android_hover_input", 0, 0, 500 * MS),
            (511 * MS, "qt_tablet_move", 0, 0, 0),
            (512 * MS, "outline_request", 0, 0, 0),
            (513 * MS, "paintgl_begin", 0, 0, 0),
            (514 * MS, "paintgl_end", 0, 0, 0),
        ]
        rows += frame_rows(40, 515, 525, 515.5)
        directory = os.path.join(self.temp.name, "run-04")
        write_run(directory, rows, meta())
        result = analyze_latency.collect(analyze_latency.load_run(directory))
        self.assertEqual(len(result["hover"]["input_to_present"]), 2)
        self.assertEqual(len(result["ink"]["input_to_present"]), 3)
        self.assertEqual(len(result["stroke_start"]["input_to_present"]), 1)
        self.assertEqual(len(result["contact_move"]["input_to_present"]), 2)

    def test_buffer_handoff_links_separate_the_frame_timestamps(self):
        rows = hover_rows()
        rows += [
            (103.5 * MS, "android_dequeue_ready", 7, 103.5 * MS, 0),
            (106 * MS, "android_render_complete", 7, 106 * MS, 0),
            (105.1 * MS, "android_requested_present", 7, 105.1 * MS, 0),
            (115.2 * MS, "android_compose_gpu_finished", 7, 115.2 * MS, 0),
        ]
        directory = os.path.join(self.temp.name, "run-07")
        write_run(directory, rows, meta())
        result = analyze_latency.collect(analyze_latency.load_run(directory))
        hover = result["hover"]
        self.assertAlmostEqual(hover["dequeue_ready_to_swap"][0], 1.5)
        self.assertAlmostEqual(hover["dequeue_ready_to_render_complete"][0], 2.5)
        self.assertAlmostEqual(hover["swap_to_render_complete"][0], 1.0)
        self.assertAlmostEqual(hover["swap_to_requested_present"][0], 0.1)
        self.assertAlmostEqual(hover["requested_present_to_latch"][0], 0.4)
        self.assertAlmostEqual(hover["requested_present_to_present"][0], 9.9)
        self.assertAlmostEqual(hover["latch_to_compose_gpu_finished"][0], 9.7)
        # A negative render-complete -> latch and GPU-finish -> present pair is
        # not a time the frame spent waiting, so it is left out.
        self.assertNotIn("render_complete_to_latch", hover)
        self.assertNotIn("compose_gpu_finished_to_present", hover)

    def test_many_dabs_per_stroke_pass_the_guard(self):
        result = analyze_latency.guard_directory(self.run_dir)
        self.assertTrue(result["ok"], result["reasons"])
        self.assertEqual(result["dabs"], 3)
        self.assertGreaterEqual(result["dabs"], 2 * result["strokes"])

    def test_guard_counts_dabs_per_stroke_not_only_the_total(self):
        rows = hover_rows()
        rows += long_stroke_rows(195, 190, 12, 600)
        rows += long_stroke_rows(620, 610, 12, 900, dabs=False,
                                 first_frame=120)
        directory = os.path.join(self.temp.name, "run-08")
        write_run(directory, rows, meta())
        result = analyze_latency.guard_directory(directory)
        self.assertFalse(result["ok"])
        self.assertEqual(result["dabs"], 12)
        self.assertEqual(result["dabs_per_stroke"], [12, 0])
        self.assertTrue(any("too few dabs in stroke 2" in reason
                            for reason in result["reasons"]), result["reasons"])

    def test_guard_accepts_many_dabs_in_every_stroke(self):
        rows = hover_rows()
        rows += long_stroke_rows(195, 190, 12, 600)
        rows += long_stroke_rows(620, 610, 12, 900, first_frame=120)
        directory = os.path.join(self.temp.name, "run-09")
        write_run(directory, rows, meta())
        result = analyze_latency.guard_directory(directory)
        self.assertTrue(result["ok"], result["reasons"])
        self.assertEqual(result["dabs_per_stroke"], [12, 12])

    def test_paired_median_difference_uses_the_run_order(self):
        directories = []
        for index, (condition, latency) in enumerate(
                (("on", 25), ("off", 21), ("on", 25), ("off", 21))):
            directory = os.path.join(self.temp.name, "run-1%d" % index)
            write_run(directory, hover_rows() + ink_stroke_rows(latency_ms=latency),
                      meta(condition=condition))
            directories.append(directory)
        results = [analyze_latency.collect(analyze_latency.load_run(directory))
                   for directory in directories]
        paired = analyze_latency.paired_comparisons(results, ("ink",))
        interval = paired["ink"]["input_to_present"]
        self.assertEqual(interval["pairs"], 2)
        self.assertAlmostEqual(interval["on_median"], 25.0)
        self.assertAlmostEqual(interval["off_median"], 21.0)
        self.assertAlmostEqual(interval["mean"], 4.0)
        self.assertEqual(interval["verdict"], "regression")

    def test_paired_print_labels_agree_with_the_interval(self):
        directories = []
        for index, (condition, latency) in enumerate(
                (("on", 25), ("off", 21), ("on", 25), ("off", 21))):
            directory = os.path.join(self.temp.name, "run-3%d" % index)
            write_run(directory, hover_rows() + ink_stroke_rows(latency_ms=latency),
                      meta(condition=condition))
            directories.append(directory)
        results = [analyze_latency.collect(analyze_latency.load_run(directory))
                   for directory in directories]
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            analyze_latency.print_paired(results, ["on", "off"])
        text = output.getvalue()
        self.assertIn("difference = on - off", text)
        self.assertIn("on= 25.00 off= 21.00 pairs=2 diff= +4.00", text)
        self.assertNotIn("on= 21.00 off= 25.00", text)

    def test_group_env_pairs_the_environment_values(self):
        # The child-window comparison keeps prediction off in both arms and
        # alternates LIBREPAINT_CANVAS_CHILD_WINDOW; the pairing must use the
        # environment value, not the condition.
        directories = []
        for index, (window, latency) in enumerate(
                (("1", 25), ("0", 21), ("1", 25), ("0", 21))):
            directory = os.path.join(self.temp.name, "run-2%d" % index)
            write_run(directory, hover_rows() + ink_stroke_rows(latency_ms=latency),
                      meta(condition="off", prediction="0",
                           **{"env.LIBREPAINT_CANVAS_CHILD_WINDOW": window}))
            directories.append(directory)
        results = [analyze_latency.collect(analyze_latency.load_run(directory))
                   for directory in directories]
        paired = analyze_latency.paired_comparisons(
            results, ("ink",), "LIBREPAINT_CANVAS_CHILD_WINDOW", ("0", "1"))
        interval = paired["ink"]["input_to_present"]
        self.assertEqual(interval["pairs"], 2)
        self.assertAlmostEqual(interval["off_median"], 21.0)
        self.assertAlmostEqual(interval["on_median"], 25.0)
        self.assertAlmostEqual(interval["mean"], 4.0)
        self.assertEqual(
            analyze_latency.group_of(results[0], "LIBREPAINT_CANVAS_CHILD_WINDOW"), "1")

    def test_paired_groups_keep_the_first_pair_when_more_are_given(self):
        directories = []
        for index, (window, latency) in enumerate(
                (("1", 25), ("0", 21), ("1", 25), ("0", 21))):
            directory = os.path.join(self.temp.name, "run-4%d" % index)
            write_run(directory, hover_rows() + ink_stroke_rows(latency_ms=latency),
                      meta(condition="off", prediction="0",
                           **{"env.LIBREPAINT_CANVAS_CHILD_WINDOW": window}))
            directories.append(directory)
        results = [analyze_latency.collect(analyze_latency.load_run(directory))
                   for directory in directories]
        paired = analyze_latency.paired_comparisons(
            results, ("ink",), "LIBREPAINT_CANVAS_CHILD_WINDOW",
            ("0", "1", "2"))
        interval = paired["ink"]["input_to_present"]
        self.assertEqual(interval["pairs"], 2)
        self.assertAlmostEqual(interval["off_median"], 21.0)
        self.assertAlmostEqual(interval["on_median"], 25.0)

    def test_guard_accepts_front_buffer_finishes_without_presents(self):
        directory = os.path.join(self.temp.name, "run-30")
        write_run(directory, front_buffer_stroke_rows(),
                  meta(**{"env.LIBREPAINT_ANDROID_FRONT_BUFFER": "1"}))
        result = analyze_latency.guard_directory(directory)
        self.assertTrue(result["ok"], result["reasons"])

    def test_guard_rejects_a_front_buffer_run_without_finishes(self):
        directory = os.path.join(self.temp.name, "run-31")
        write_run(directory, front_buffer_stroke_rows(finish_marks=False),
                  meta(**{"env.LIBREPAINT_ANDROID_FRONT_BUFFER": "1"}))
        result = analyze_latency.guard_directory(directory)
        self.assertFalse(result["ok"])
        self.assertIn("no front buffer finishes", result["reasons"])

    def test_guard_rejects_a_front_buffer_run_without_the_switch_back(self):
        directory = os.path.join(self.temp.name, "run-32")
        write_run(directory, front_buffer_stroke_rows(mode_marks=False),
                  meta(**{"env.LIBREPAINT_ANDROID_FRONT_BUFFER": "1"}))
        result = analyze_latency.guard_directory(directory)
        self.assertFalse(result["ok"])
        self.assertIn("the canvas did not switch to the single buffer and back",
                      result["reasons"])

    def test_guard_detects_abort(self):
        logcat = "12-07 02:07:31.735 16918 16918 F libc: Fatal signal 6 (SIGABRT), code -1 (SI_QUEUE)\n"
        with open(os.path.join(self.run_dir, "logcat.txt"), "w", encoding="utf-8") as handle:
            handle.write(logcat)
        result = analyze_latency.guard_directory(self.run_dir)
        self.assertFalse(result["ok"])
        self.assertTrue(any(reason.startswith("abort:") for reason in result["reasons"]))

    def test_guard_detects_too_few_dabs(self):
        rows = [(195 * MS, "stroke_begin", 0, 0, 7)]
        for index in range(30):
            rows.append(((200 + index) * MS, "android_ink_input", 0, 0,
                         (190 + index) * MS))
        rows += [
            (201 * MS, "stroke_paint", 0, 0, 0),
            (202 * MS, "projection_update", 0, 0, 0),
            (203 * MS, "paintgl_begin", 0, 0, 0),
            (204 * MS, "stroke_dab", 0, 0, 0),
        ]
        rows += frame_rows(50, 205, 215, 205.5)
        rows.append((400 * MS, "qt_event", 4, 0, 0))
        directory = os.path.join(self.temp.name, "run-05")
        write_run(directory, rows, meta())
        result = analyze_latency.guard_directory(directory)
        self.assertFalse(result["ok"])
        self.assertTrue(any("too few dabs" in reason for reason in result["reasons"]))

    def test_warmup_excluded_uses_the_real_selection(self):
        warm = os.path.join(self.temp.name, "run-00")
        write_run(warm, hover_rows() + ink_stroke_rows(), meta(warmup="1"))
        runs = analyze_latency.select_runs([warm, self.run_dir])
        self.assertEqual([run["name"] for run in runs], ["run-01"])

    def test_excluded_run_is_skipped(self):
        directory = os.path.join(self.temp.name, "run-06")
        write_run(directory, hover_rows() + ink_stroke_rows(),
                  meta(excluded="1", exclude_reason="abort"))
        runs = analyze_latency.select_runs([directory, self.run_dir])
        self.assertEqual([run["name"] for run in runs], ["run-01"])

    def test_link_stats_pool(self):
        result = analyze_latency.collect(analyze_latency.load_run(self.run_dir))
        stats = analyze_latency.pooled([result, result], "hover",
                                       analyze_latency.HOVER_LINKS)
        self.assertEqual(stats["input_to_delivery"]["n"], 2)
        self.assertEqual(stats["input_to_delivery"]["p50"], 10.0)

    def test_stroke_anomaly_when_projection_stops_before_the_last_paint(self):
        directory = os.path.join(self.temp.name, "run-07")
        rows = [
            (195 * MS, "stroke_begin", 0, 0, 7),
            (200 * MS, "android_ink_input", 0, 0, 190 * MS),
            (201 * MS, "stroke_paint", 0, 0, 0),
            (202 * MS, "projection_update", 0, 0, 0),
            (300 * MS, "stroke_paint", 0, 0, 0),
            (310 * MS, "qt_event", 4, 0, 0),
        ]
        write_run(directory, rows, meta())
        write_strokes(os.path.join(directory, "strokes.json"), 1)
        run = analyze_latency.load_run(directory)
        differences, anomalies = analyze_latency.stroke_anomalies(run)
        self.assertEqual(len(differences), 1)
        self.assertAlmostEqual(differences[0][1], 98.0)
        self.assertTrue(any("98.0 ms" in line for line in anomalies))

    def test_stroke_anomaly_when_the_recorded_count_differs(self):
        directory = os.path.join(self.temp.name, "run-08")
        write_run(directory, hover_rows() + ink_stroke_rows(), meta())
        write_strokes(os.path.join(directory, "strokes.json"), 2)
        run = analyze_latency.load_run(directory)
        _differences, anomalies = analyze_latency.stroke_anomalies(run)
        self.assertIn("recorded 1 strokes, sent 2", anomalies)

    def test_stroke_without_anomaly_keeps_the_difference(self):
        run = analyze_latency.load_run(self.run_dir)
        differences, anomalies = analyze_latency.stroke_anomalies(run)
        self.assertEqual(anomalies, [])
        self.assertEqual(len(differences), 1)
        self.assertAlmostEqual(differences[0][1], -1.0)


if __name__ == "__main__":
    unittest.main()
