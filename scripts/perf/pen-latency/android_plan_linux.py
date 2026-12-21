#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay an Android pen recording on Linux at the same document positions.

The Android recording is a --plan of getevent_to_plan.py in the raw
coordinates of the Android pen. The Android session's latency.csv and
getevent.txt give the raw-to-document transform: every stroke_drawn row holds
the document position and the kernel time of its input, and getevent.txt
holds the raw position at that kernel time. On Linux a virtual pen tablet
(virtual_tablet.py) draws the same document positions, pressure and tilt at
the same times: two taps at known screen fractions give the
screen-to-document transform from their stroke_begin rows.

The application is LibrePaint with the environment of presentation_inject.py
--librepaint (fresh home, KRITARC, white canvas, probe.csv). inject.csv holds
every injected report with its CLOCK_MONOTONIC time and document position.

Usage: android_plan_linux.py --plan PLAN --getevent GETEVENT --latency CSV
                             --out DIR [--settle S] -- COMMAND [ARGS...]
"""

import argparse
import json
import os
import signal
import subprocess
import sys
import time

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
sys.path.insert(0, os.path.join(here, "..", "android-predict"))
import presentation_inject as pi  # noqa: E402
import getevent_to_plan as g2p  # noqa: E402

vt = pi.vt
EV_KEY, EV_ABS, EV_SYN = 0x1, 0x3, 0x0
BTN_TOOL_PEN, BTN_TOUCH = 0x140, 0x14a
ABS_X, ABS_Y, ABS_PRESSURE, ABS_TILT_X, ABS_TILT_Y = 0x0, 0x1, 0x18, 0x1a, 0x1b
RAW_PRESSURE_MAX = 4095.0


def plan_frames(path):
    """Return [(t_ms, state)] after every inject of the plan; state holds the pen axes."""
    state = {"x": 0, "y": 0, "p": 0, "tx": 0, "ty": 0, "touch": 0, "near": 0}
    frames = []
    t = 0
    first = True
    with open(path) as handle:
        for line in handle:
            if not line.strip():
                continue
            command = json.loads(line)
            if command["command"] == "delay":
                if not first:
                    t += int(command["duration"])
                continue
            if command["command"] != "inject":
                continue
            first = False
            events = command["events"]
            for k in range(0, len(events), 3):
                kind, code, value = int(events[k], 0), int(events[k + 1], 0), int(events[k + 2])
                if kind == EV_ABS:
                    key = {ABS_X: "x", ABS_Y: "y", ABS_PRESSURE: "p", ABS_TILT_X: "tx", ABS_TILT_Y: "ty"}.get(code)
                    if key:
                        state[key] = value
                elif kind == EV_KEY and code == BTN_TOUCH:
                    state["touch"] = value
                elif kind == EV_KEY and code == BTN_TOOL_PEN:
                    state["near"] = value
            frames.append((t, dict(state)))
    return frames


def raw_to_doc(getevent_path, latency_path):
    """Fit doc = (ax*rx + bx*ry + cx, ay*rx + by*ry + cy) from stroke_drawn rows."""
    events = g2p.extract_device_events(open(getevent_path).read(), "sec_e-pen")
    raw = []  # (kernel ns, x, y) after every SYN_REPORT
    x = y = None
    for event in events:
        if event.type_code == EV_ABS and event.code == ABS_X:
            x = event.value
        elif event.type_code == EV_ABS and event.code == ABS_Y:
            y = event.value
        elif event.type_code == EV_SYN and x is not None and y is not None:
            raw.append((int(event.time * 1_000_000_000), x, y))
    by_time = {t: (rx, ry) for t, rx, ry in raw}
    times = sorted(by_time)
    pairs = []
    import bisect
    with open(latency_path) as handle:
        for line in handle:
            f = line.split(",")
            if len(f) < 5 or f[1] != "stroke_drawn":
                continue
            t = int(f[4])
            i = bisect.bisect_left(times, t)
            best = None
            for j in (i - 1, i):
                if 0 <= j < len(times) and (best is None or abs(times[j] - t) < abs(best - t)):
                    best = times[j]
            if best is not None and abs(best - t) < 500_000:
                rx, ry = by_time[best]
                pairs.append((rx, ry, float(f[2]), float(f[3])))
    if len(pairs) < 100:
        raise SystemExit("only %d stroke_drawn rows match a getevent report" % len(pairs))

    def solve(target):
        # least squares for d = a*rx + b*ry + c, normal equations 3x3
        s = [[0.0] * 4 for _ in range(3)]
        for rx, ry, dx, dy in pairs:
            v = (rx, ry, 1.0)
            d = dx if target == 0 else dy
            for r in range(3):
                for c in range(3):
                    s[r][c] += v[r] * v[c]
                s[r][3] += v[r] * d
        for col in range(3):
            pivot = max(range(col, 3), key=lambda r: abs(s[r][col]))
            s[col], s[pivot] = s[pivot], s[col]
            for r in range(3):
                if r != col:
                    factor = s[r][col] / s[col][col]
                    for c in range(col, 4):
                        s[r][c] -= factor * s[col][c]
        return [s[r][3] / s[r][r] for r in range(3)]

    fx, fy = solve(0), solve(1)
    residual = sorted(((fx[0] * rx + fx[1] * ry + fx[2] - dx) ** 2 + (fy[0] * rx + fy[1] * ry + fy[2] - dy) ** 2) ** 0.5
                      for rx, ry, dx, dy in pairs)
    return fx, fy, len(pairs), residual[len(residual) // 2], residual[int(len(residual) * 0.95)]


class Pen:
    def __init__(self):
        self.fd = vt.create()
        self.rows = []

    def send(self, fx, fy, pressure, tilt_x, tilt_y, touch, near, doc=(0.0, 0.0)):
        if near is not None:
            vt.emit(self.fd, EV_KEY, BTN_TOOL_PEN, near)
        vt.emit(self.fd, EV_ABS, ABS_X, int(min(max(fx, 0.0), 1.0) * vt.MAX_XY))
        vt.emit(self.fd, EV_ABS, ABS_Y, int(min(max(fy, 0.0), 1.0) * vt.MAX_XY))
        vt.emit(self.fd, EV_ABS, ABS_PRESSURE, int(pressure * vt.MAX_PRESSURE))
        vt.emit(self.fd, EV_ABS, ABS_TILT_X, int(tilt_x))
        vt.emit(self.fd, EV_ABS, ABS_TILT_Y, int(tilt_y))
        vt.emit(self.fd, EV_KEY, BTN_TOUCH, touch)
        now = time.monotonic_ns()
        vt.emit(self.fd, EV_SYN, 0, 0)
        self.rows.append((now, doc[0], doc[1], touch, pressure))

    def close(self):
        vt.fcntl.ioctl(self.fd, vt.UI_DEV_DESTROY)
        os.close(self.fd)


def tap(pen, fx, fy):
    pen.send(fx, fy, 0.0, 0, 0, 0, 1)
    time.sleep(0.1)
    for _ in range(3):
        pen.send(fx, fy, 0.8, 0, 0, 1, None)
        time.sleep(0.02)
    pen.send(fx, fy, 0.0, 0, 0, 0, None)
    time.sleep(0.1)
    pen.send(fx, fy, 0.0, 0, 0, 0, 0)
    time.sleep(0.6)


def stroke_begins(log_path, after_ns):
    found = []
    for t, event, x, y, _ in pi.read_probe(log_path):
        if event == "stroke_begin" and t > after_ns:
            found.append((x, y))
    return found


def calibrate(pen, log_path):
    """Return (sx, ox, sy, oy) with doc = s * fraction + o, from two taps."""
    points = [(0.40, 0.40), (0.60, 0.60)]
    docs = []
    for fx, fy in points:
        start = time.monotonic_ns()
        tap(pen, fx, fy)
        time.sleep(0.5)
        begins = stroke_begins(log_path, start)
        if not begins:
            raise SystemExit("no stroke_begin for the tap at %.2f,%.2f" % (fx, fy))
        docs.append(begins[0])
    sx = (docs[1][0] - docs[0][0]) / (points[1][0] - points[0][0])
    sy = (docs[1][1] - docs[0][1]) / (points[1][1] - points[0][1])
    return sx, docs[0][0] - sx * points[0][0], sy, docs[0][1] - sy * points[0][1]


def main(argv):
    split = argv.index("--")
    parser = argparse.ArgumentParser()
    parser.add_argument("--plan", required=True)
    parser.add_argument("--getevent", required=True)
    parser.add_argument("--latency", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--settle", type=float, default=60.0)
    parser.add_argument("--keep-home", action="store_true")
    args = parser.parse_args(argv[:split])
    command = argv[split + 1:]
    # Qt ignores relative XDG_* paths, so the measurement home is absolute.
    args.out = os.path.abspath(args.out)

    fx, fy, n, med, p95 = raw_to_doc(args.getevent, args.latency)
    print("raw->doc pairs=%d residual_px p50=%.2f p95=%.2f" % (n, med, p95))
    frames = plan_frames(args.plan)

    os.makedirs(args.out, exist_ok=True)
    work = os.path.join(args.out, "work")
    if args.keep_home and os.path.isdir(os.path.join(work, "home")):
        # A second start in the same home: the resource database and the
        # first-start setup of the previous start stay; kritarc is rewritten.
        with open(os.path.join(work, "home", "config", "librepaintrc"), "w") as handle:
            handle.write(os.environ.get("KRITARC", pi.DEFAULT_KRITARC))
        canvas = os.path.join(work, "canvas.png")
        env = dict(pi.session_environment(), HOME=os.path.join(work, "home"),
                   XDG_CONFIG_HOME=os.path.join(work, "home", "config"),
                   XDG_DATA_HOME=os.path.join(work, "data"),
                   LIBREPAINT_LATENCY_LOG=os.path.join(args.out, "probe.csv"))
    else:
        env, canvas = pi.librepaint_environment(pi.session_environment(), args.out, work)
    log_path = env["LIBREPAINT_LATENCY_LOG"]
    pen = Pen()
    app = None
    try:
        time.sleep(1.5)
        with open(os.path.join(args.out, "app.log"), "w") as app_log:
            app = subprocess.Popen(command + [canvas], env=env, stdout=app_log, stderr=subprocess.STDOUT,
                                   stdin=subprocess.DEVNULL, start_new_session=True)
        time.sleep(args.settle)
        if app.poll() is not None:
            raise SystemExit("the application exited before the measurement")
        sx, ox, sy, oy = calibrate(pen, log_path)
        print("screen->doc sx=%.1f ox=%.1f sy=%.1f oy=%.1f" % (sx, ox, sy, oy))
        pen.rows.clear()
        start = time.monotonic_ns() + 200_000_000
        near = 0
        for t_ms, s in frames:
            dx = fx[0] * s["x"] + fx[1] * s["y"] + fx[2]
            dy = fy[0] * s["x"] + fy[1] * s["y"] + fy[2]
            target = start + t_ms * 1_000_000
            while True:
                left = target - time.monotonic_ns()
                if left <= 0:
                    break
                time.sleep(min(left, 2_000_000) / 1e9 if left > 300_000 else 0)
            changed = s["near"] if s["near"] != near else None
            near = s["near"]
            pen.send((dx - ox) / sx, (dy - oy) / sy, s["p"] / RAW_PRESSURE_MAX,
                     s["tx"], s["ty"], s["touch"], changed, (dx, dy))
        time.sleep(1.0)
    finally:
        if app is not None and app.poll() is None:
            os.killpg(app.pid, signal.SIGTERM)
            try:
                app.wait(10)
            except subprocess.TimeoutExpired:
                os.killpg(app.pid, signal.SIGKILL)
        pen.close()
    with open(os.path.join(args.out, "inject.csv"), "w") as handle:
        handle.write("time_ns,doc_x,doc_y,touch,pressure\n")
        for t, x, y, touch, pressure in pen.rows:
            handle.write("%d,%.2f,%.2f,%d,%.4f\n" % (t, x, y, touch, pressure))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
