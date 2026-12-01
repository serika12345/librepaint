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

Needs write access to /dev/uinput and only the standard library.

Usage: presentation_inject.py --out OUT --name NAME [--runs N] [--rate HZ]
                              [--speed PX_PER_MS] [--rows N] [--settle S]
                              -- COMMAND [ARGS...]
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

PRESSURE = 0.5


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


def last_input(log_path, after_ns):
    """Return (x, y) of the newest input the application logged after after_ns."""
    found = None
    with open(log_path) as handle:
        for line in handle:
            f = line.strip().split(",")
            if f[0] == "input" and int(f[1]) > after_ns:
                found = (float(f[3]), float(f[4]))
    return found


def calibrate(pen, log_path):
    """Map screen fractions to canvas coordinates from two hover positions."""
    points = []
    for fx, fy in ((0.40, 0.40), (0.60, 0.60)):
        start = time.monotonic_ns()
        for step in range(30):
            pen.report(fx + 0.0005 * (step % 2), fy, False)
            time.sleep(0.01)
        time.sleep(0.3)
        local = last_input(log_path, start)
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


def run_once(args, command, env, directory):
    os.makedirs(directory, exist_ok=True)
    log_path = os.path.join(directory, "reference.log")
    pen = Pen()
    app = None
    try:
        time.sleep(1.5)  # the compositor opens the new device, as a plugged-in tablet
        app_env = dict(env, REFERENCE_LOG=log_path)
        with open(os.path.join(directory, "app.log"), "w") as app_log:
            app = subprocess.Popen(command, env=app_env, stdout=app_log, stderr=subprocess.STDOUT,
                                   stdin=subprocess.DEVNULL, start_new_session=True)
        time.sleep(args.settle)
        if app.poll() is not None:
            raise SystemExit("the application exited before the measurement")
        mapping = calibrate(pen, log_path)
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
    result = analyze(pen.rows, log_path)
    result.update({"mapping": mapping, "rate": args.rate, "speed": args.speed,
                   "desktop": env.get("XDG_CURRENT_DESKTOP", ""), "command": command})
    with open(os.path.join(directory, "result.json"), "w") as handle:
        json.dump(result, handle, indent=1)
    return result


def main(argv):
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
    args = parser.parse_args(argv[:split])
    command = argv[split + 1:]
    env = session_environment()
    stamp = time.strftime("%Y%m%d-%H%M%S")
    for n in range(1, args.runs + 1):
        directory = os.path.join(args.out, "%s-%s-%d" % (args.name, stamp, n))
        r = run_once(args, command, env, directory)
        line = ["%s presented=%d discarded=%d" % (directory, r["presented"], r["discarded"])]
        for phase in ("hover", "ink"):
            s = r[phase]["inject_to_presented"]
            if s["n"]:
                line.append("%s %.1f/%.1f ms (n=%d, receive %.1f)" % (
                    phase, s["p50"], s["p95"], s["n"], r[phase]["inject_to_receive"]["p50"]))
        print("  ".join(line), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
