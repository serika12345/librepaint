#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Capture-based pointer latency measurement for GNOME (mutter) sessions.

Opens a mutter RemoteDesktop session with a linked ScreenCast monitor
stream, finds the white canvas in the first captured frame, replays the
trajectory of trajectory.py with absolute pointer motion, and records for
every captured frame the extent of dark pixels in each trajectory band.

Outputs in --out:
- inject.csv: time_ns,phase,band,x,y,pressed (x, y in captured pixels)
- capture.csv: frame_ns,arrival_ns,band,xmin,xmax,dense_xmin,dense_xmax,ymin,ymax,dense_gap

dense_gap is the widest run of columns with fewer than --dense dark pixels
between the first and the last dense column of the band, in captured pixels.
It is empty when the band has no dense column and 0 when the dense columns
have no break.
- capture-meta.json: canvas rectangle, bands, trajectory options, frame size

All times are CLOCK_MONOTONIC nanoseconds. frame_ns is the time at which
the captured image was presented, so it needs no further correction for the
display; arrival_ns is when this process received the frame. Requires
PyGObject, GStreamer with the PipeWire plugin, numpy.

How the stream is received decides how much the capture disturbs mutter
(docs/perf/DECISIONS.md, 2026-12-01):

- --stream area (default): the first monitor frame finds the canvas, then a
  separate ScreenCast session records only the area of the bands, as linear
  DMA-BUF with max-framerate=0/1. mutter records it on idle after painting,
  outside the frame it times for its compositing deadline. The header time is
  the recording time; the frame time is the first vblank after it, read with
  DRM_IOCTL_WAIT_VBLANK, and it equals the wp_presentation time.
- --stream monitor: mutter blits the whole view inside every frame, which
  moved its compositing deadline 2 to 4 ms earlier and lengthened the
  measured latency. The header time is the expected presentation time.
- --memory memfd: mutter reads the image back on its main thread and waits
  for the GPU; input does not reach the application meanwhile. For
  diagnostics only.
