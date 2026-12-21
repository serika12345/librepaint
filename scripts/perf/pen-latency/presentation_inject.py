#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure input-to-display latency from Wayland presentation feedback.

Works on any Wayland compositor (mutter, KWin) because it needs neither a
compositor API nor a screen capture. A virtual pen tablet made through
/dev/uinput feeds the input, so it reaches the compositor through libinput
like a real tablet. The application under test writes REFERENCE_LOG in the
format of presentation_check.py: every input it receives, every commit with
the newest input it drew, and the wp_presentation time of every frame
(wayland_reference_app.c and scripts/perf/wgpu-embed write it).

One run starts the application, finds where its canvas lies on the screen
from two hover positions, draws the trajectory, stops the application and
writes into OUT/<name>-<n>/:

- inject.csv: every injected report (CLOCK_MONOTONIC), the format of
  capture_analyze.read_inject;
- reference.log and app.log of the application;
- result.json: for hover and ink, the injected report to presented time of
  every presented frame, and its parts (to the application receiving it, and
  from there to presented).

The trajectory per row: a hover pass left to right, then a pressed stroke
left to right on the next line. Rows are spaced over the middle of the
canvas.

With --librepaint the application is LibrePaint: every run gets a fresh home
with the kritarc of run-linux.sh (KRITARC overrides it), opens the white
canvas of canvas.py (its path is appended to COMMAND) and writes probe.csv
through LIBREPAINT_LATENCY_LOG. The probe's present_* rows
(KisWaylandPresentationProbe) take the place of the presented lines. A frame
shows, for hover, the newest qt_tablet_move before its paint, and for ink,
the newest sample whose stroke_dirty_issued reached a projection_update before
its paint. The time in that row counts milliseconds from KisToolFreehandHelper's
initPaint, which runs right after the stroke_begin row and several milliseconds
after the press arrives; it is the time the move was handled, so it selects the
qt_tablet_move handled then and the injected row before that move (ink_shown).

Needs write access to /dev/uinput and only the standard library.

Usage: presentation_inject.py --out OUT --name NAME [--runs N] [--rate HZ]
                              [--speed PX_PER_MS] [--rows N] [--settle S]
                              [--librepaint]
                              -- COMMAND [ARGS...]
       presentation_inject.py --analyze RUN_DIR...   (LibrePaint runs again)
"""

import argparse
import json
import os
import signal
import statistics
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "ui-check"))
import virtual_tablet as vt  # noqa: E402

# INJECT_PRESSURE sets the pressure of the pressed stroke (0..1).
PRESSURE = float(os.environ.get("INJECT_PRESSURE", "0.5"))
DEFAULT_KRITARC = "newCursorStyle=0\nnewOutlineStyle=2\nfpsLimit=100\n"
INK_MATCH_MS = 2.5


def session_environment():
    """Return the graphical session's environment for a process started over ssh."""
    env = dict(os.environ)
    uid = os.getuid()
    env.setdefault("XDG_RUNTIME_DIR", "/run/user/%d" % uid)
    env.setdefault("DBUS_SESSION_BUS_ADDRESS", "unix:path=/run/user/%d/bus" % uid)
    shown = subprocess.run(["systemctl", "--user", "show-environment"], capture_output=True, text=True, check=True)
    for line in shown.stdout.splitlines():
        key, _, value = line.partition("=")
        if key in ("WAYLAND_DISPLAY", "DISPLAY", "XAUTHORITY", "XDG_CURRENT_DESKTOP", "XDG_SESSION_TYPE"):
            env[key] = value
    if "WAYLAND_DISPLAY" not in env:
        raise SystemExit("the graphical session has no WAYLAND_DISPLAY")
    return env


