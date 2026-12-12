#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Save the whole KWin workspace as a PNG through KWin's ScreenShot2 D-Bus
interface (org.kde.KWin.ScreenShot2.CaptureWorkspace).

KWin writes the raw image to a pipe and returns its size, stride and
QImage format. Needs PyGObject; DBUS_SESSION_BUS_ADDRESS names KWin's bus.

Usage: kwin_screenshot.py OUT.png [--client-origin FILE]

With --client-origin, the active window is also captured without its
decoration or shadow, so the image is the window's client area. A Wayland
client cannot know where KWin placed its window, so the plugin records the
component rectangles in the window's own coordinates. The client image is
located in the workspace image and its top-left corner is written to FILE as
{"origin": [x, y], "size": [width, height]} in workspace pixels.
"""

import json
import os
import struct
import sys
import zlib

import gi

gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib  # noqa: E402

# QImage::Format_RGB32, Format_ARGB32 and Format_ARGB32_Premultiplied are
# 32-bit words 0xAARRGGBB, stored as B, G, R, A bytes on little-endian hosts.
# Format_RGBX8888, Format_RGBA8888 and Format_RGBA8888_Premultiplied store
# R, G, B, A bytes. The value is the byte offset of red, green and blue.
CHANNELS = {4: (2, 1, 0), 5: (2, 1, 0), 6: (2, 1, 0), 16: (0, 1, 2), 17: (0, 1, 2), 18: (0, 1, 2)}


def capture(method):
    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    read_fd, write_fd = os.pipe()
    fds = Gio.UnixFDList.new()
    index = fds.append(write_fd)
    os.close(write_fd)
    options = {"native-resolution": GLib.Variant("b", True)}
    reply, _ = bus.call_with_unix_fd_list_sync(
        "org.kde.KWin.ScreenShot2", "/org/kde/KWin/ScreenShot2", "org.kde.KWin.ScreenShot2",
        method, GLib.Variant("(a{sv}h)", (options, index)), GLib.VariantType("(a{sv})"),
        Gio.DBusCallFlags.NONE, 10000, fds, None)
    del fds
    meta = reply.unpack()[0]
    chunks = []
    with os.fdopen(read_fd, "rb") as stream:
        while True:
            chunk = stream.read(1 << 20)
            if not chunk:
                break
            chunks.append(chunk)
    return meta, b"".join(chunks)


def image_rows(meta, data):
    """Return (width, height, rows) with three bytes per pixel."""
    if meta.get("format") not in CHANNELS:
        raise SystemExit("unexpected image format %s" % meta.get("format"))
    red, green, blue = CHANNELS[meta["format"]]
    width, height, stride = meta["width"], meta["height"], meta["stride"]
    rows = []
    for y in range(height):
        row = data[y * stride:y * stride + width * 4]
        rgb = bytearray(width * 3)
        rgb[0::3] = row[red::4]
        rgb[1::3] = row[green::4]
        rgb[2::3] = row[blue::4]
        rows.append(bytes(rgb))
    return width, height, rows


def write_png(path, width, height, rows):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    with open(path, "wb") as stream:
        stream.write(b"\x89PNG\r\n\x1a\n")
        stream.write(chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)))
        stream.write(chunk(b"IDAT", zlib.compress(b"".join(b"\0" + row for row in rows), 6)))
        stream.write(chunk(b"IEND", b""))


def locate(workspace, window):
    """Return [x, y] of window's top-left in workspace, or None.

    The two captures come from the same compositor and rendering path, so the
    client area is pixel-identical. The row with the most distinct byte values
    is searched first, because a uniform row matches many places. A candidate
    is accepted only when every row matches.
    """
    width, height, workspace_rows = workspace
    window_width, window_height, window_rows = window
    if window_width > width or window_height > height:
        return None
    probe = max(range(window_height), key=lambda y: len(set(window_rows[y][::53])))
    needle = window_rows[probe]
    for y in range(height - window_height + 1):
        row = workspace_rows[y + probe]
        start = 0
        while True:
            x = row.find(needle, start)
            if x < 0:
                break
            start = x + 1
            if x % 3:
                continue
            left = x // 3
            if all(workspace_rows[y + offset][left * 3:(left + window_width) * 3] == window_rows[offset]
                   for offset in range(window_height)):
                return [left, y]
    return None


def main(argv):
    if len(argv) == 1:
        out, origin_path = argv[0], None
    elif len(argv) == 3 and argv[1] == "--client-origin":
        out, origin_path = argv[0], argv[2]
    else:
        sys.exit(__doc__)

    meta, data = capture("CaptureWorkspace")
    workspace = image_rows(meta, data)
    write_png(out, workspace[0], workspace[1], workspace[2])

    if origin_path is not None:
        client_meta, client_data = capture("CaptureActiveWindow")
        window = image_rows(client_meta, client_data)
        origin = locate(workspace, window)
        if origin is None:
            sys.exit("the active window was not found in the workspace capture")
        with open(origin_path, "w") as stream:
            json.dump({"origin": origin, "size": [window[0], window[1]]}, stream)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