"""

import argparse
import collections
import csv
import fcntl
import glob
import json
import math
import os
import re
import struct
import sys
import threading
import time

import gi

gi.require_version("Gst", "1.0")
gi.require_version("GstVideo", "1.0")
from gi.repository import Gio, GLib, Gst, GstVideo  # noqa: E402

import numpy as np  # noqa: E402

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import trajectory  # noqa: E402

BTN_LEFT = 0x110
MIN_CANVAS = 300  # pixels; smaller white areas are dialogs or partial windows
RD = "org.gnome.Mutter.RemoteDesktop"
SC = "org.gnome.Mutter.ScreenCast"


def monotonic_ns():
    return time.clock_gettime_ns(time.CLOCK_MONOTONIC)


class Mutter:
    def __init__(self, connector):
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION)
        self.rd = self.call(RD, "/org/gnome/Mutter/RemoteDesktop", RD, "CreateSession", None, "(o)")[0]
        session_id = self.call(
            RD, self.rd, "org.freedesktop.DBus.Properties", "Get",
            GLib.Variant("(ss)", (RD + ".Session", "SessionId")), "(v)",
        )[0]
        self.sc = self.call(
            SC, "/org/gnome/Mutter/ScreenCast", SC, "CreateSession",
            GLib.Variant("(a{sv})", ({"remote-desktop-session-id": GLib.Variant("s", session_id)},)), "(o)",
        )[0]
        # cursor-mode 0: the cursor is not part of the captured image.
        self.stream = self.call(
            SC, self.sc, SC + ".Session", "RecordMonitor",
            GLib.Variant("(sa{sv})", (connector, {"cursor-mode": GLib.Variant("u", 0)})), "(o)",
        )[0]
        self.node = None
        loop = GLib.MainLoop()

        def added(_connection, _sender, _path, _iface, _signal, params, _data):
            self.node = params.unpack()[0]
            loop.quit()

        self.bus.signal_subscribe(None, SC + ".Stream", "PipeWireStreamAdded", self.stream, None, 0, added, None)
        self.call(RD, self.rd, RD + ".Session", "Start", None)
        GLib.timeout_add(5000, loop.quit)
        loop.run()
        if self.node is None:
            raise SystemExit("mutter did not announce a PipeWire stream")

    def call(self, dest, path, iface, method, args, reply=None):
        result = self.bus.call_sync(
            dest, path, iface, method, args, GLib.VariantType(reply) if reply else None,
            Gio.DBusCallFlags.NONE, -1, None,
        )
        return result.unpack() if result is not None else None

    def move(self, x, y):
        self.call(RD, self.rd, RD + ".Session", "NotifyPointerMotionAbsolute", GLib.Variant("(sdd)", (self.stream, x, y)))

    def button(self, pressed):
        self.call(RD, self.rd, RD + ".Session", "NotifyPointerButton", GLib.Variant("(ib)", (BTN_LEFT, pressed)))

    def record_area(self, x, y, width, height):
        """Start a separate ScreenCast session that records one area; return its PipeWire node.

        The area stream records on idle after the stage was painted, outside
        the frame that mutter times for its dispatch deadline; the monitor
        stream blits the whole view inside that frame and moved the deadline
        2 to 4 ms earlier (docs/perf/DECISIONS.md, 2026-12-01).
        """
        self.area_sc = self.call(SC, "/org/gnome/Mutter/ScreenCast", SC, "CreateSession",
                                 GLib.Variant("(a{sv})", ({},)), "(o)")[0]
        stream = self.call(
            SC, self.area_sc, SC + ".Session", "RecordArea",
            GLib.Variant("(iiiia{sv})", (x, y, width, height, {"cursor-mode": GLib.Variant("u", 0)})), "(o)",
        )[0]
        node = []
        loop = GLib.MainLoop()

        def added(_connection, _sender, _path, _iface, _signal, params, _data):
            node.append(params.unpack()[0])
            loop.quit()

        self.bus.signal_subscribe(None, SC + ".Stream", "PipeWireStreamAdded", stream, None, 0, added, None)
        self.call(SC, self.area_sc, SC + ".Session", "Start", None)
        GLib.timeout_add(5000, loop.quit)
        loop.run()
        if not node:
            raise SystemExit("mutter did not announce the area stream")
        return node[0]

    def stop(self):
        for dest, path, iface in ((SC, getattr(self, "area_sc", None), SC + ".Session"), (RD, self.rd, RD + ".Session")):
            if path is None:
                continue
            try:
                self.call(dest, path, iface, "Stop", None)
            except GLib.Error:
                pass


class VBlank:
    """Last vblank time of the display, from DRM_IOCTL_WAIT_VBLANK with a relative count of 0.

    The ioctl returns at once with the sequence and CLOCK_MONOTONIC time of the
    latest vblank of a CRTC pipe; it needs no DRM master. The first card node
    and pipe that answer are used, which fits a single-display host.
    """

    REQUEST = (3 << 30) | (24 << 16) | (ord("d") << 8) | 0x3A

    def __init__(self):
        self.fd = self.pipe = None
        for path in sorted(glob.glob("/dev/dri/card*")):
            try:
                fd = os.open(path, os.O_RDWR)
            except OSError:
                continue
            for pipe in (0, 1):
                self.fd, self.pipe = fd, pipe
                try:
                    self.query()
                    self.device = "%s pipe %d" % (path, pipe)
                    return
                except OSError:
                    pass
            os.close(fd)
        raise SystemExit("no DRM card node answers the vblank query")

    def query(self):
        """(sequence, time_ns) of the latest vblank."""
        kind = 0x1 | (0x2 if self.pipe == 1 else 0)
        buf = bytearray(struct.pack("IIqq", kind, 0, 0, 0))
        fcntl.ioctl(self.fd, self.REQUEST, buf)
        _, sequence, sec, usec = struct.unpack("IIqq", buf)
        return sequence, sec * 1_000_000_000 + usec * 1000

    def period(self):
        """Refresh period in ns from two vblanks at least 30 refreshes apart."""
        seq0, t0 = self.query()
        while True:
            time.sleep(0.25)
            seq1, t1 = self.query()
            if seq1 - seq0 >= 30:
                return (t1 - t0) / (seq1 - seq0)


def save_png(path, frame):
    """Write a BGRx frame as an RGB PNG (diagnostics)."""
    import struct
    import zlib

    rgb = np.ascontiguousarray(frame[:, :, 2::-1])
    raw = b"".join(b"\x00" + rgb[y].tobytes() for y in range(rgb.shape[0]))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", rgb.shape[1], rgb.shape[0], 8, 2, 0, 0, 0)
    with open(path, "wb") as handle:
        handle.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def injected_first_band(injected):
    """Band of the first pressed move sample (diagnostic)."""
    for _, phase, band, _, _, pressed in injected:
        if pressed and phase.startswith("move"):
            return band
    return None


def find_canvas(frame, threshold=245):
    """Largest white axis-aligned rectangle around the white pixel nearest the frame center."""
    white = np.all(frame[:, :, :3] >= threshold, axis=2)
    ys, xs = np.nonzero(white)
    if len(xs) == 0:
        return None
    h, w = white.shape
    nearest = np.argmin((xs - w / 2) ** 2 + (ys - h / 2) ** 2)
    cx, cy = int(xs[nearest]), int(ys[nearest])
    row = white[cy]
    col = white[:, cx]
    left = cx - int(np.argmin(row[cx::-1])) + 1 if not row[: cx + 1].all() else 0
    right = cx + int(np.argmin(row[cx:])) if not row[cx:].all() else w
    top = cy - int(np.argmin(col[cy::-1])) + 1 if not col[: cy + 1].all() else 0
    bottom = cy + int(np.argmin(col[cy:])) if not col[cy:].all() else h
    inset = 8
    return left + inset, top + inset, right - left - 2 * inset, bottom - top - 2 * inset


CAPS = {
    # drm-format without a modifier asks for a linear buffer that the CPU can read.
    # With max-framerate=60/1, mutter 50.5 delivered DMA-BUF frames only every
    # second refresh on the 60 Hz panel; without it every refresh arrives.
    "dmabuf": "video/x-raw(memory:DMABuf),format=DMA_DRM,drm-format=XR24",
    "memfd": "video/x-raw,format=BGRx,max-framerate=60/1",
}


def pipeline(node, memory, sink, caps_extra=""):
    """pipewiresrc for the stream node; always-copy only for shared memory, which mutter reuses.

    keepalive-time=0: a keepalive buffer repeats the last frame without a new
    PipeWire header, which would break the pairing of HeaderPts.
    """
    return "pipewiresrc path=%d keepalive-time=0%s ! %s%s ! %s" % (
        node, " always-copy=true" if memory == "memfd" else "", CAPS[memory], caps_extra, sink)


# capture-meta.json "frame_time": run.py requires capture_offset_ms 0 for it.
FRAME_TIME = "presentation"
HEADER_PTS = re.compile(r"pts (\d+), dts_offset")


class HeaderPts:
    """PipeWire header times of the buffers that pipewiresrc dequeues.

    mutter 50.5 writes the expected presentation time of the recorded frame
    (CLOCK_MONOTONIC) into the PipeWire buffer header. pipewiresrc copies it to
    the buffer PTS, and GstBaseSrc then shifts the PTS of a live source so that
    the first buffer starts at the running time at which it arrived. The shift
    is constant within a run and differs between runs, so the buffer PTS alone
    gives the frame time only up to an unknown offset. pipewiresrc logs the
    header time of every dequeued buffer at the LOG level; this class reads
    that log in order, so that Capture can restore the header time.
    """

    def __init__(self):
        self.lock = threading.Lock()
        self.queue = collections.deque()
        Gst.debug_set_active(True)
        Gst.debug_set_threshold_for_name("pipewiresrc", Gst.DebugLevel.LOG)
        Gst.debug_remove_log_function(None)
        Gst.debug_add_log_function(self.on_log, None)

    def on_log(self, category, level, _file, _function, _line, _object, message, *_data):
        if category.get_name() != "pipewiresrc":
            return
        found = HEADER_PTS.search(message.get() or "")
        if found:
            with self.lock:
                self.queue.append(int(found.group(1)))

    def pop(self):
        with self.lock:
            return self.queue.popleft() if self.queue else None


def widest_run(flags):
    """Length of the longest run of True in a boolean array."""
    edges = np.diff(np.concatenate(([0], flags.astype(np.int8), [0])))
    starts, ends = np.nonzero(edges == 1)[0], np.nonzero(edges == -1)[0]
    return int((ends - starts).max()) if len(starts) else 0


class Capture:
    """Receives one stream and records the dark extent of every band per frame.

    origin is the top-left corner of the stream in captured monitor pixels;
    bands and the rows of capture.csv stay in monitor pixels. With vblank
    (area streams), the header time is when mutter recorded the area on idle
    after painting the frame, and the frame time is the first vblank after it:
    the painted frame is presented at that vblank.
    """

    def __init__(self, node, memory="dmabuf", origin=(0, 0), vblank=None, caps_extra=""):
        self.headers = HeaderPts()
        self.origin = origin
        self.vblank = vblank
        self.period = vblank.period() if vblank else None
        self.pipe = Gst.parse_launch(pipeline(
            node, memory, "appsink name=sink emit-signals=true sync=false max-buffers=4 drop=false", caps_extra))
        self.sink = self.pipe.get_by_name("sink")
        self.shift = None  # header time minus buffer PTS, from the first buffer
        self.mismatched = 0  # buffers whose header time differs from PTS + shift by more than 0.5 ms
        self.detect_ms = []
        self.lock = threading.Lock()
        self.latest = None
        self.bands = None
        self.rows = []
        self.dark = 128
        self.dense = 6
        self.dump = None  # list of (frame_ns, crop) while --dump-stop-frames is on
        self.sink.connect("new-sample", self.on_sample)

    def start(self):
        self.pipe.set_state(Gst.State.PLAYING)
        self.pipe.get_state(5 * Gst.SECOND)

    def on_sample(self, sink):
        sample = sink.emit("pull-sample")
        arrival = monotonic_ns()
        buffer = sample.get_buffer()
        header = self.headers.pop()
        if self.shift is None and header is not None:
            self.shift = header - buffer.pts
        elif header is None or abs(header - (buffer.pts + self.shift)) > 500_000:
            self.mismatched += 1
        caps = sample.get_caps().get_structure(0)
        width, height = caps.get_value("width"), caps.get_value("height")
        ok, info = buffer.map(Gst.MapFlags.READ)
        if not ok:
            return Gst.FlowReturn.OK
        try:
            meta = GstVideo.buffer_get_video_meta(buffer)
            stride = meta.stride[0] if meta else len(info.data) // height
            offset = meta.offset[0] if meta else 0
            frame = np.frombuffer(info.data, dtype=np.uint8, count=stride * height, offset=offset)
            frame = frame.reshape(height, stride // 4, 4)[:, :width]
            pixels = np.frombuffer(info.data, dtype="<u4", count=stride // 4 * height, offset=offset)
            pixels = pixels.reshape(height, stride // 4)[:, :width]
            if self.shift is None:
                return Gst.FlowReturn.OK
            frame_ns = buffer.pts + self.shift
            if self.vblank:
                _, last = self.vblank.query()
                frame_ns = last + math.ceil((frame_ns - last) / self.period) * self.period
                frame_ns = int(round(frame_ns))
            with self.lock:
                if self.bands is None:
                    self.latest = frame.copy()
                else:
                    started = time.perf_counter()
                    self.detect(frame, frame_ns, arrival, pixels)
                    self.detect_ms.append((time.perf_counter() - started) * 1e3)
        finally:
            buffer.unmap(info)
        return Gst.FlowReturn.OK

    def dark_pixels(self, frame, pixels, x0, x1, y0, y1):
        """Boolean mask of the pixels whose B, G and R are all below --dark.

        With the default 128 one AND over the 32-bit BGRx pixels tests the high
        bit of the three channels; the per-channel comparison took about 25 ms
        per frame for the bands of pen-light, longer than the 16.7 ms refresh.
        """
        ox, oy = self.origin
        x0, x1, y0, y1 = x0 - ox, x1 - ox, y0 - oy, y1 - oy
        if self.dark == 128:
            return (pixels[y0:y1, x0:x1] & 0x00808080) == 0
        return np.all(frame[y0:y1, x0:x1, :3] < self.dark, axis=2)

    def detect(self, frame, frame_ns, arrival, pixels):
        if self.dump is not None and self.bands and len(self.dump) < 4000:
            _, x0, x1, y0, y1 = next((b for b in self.bands if b[0].startswith("stroke")), self.bands[0])
            ox, oy = self.origin
            self.dump.append((frame_ns, frame[max(0, y0 - oy - 24):y1 - oy + 24, x0 - ox:x1 - ox].copy()))
        for name, x0, x1, y0, y1 in self.bands:
            dark = self.dark_pixels(frame, pixels, x0, x1, y0, y1)
            columns = dark.sum(axis=0)
            any_columns = np.nonzero(columns)[0]
            if len(any_columns) == 0:
                self.rows.append((frame_ns, arrival, name, "", "", "", "", "", "", ""))
                continue
            dense_columns = np.nonzero(columns >= self.dense)[0]
            any_rows = np.nonzero(dark.any(axis=1))[0]
            gap = ""
            if len(dense_columns):
                gap = widest_run(columns[dense_columns[0]:dense_columns[-1] + 1] < self.dense)
            self.rows.append((
                frame_ns, arrival, name,
                x0 + int(any_columns[0]), x0 + int(any_columns[-1]),
                x0 + int(dense_columns[0]) if len(dense_columns) else "",
                x0 + int(dense_columns[-1]) if len(dense_columns) else "",
                y0 + int(any_rows[0]), y0 + int(any_rows[-1]), gap,
            ))

    def stop(self):
        self.pipe.set_state(Gst.State.NULL)


def monitor_scale(connector):
    """Scale of the logical monitor that shows the connector (DisplayConfig)."""
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)
    state = bus.call_sync(
        "org.gnome.Mutter.DisplayConfig", "/org/gnome/Mutter/DisplayConfig",
        "org.gnome.Mutter.DisplayConfig", "GetCurrentState", None, None, Gio.DBusCallFlags.NONE, -1, None,
    ).unpack()
    for logical in state[2]:
        if any(monitor[0] == connector for monitor in logical[5]):
            return float(logical[2])
    raise SystemExit("no logical monitor shows %s" % connector)


def aligned(pixel, scale, direction):
    """Logical coordinate next to pixel (down for -1, up for 1) whose physical position is a whole pixel."""
    value = math.floor(pixel / scale) if direction < 0 else math.ceil(pixel / scale)
    for _ in range(16):
        if abs(value * scale - round(value * scale)) < 1e-6:
            return max(0, value)
        value += direction
    raise SystemExit("no whole-pixel logical edge near %d at scale %g" % (pixel, scale))


def start_area_capture(mutter, monitor_capture, bands, frame, args):
    """Stop receiving the monitor stream and start receiving the area of the bands.

    The monitor stream stays in the RemoteDesktop session because the pointer
    coordinates refer to it; without a consumer mutter does not record it.
    """
    monitor_capture.stop()
    scale = monitor_scale(args.connector_name)
    # RecordArea takes logical coordinates and delivers physical pixels. Pick
    # logical edges whose physical position is a whole pixel, so the area
    # pixels are not resampled against the monitor pixels.
    left = aligned(min(b[1] for b in bands), scale, -1)
    top = aligned(min(b[3] for b in bands), scale, -1)
    right = aligned(min(int(frame.shape[1]), max(b[2] for b in bands)), scale, 1)
    bottom = aligned(min(int(frame.shape[0]), max(b[4] for b in bands)), scale, 1)
    x0, y0, x1, y1 = (int(round(v * scale)) for v in (left, top, right, bottom))
    node = mutter.record_area(left, top, right - left, bottom - top)
    vblank = VBlank()
    capture = Capture(node, args.memory, origin=(x0, y0), vblank=vblank, caps_extra=",max-framerate=0/1")
    capture.dark, capture.dense = args.dark, args.dense
    capture.start()
    deadline = time.time() + 5
    while time.time() < deadline:
        with capture.lock:
            first = capture.latest
        if first is not None:
            break
        time.sleep(0.05)
    else:
        raise SystemExit("the area stream delivered no frame")
    if first.shape[:2] != (y1 - y0, x1 - x0):
        raise SystemExit("area frame %s does not match the area %dx%d in captured pixels; check --input-scale"
                         % (first.shape[:2], x1 - x0, y1 - y0))
    meta_path = os.path.join(args.out, "capture-meta.json")
    with open(meta_path) as handle:
        meta = json.load(handle)
    meta.update({"area": [x0, y0, x1 - x0, y1 - y0], "vblank": vblank.device,
                 "refresh_period_ns": capture.period})
    with open(meta_path, "w") as handle:
        json.dump(meta, handle, indent=2)
    return capture


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", required=True)
    parser.add_argument("--connector", help="monitor connector; default: the first one mutter reports")
    parser.add_argument("--options", default="{}", help="trajectory option overrides as JSON")
    parser.add_argument("--input-scale", type=float, default=1.0,
                        help="pointer coordinate units per captured pixel")
    parser.add_argument("--dark", type=int, default=128, help="channel value below which a pixel is dark")
    parser.add_argument("--dense", type=int, default=6, help="dark pixels per column that count as ink")
    parser.add_argument("--snapshot", action="store_true", help="save first-frame.png and exit")
    parser.add_argument("--keep-pointer", action="store_true",
                        help="leave the pointer where it is: moving it can close an open popup (scripts/perf/ui-check)")
    parser.add_argument("--click", metavar="X,Y",
                        help="with --snapshot: press and release the left button at X,Y in captured pixels "
                             "after saving the frame (scripts/perf/ui-check)")
    parser.add_argument("--dump-stop-frames", default=os.environ.get("DUMP_STOP_FRAMES"), metavar="DIR",
                        help="diagnostic: save the first stroke band as PNG frames from 100 ms before to 150 ms after "
                             "the end of the first ink stroke (slows the capture; not for measurements)")
    parser.add_argument("--wait", type=float, default=120, help="seconds to wait for the canvas")
    parser.add_argument("--stream", choices=("area", "monitor"), default="area",
                        help="area records only the bands after each paint; monitor blits the whole view inside "
                             "every frame and makes mutter start compositing earlier")
    parser.add_argument("--memory", choices=sorted(CAPS), default="dmabuf",
                        help="buffer type of the stream; memfd makes mutter wait for the GPU on its main thread")
    args = parser.parse_args(argv)
    os.makedirs(args.out, exist_ok=True)
    Gst.init(None)

    connector = args.connector
    if connector is None:
        bus = Gio.bus_get_sync(Gio.BusType.SESSION)
        state = bus.call_sync(
            "org.gnome.Mutter.DisplayConfig", "/org/gnome/Mutter/DisplayConfig",
            "org.gnome.Mutter.DisplayConfig", "GetCurrentState", None, None, Gio.DBusCallFlags.NONE, -1, None,
        ).unpack()
        connector = state[1][0][0][0]
    args.connector_name = connector

    mutter = Mutter(connector)
    capture = Capture(mutter.node, args.memory)
    capture.dark, capture.dense = args.dark, args.dense
    capture.start()
    try:
        # Move the pointer out of the way (the top-left corner would open the
        # GNOME activities overview) and wait for one frame with the canvas.
        if not args.keep_pointer:
            mutter.move(1, 300)
        # Wait until the application shows a canvas of a usable size.
        deadline = time.time() + args.wait
        canvas = frame = None
        while time.time() < deadline:
            with capture.lock:
                frame = capture.latest
            if frame is not None:
                canvas = find_canvas(frame)
                if canvas and canvas[2] >= MIN_CANVAS and canvas[3] >= MIN_CANVAS:
                    break
            time.sleep(0.5)
        if frame is None:
            raise SystemExit("no frame captured")
        save_png(os.path.join(args.out, "first-frame.png"), frame)
        if args.snapshot:
            if args.click:
                x, y = (float(value) for value in args.click.split(","))
                mutter.move(x, y)
                time.sleep(0.2)
                mutter.button(True)
                time.sleep(0.05)
                mutter.button(False)
                time.sleep(0.2)
            return 0
        if not canvas or canvas[2] < MIN_CANVAS or canvas[3] < MIN_CANVAS:
            raise SystemExit("no white canvas of at least %d px visible: %s" % (MIN_CANVAS, canvas))
        left, top, width, height = canvas
        options = trajectory.options(json.loads(args.options))
        bands = []
        for name, y, half in trajectory.bands(top, height, options):
            bands.append((name, left, left + width, int(y - half), int(y + half) + 1))
        with open(os.path.join(args.out, "capture-meta.json"), "w") as handle:
            json.dump({
                "connector": connector, "frame": [int(frame.shape[1]), int(frame.shape[0])],
                "canvas": [left, top, width, height], "bands": bands, "options": options,
                "input_scale": args.input_scale, "dark": args.dark, "dense": args.dense,
                "memory": args.memory, "frame_time": FRAME_TIME, "stream": args.stream,
            }, handle, indent=2)
        if args.stream == "area":
            capture = start_area_capture(mutter, capture, bands, frame, args)
        with capture.lock:
            capture.bands = bands
            if args.dump_stop_frames:
                capture.dump = []

        injected = []
        pressed = False
        start = monotonic_ns() + 300_000_000
        for t, phase, band, x, y, want in trajectory.samples(left, top, width, height, options):
            target = start + int(t * 1e9)
            while True:
                remaining = target - monotonic_ns()
                if remaining <= 0:
                    break
                time.sleep(remaining / 1e9 if remaining > 2_000_000 else 0)
            now = monotonic_ns()
            mutter.move(x * args.input_scale, y * args.input_scale)
            if want != pressed:
                mutter.button(want)
                pressed = want
            injected.append((now, phase, band, "%.2f" % x, "%.2f" % y, int(want)))
        time.sleep(0.5)
    finally:
        if "pressed" in locals() and pressed:
            mutter.button(False)
        capture.stop()
        mutter.stop()

    if args.dump_stop_frames and capture.dump:
        ink_times = [t for t, phase, band, x, y, p in injected if p and phase.startswith("move") and band == injected_first_band(injected)]
        if ink_times:
            os.makedirs(args.dump_stop_frames, exist_ok=True)
            end = ink_times[-1]
            for index, (frame_ns, crop) in enumerate(capture.dump):
                dt = (frame_ns - end) / 1e6
                if -100.0 <= dt <= 150.0:
                    save_png(os.path.join(args.dump_stop_frames, "%04d_dt%+07.1fms.png" % (index, dt)), crop)
    with open(os.path.join(args.out, "inject.csv"), "w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(["time_ns", "phase", "band", "x", "y", "pressed"])
        writer.writerows(injected)
    with open(os.path.join(args.out, "capture.csv"), "w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(["frame_ns", "arrival_ns", "band", "xmin", "xmax", "dense_xmin", "dense_xmax", "ymin", "ymax",
                         "dense_gap"])
        writer.writerows(capture.rows)
    frames = len({r[0] for r in capture.rows})
    detect = sorted(capture.detect_ms) or [0.0]
    meta_path = os.path.join(args.out, "capture-meta.json")
    with open(meta_path) as handle:
        meta = json.load(handle)
    meta.update({"frames": frames, "header_mismatched": capture.mismatched,
                 "detect_ms_p50": round(detect[len(detect) // 2], 2),
                 "detect_ms_p95": round(detect[int(len(detect) * 0.95)], 2)})
    with open(meta_path, "w") as handle:
        json.dump(meta, handle, indent=2)
    print("frames=%d injected=%d canvas=%s header_mismatched=%d detect_ms_p50=%.1f p95=%.1f" % (
        frames, len(injected), (left, top, width, height), capture.mismatched,
        meta["detect_ms_p50"], meta["detect_ms_p95"]))
    if capture.mismatched > max(1, frames // 100):
        raise SystemExit("frame times are unreliable: %d buffers did not match their PipeWire header time"
                         % capture.mismatched)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