class Pen:
    """The virtual tablet; every report is logged with its CLOCK_MONOTONIC time."""

    def __init__(self):
        self.fd = vt.create()
        self.rows = []
        self.in_proximity = False

    def report(self, fx, fy, touch, phase="", band="", local=(0.0, 0.0)):
        if not self.in_proximity:
            vt.emit(self.fd, vt.EV_KEY, vt.BTN_TOOL_PEN, 1)
            self.in_proximity = True
        vt.emit(self.fd, vt.EV_ABS, vt.ABS_X, int(fx * vt.MAX_XY))
        vt.emit(self.fd, vt.EV_ABS, vt.ABS_Y, int(fy * vt.MAX_XY))
        vt.emit(self.fd, vt.EV_ABS, vt.ABS_PRESSURE, int((PRESSURE if touch else 0.0) * vt.MAX_PRESSURE))
        vt.emit(self.fd, vt.EV_KEY, vt.BTN_TOUCH, 1 if touch else 0)
        now = time.monotonic_ns()
        vt.emit(self.fd, vt.EV_SYN, vt.SYN_REPORT, 0)
        if phase:
            self.rows.append((now, phase, band, local[0], local[1], touch))

    def leave(self):
        vt.emit(self.fd, vt.EV_KEY, vt.BTN_TOOL_PEN, 0)
        vt.emit(self.fd, vt.EV_SYN, vt.SYN_REPORT, 0)
        self.in_proximity = False

    def close(self):
        vt.fcntl.ioctl(self.fd, vt.UI_DEV_DESTROY)
        os.close(self.fd)


def read_probe(path):
    """Return the probe rows (ns, event, x, y, extra); the probe clock is CLOCK_MONOTONIC."""
    rows = []
    with open(path) as handle:
        for line in handle:
            f = line.strip().split(",")
            if len(f) < 5 or not f[0].isdigit():
                continue
            rows.append((int(f[0]), f[1], float(f[2]), float(f[3]), int(f[4])))
    return rows


def last_input(log_path, after_ns, probe=False):
    """Return (x, y) of the newest input the application logged after after_ns."""
    found = None
    if probe:
        if os.path.exists(log_path):
            for t, event, x, y, _ in read_probe(log_path):
                if event == "qt_tablet_move" and t > after_ns:
                    found = (x, y)
        return found
    with open(log_path) as handle:
        for line in handle:
            f = line.strip().split(",")
            if f[0] == "input" and int(f[1]) > after_ns:
                found = (float(f[3]), float(f[4]))
    return found


def calibrate(pen, log_path, probe=False):
    """Map screen fractions to canvas coordinates from two hover positions."""
    points = []
    for fx, fy in ((0.40, 0.40), (0.60, 0.60)):
        start = time.monotonic_ns()
        for step in range(30):
            pen.report(fx + 0.0005 * (step % 2), fy, False)
            time.sleep(0.01)
        # The probe writes its rows every 500 ms.
        time.sleep(1.2 if probe else 0.3)
        local = last_input(log_path, start, probe)
        if local is None:
            raise SystemExit("the application logged no input at the screen fraction %.2f,%.2f" % (fx, fy))
        points.append(((fx, fy), local))
    (fx0, fy0), (x0, y0) = points[0]
    (fx1, fy1), (x1, y1) = points[1]
    ax, ay = (x1 - x0) / (fx1 - fx0), (y1 - y0) / (fy1 - fy0)
    return {"ax": ax, "bx": x0 - ax * fx0, "ay": ay, "by": y0 - ay * fy0}


def draw(pen, mapping, rows, rate, speed):
    period = 1.0 / rate
    step_px = speed * period * 1000

    def fraction(x, y):
        return (x - mapping["bx"]) / mapping["ax"], (y - mapping["by"]) / mapping["ay"]

    # The screen from 30 % to 70 % on both axes, in canvas coordinates.
    xa = mapping["bx"] + mapping["ax"] * 0.30
    xb = mapping["bx"] + mapping["ax"] * 0.70
    ya = mapping["by"] + mapping["ay"] * 0.30
    yb = mapping["by"] + mapping["ay"] * 0.70
    gap = (yb - ya) / max(1, rows)
    for k in range(rows):
        for phase, y, touch in (("hover", ya + gap * k, False), ("ink", ya + gap * k + gap / 2, True)):
            band = "%s%d" % (phase, k)
            pen.report(*fraction(xa, y), False)
            time.sleep(0.3)
            t = time.monotonic()
            x = xa
            while x <= xb:
                pen.report(*fraction(x, y), touch, phase, band, (x, y))
                x += step_px
                t += period
                time.sleep(max(0.0, t - time.monotonic()))
            pen.report(*fraction(xb, y), False)
            time.sleep(0.3)
    pen.leave()


def read_reference(path):
    inputs, commits, presented, discarded = {}, {}, {}, 0
    with open(path) as handle:
        for line in handle:
            f = line.strip().split(",")
            if f[0] == "input":
                inputs[int(f[1])] = f[2]
            elif f[0] == "commit":
                commits[int(f[2])] = (int(f[1]), int(f[3]))
            elif f[0] == "presented":
                presented[int(f[1])] = int(f[2])
            elif f[0] == "discarded":
                discarded += 1
    return inputs, commits, presented, discarded


def analyze(rows, reference_path):
    import bisect

    times = [r[0] for r in rows]
    phases = [r[1] for r in rows]
    inputs, commits, presented, discarded = read_reference(reference_path)
    result = {"presented": len(presented), "discarded": discarded}
    parts = {p: {"inject_to_presented": [], "inject_to_receive": [], "receive_to_presented": []}
             for p in ("hover", "ink")}
    for frame, when in sorted(presented.items()):
        _commit_ns, input_ns = commits.get(frame, (None, 0))
        if not input_ns:
            continue
        i = bisect.bisect_right(times, input_ns) - 1
        if i < 0 or input_ns - times[i] > 50_000_000:
            continue
        kind = inputs.get(input_ns, "")
        phase = phases[i]
        if (phase == "ink") != (kind in ("press", "drag")):
            continue
        parts[phase]["inject_to_presented"].append((when - times[i]) / 1e6)
        parts[phase]["inject_to_receive"].append((input_ns - times[i]) / 1e6)
        parts[phase]["receive_to_presented"].append((when - input_ns) / 1e6)
    for phase, values in parts.items():
        result[phase] = {}
        for key, v in values.items():
            v = sorted(v)
            result[phase][key] = {"n": len(v)} if not v else {
                "n": len(v), "p50": statistics.median(v), "p95": v[min(len(v) - 1, int(len(v) * 0.95))]}
    return result


def read_probe_frames(rows):
    """Return the probe's frames as (requests, presented, discarded):
    requests maps the request number to the time of its compose."""
    requests, presented, discarded = {}, {}, 0
    for t, event, x, _y, extra in rows:
        if event == "present_request":
            requests[int(x)] = t
        elif event == "present_feedback":
            presented[int(x)] = extra
        elif event == "present_discarded":
            discarded += 1
    return requests, presented, discarded


def ink_shown(rows, probe_rows):
    """Return (projection_update time, injected row index, stroke_dirty_issued row)
    for every stroke_dirty_issued of an ink row, sorted by the projection time.

    The event time of a stroke_dirty_issued row (extra) counts whole
    milliseconds from the newest stroke_begin, and the stroke handles each move
    right after its qt_tablet_move row, so the painted point is the move
    handled nearest to stroke_begin + extra + 0.5 ms and the injected row is
    the newest one before that move.
    """
    import bisect

    times = [r[0] for r in rows]
    phases = ["ink" if r[5] else "hover" for r in rows]
    bands = [r[2] for r in rows]
    begins = [t for t, e, *_ in probe_rows if e == "stroke_begin"]
    moves = [t for t, e, *_ in probe_rows if e in ("qt_tablet_move", "qt_mouse_move")]
    projections = [t for t, e, *_ in probe_rows if e == "projection_update"]
    shown = []
    for row in probe_rows:
        t, e, _x, _y, extra = row
        if e != "stroke_dirty_issued":
            continue
        b = bisect.bisect_right(begins, t) - 1
        if b < 0:
            continue
        handled = begins[b] + extra * 1_000_000 + 500_000
        m = bisect.bisect_left(moves, handled)
        candidates = [moves[c] for c in (m - 1, m) if 0 <= c < len(moves)]
        if not candidates:
            continue
        move = min(candidates, key=lambda c: abs(c - handled))
        if abs(move - handled) > INK_MATCH_MS * 1_000_000 or move > t:
            continue
        k = bisect.bisect_right(times, move) - 1
        i = bisect.bisect_right(times, t) - 1
        if k < 0 or i < 0 or phases[k] != "ink" or bands[k] != bands[i] or move - times[k] > 50_000_000:
            continue
        p = bisect.bisect_left(projections, t)
        if p < len(projections):
            shown.append((projections[p], k, row))
    shown.sort()
    return shown


def analyze_probe(rows, probe_rows):
    """The analysis of analyze() for LibrePaint's probe.csv (see the module docstring)."""
    import bisect

    # A row is ink when the pen (or the mouse button) is down, so the rows of
    # capture_analyze.read_inject (mutter_capture.py runs) work as well.
    times = [r[0] for r in rows]
    phases = ["ink" if r[5] else "hover" for r in rows]
    bands = [r[2] for r in rows]
    requests, presented, discarded = read_probe_frames(probe_rows)
    clocks = sorted({extra for _, e, _, _, extra in probe_rows if e == "present_clock"})
    result = {"presented": len(presented), "discarded": discarded,
              "unanswered": len(set(requests) - set(presented)) - discarded, "clock": clocks}
    paints = [t for t, e, *_ in probe_rows if e == "paintgl_begin"]
    hovers = [(t, int(extra)) for t, e, _, _, extra in probe_rows if e in ("qt_tablet_move", "qt_mouse_move")]
    hover_times = [t for t, _ in hovers]

    # Ink: every stroke_dirty_issued names its newest sample; the frames painted
    # after the first projection_update that follows it show that sample.
    shown = [(when, k) for when, k, _ in ink_shown(rows, probe_rows)]
    shown.sort()
    newest_ink, running = [], -1
    for when, k in shown:
        running = max(running, k)
        newest_ink.append((when, running))
    ink_times = [w for w, _ in newest_ink]

    parts = {p: {"inject_to_presented": [], "inject_to_receive": [], "receive_to_presented": []}
             for p in ("hover", "ink")}
    # LibrePaint also repaints without new input (the outline, the status
    # bar), so only the first presented frame that shows an injected row counts.
    shown_first = set()
    for number, when in sorted(presented.items(), key=lambda item: item[1]):
        compose = requests.get(number)
        if compose is None:
            continue
        g = bisect.bisect_right(paints, compose) - 1
        if g < 0:
            continue
        paint = paints[g]
        i = bisect.bisect_right(times, paint) - 1
        if i < 0 or paint - times[i] > 50_000_000:
            continue
        if phases[i] == "hover":
            h = bisect.bisect_right(hover_times, paint) - 1
            if h < 0 or hovers[h][1] != 0:
                continue
            received = hovers[h][0]
            k = bisect.bisect_right(times, received) - 1
            if k < 0 or phases[k] != "hover" or received - times[k] > 50_000_000:
                continue
            if k in shown_first:
                continue
            shown_first.add(k)
            parts["hover"]["inject_to_presented"].append((when - times[k]) / 1e6)
            parts["hover"]["inject_to_receive"].append((received - times[k]) / 1e6)
            parts["hover"]["receive_to_presented"].append((when - received) / 1e6)
        else:
            j = bisect.bisect_right(ink_times, paint) - 1
            if j < 0:
                continue
            k = newest_ink[j][1]
            if bands[k] != bands[i] or k in shown_first:
                continue
            shown_first.add(k)
            parts["ink"]["inject_to_presented"].append((when - times[k]) / 1e6)
    for phase, values in parts.items():
        result[phase] = {}
        for key, v in values.items():
            v = sorted(v)
            result[phase][key] = {"n": len(v)} if not v else {
                "n": len(v), "p50": statistics.median(v), "p95": v[min(len(v) - 1, int(len(v) * 0.95))]}
    return result


def librepaint_environment(env, directory, work):
    """A fresh home with the kritarc of run-linux.sh, the canvas, and the probe log."""
    # Qt ignores relative XDG_CONFIG_HOME and XDG_DATA_HOME values and then
    # reads kritarc from HOME/.config, so every path is made absolute.
    directory = os.path.abspath(directory)
    work = os.path.abspath(work)
    home = os.path.join(work, "home")
    subprocess.run(["rm", "-rf", home], check=True)
    os.makedirs(os.path.join(home, "config"))
    os.makedirs(os.path.join(work, "data"), exist_ok=True)
    with open(os.path.join(home, "config", "librepaintrc"), "w") as handle:
        handle.write(os.environ.get("KRITARC", DEFAULT_KRITARC))
    canvas = os.path.join(work, "canvas.png")
    if not os.path.exists(canvas):
        subprocess.run([sys.executable, "-I", os.path.join(os.path.dirname(os.path.abspath(__file__)), "canvas.py"),
                        canvas], check=True)
    return dict(env, HOME=home, XDG_CONFIG_HOME=os.path.join(home, "config"),
                XDG_DATA_HOME=os.path.join(work, "data"),
                LIBREPAINT_LATENCY_LOG=os.path.join(directory, "probe.csv")), canvas


def run_once(args, command, env, directory):
    os.makedirs(directory, exist_ok=True)
    log_path = os.path.join(directory, "reference.log")
    if args.librepaint:
        env, canvas = librepaint_environment(env, directory, os.path.join(args.out, "work"))
        command = command + [canvas]
        log_path = env["LIBREPAINT_LATENCY_LOG"]
    pen = Pen()
    app = None
    try:
        time.sleep(1.5)  # the compositor opens the new device, as a plugged-in tablet
        app_env = dict(env, REFERENCE_LOG=os.path.join(directory, "reference.log"))
        with open(os.path.join(directory, "app.log"), "w") as app_log:
            app = subprocess.Popen(command, env=app_env, stdout=app_log, stderr=subprocess.STDOUT,
                                   stdin=subprocess.DEVNULL, start_new_session=True)
        time.sleep(args.settle)
        if app.poll() is not None:
            raise SystemExit("the application exited before the measurement")
        mapping = calibrate(pen, log_path, args.librepaint)
        draw(pen, mapping, args.rows, args.rate, args.speed)
        time.sleep(0.5)
    finally:
        if app is not None and app.poll() is None:
            os.killpg(app.pid, signal.SIGTERM)
            try:
                app.wait(5)
            except subprocess.TimeoutExpired:
                os.killpg(app.pid, signal.SIGKILL)
        pen.close()
    with open(os.path.join(directory, "inject.csv"), "w") as handle:
        handle.write("time_ns,phase,band,x,y,pressed\n")
        for t, phase, band, x, y, touch in pen.rows:
            handle.write("%d,%s,%s,%.1f,%.1f,%d\n" % (t, phase, band, x, y, 1 if touch else 0))
    # The probe flushes its last rows when the process exits normally.
    result = analyze_probe(pen.rows, read_probe(log_path)) if args.librepaint else analyze(pen.rows, log_path)
    result.update({"mapping": mapping, "rate": args.rate, "speed": args.speed,
                   "desktop": env.get("XDG_CURRENT_DESKTOP", ""), "command": command})
    with open(os.path.join(directory, "result.json"), "w") as handle:
        json.dump(result, handle, indent=1)
    return result


def reanalyze(directory):
    """Recompute result.json of a LibrePaint run from its inject.csv and probe.csv."""
    with open(os.path.join(directory, "inject.csv")) as handle:
        next(handle)
        rows = []
        for line in handle:
            t, phase, band, x, y, pressed = line.strip().split(",")
            rows.append((int(t), phase, band, float(x), float(y), pressed == "1"))
    with open(os.path.join(directory, "result.json")) as handle:
        result = json.load(handle)
    result.update(analyze_probe(rows, read_probe(os.path.join(directory, "probe.csv"))))
    with open(os.path.join(directory, "result.json"), "w") as handle:
        json.dump(result, handle, indent=1)
    return result


def main(argv):
    if argv[:1] == ["--analyze"]:
        for directory in argv[1:]:
            r = reanalyze(directory)
            print("%s hover %s ink %s" % (directory, r["hover"]["inject_to_presented"], r["ink"]["inject_to_presented"]))
        return 0
    if "--" not in argv:
        raise SystemExit(__doc__)
    split = argv.index("--")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", required=True)
    parser.add_argument("--name", required=True)
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("--rate", type=float, default=240.0)
    parser.add_argument("--speed", type=float, default=0.5, help="canvas pixels per millisecond")
    parser.add_argument("--rows", type=int, default=6)
    parser.add_argument("--settle", type=float, default=4.0)
    parser.add_argument("--librepaint", action="store_true", help="LibrePaint with probe.csv (see above)")
    args = parser.parse_args(argv[:split])
    command = argv[split + 1:]
    env = session_environment()
    stamp = time.strftime("%Y%m%d-%H%M%S")
    for n in range(1, args.runs + 1):
        directory = os.path.join(args.out, "%s-%s-%d" % (args.name, stamp, n))
        r = run_once(args, command, env, directory)
        line = ["%s presented=%d discarded=%d" % (directory, r["presented"], r["discarded"])]
        if args.librepaint:
            line.append("unanswered=%d clock=%s" % (r["unanswered"], r["clock"]))
        for phase in ("hover", "ink"):
            s = r[phase]["inject_to_presented"]
            if s["n"]:
                receive = r[phase]["inject_to_receive"]
                line.append("%s %.1f/%.1f ms (n=%d%s)" % (
                    phase, s["p50"], s["p95"], s["n"],
                    ", receive %.1f" % receive["p50"] if receive["n"] else ""))
        print("  ".join(line), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
