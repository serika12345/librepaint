#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the replay input of synthetic curve strokes.

The strokes cover sine curves and circular arcs for the prediction replay of
KisStrokePredictionReplay:

    stroke,arrival_ns,event_ms,x,y,pressure

Every stroke starts with a 50 ms straight approach, follows the curve for
three periods and ends with a 50 ms straight exit. The speed is constant along
the whole stroke and the pressure is 1.0. A sine curve has the amplitude and
wavelength of the catalog; an arc covers three turns of its radius, with one
turn taking the place of one sine period. The straight approach and exit are
tangent to the curve at its ends. The arrival time is the event time.

Usage: prediction_replay_curve.py OUTPUT.csv
"""

import argparse
import bisect
import math
import sys

SINE_AMPLITUDES = (30.0, 80.0, 160.0)
SINE_WAVELENGTHS = (200.0, 400.0, 800.0)
ARC_RADII = (50.0, 100.0, 200.0)
SPEEDS = (0.5, 1.5, 3.0)
RATES = (120.0, 240.0)
APPROACH_MS = 50.0
EXIT_MS = 50.0
PERIODS = 3.0
PRESSURE = 1.0
OFFSET_PX = 1000.0
TABLE_POINTS = 4096

_TABLES = {}


def catalog():
    """The strokes in output order, as parameter dictionaries."""
    entries = []
    for amplitude in SINE_AMPLITUDES:
        for wavelength in SINE_WAVELENGTHS:
            for speed in SPEEDS:
                for rate in RATES:
                    entries.append({
                        "kind": "sine",
                        "amplitude_px": amplitude,
                        "wavelength_px": wavelength,
                        "speed_px_per_ms": speed,
                        "rate_hz": rate,
                    })
    for radius in ARC_RADII:
        for speed in SPEEDS:
            for rate in RATES:
                entries.append({
                    "kind": "arc",
                    "radius_px": radius,
                    "speed_px_per_ms": speed,
                    "rate_hz": rate,
                })
    return entries


def _sine_table(amplitude, wavelength):
    key = (amplitude, wavelength)
    table = _TABLES.get(key)
    if table is not None:
        return table

    arc = [0.0]
    xs = [0.0]
    ys = [0.0]
    previous_x = 0.0
    previous_y = 0.0
    length = 0.0
    for j in range(1, TABLE_POINTS + 1):
        phase = 2.0 * math.pi * j / TABLE_POINTS
        x = wavelength * j / TABLE_POINTS
        y = amplitude * math.sin(phase)
        length += math.hypot(x - previous_x, y - previous_y)
        arc.append(length)
        xs.append(x)
        ys.append(y)
        previous_x = x
        previous_y = y

    table = (arc, xs, ys, length)
    _TABLES[key] = table
    return table


def _sine_position(amplitude, wavelength, distance):
    arc, xs, ys, period = _sine_table(amplitude, wavelength)
    total = PERIODS * period
    if distance <= 0.0:
        return 0.0, 0.0
    if distance >= total:
        return PERIODS * wavelength, 0.0

    turns = int(distance // period)
    local = distance - turns * period
    index = bisect.bisect_right(arc, local) - 1
    index = max(0, min(TABLE_POINTS - 1, index))
    span = arc[index + 1] - arc[index]
    fraction = (local - arc[index]) / span if span > 0.0 else 0.0
    x = xs[index] + fraction * (xs[index + 1] - xs[index])
    y = ys[index] + fraction * (ys[index + 1] - ys[index])
    return turns * wavelength + x, y


def _curve_length(entry):
    if entry["kind"] == "sine":
        return PERIODS * _sine_table(entry["amplitude_px"], entry["wavelength_px"])[3]
    return 2.0 * math.pi * entry["radius_px"] * PERIODS


def _tangent(entry):
    if entry["kind"] == "sine":
        slope = entry["amplitude_px"] * 2.0 * math.pi / entry["wavelength_px"]
        length = math.hypot(1.0, slope)
        return 1.0 / length, slope / length
    return 0.0, 1.0


def stroke_rows(entry):
    """Yield (arrival_ns, event_ms, x, y) for one catalog entry."""
    speed = entry["speed_px_per_ms"]
    rate = entry["rate_hz"]
    length = _curve_length(entry)
    curve_start_ms = APPROACH_MS
    curve_end_ms = curve_start_ms + length / speed
    total_ms = curve_end_ms + EXIT_MS
    tangent_x, tangent_y = _tangent(entry)
    offset = OFFSET_PX

    def position(time_ms):
        if time_ms <= curve_start_ms:
            distance = speed * (time_ms - curve_start_ms)
            if entry["kind"] == "sine":
                return tangent_x * distance, tangent_y * distance
            return entry["radius_px"], distance
        if time_ms < curve_end_ms:
            distance = speed * (time_ms - curve_start_ms)
            if entry["kind"] == "sine":
                return _sine_position(entry["amplitude_px"], entry["wavelength_px"], distance)
            angle = distance / entry["radius_px"]
            return entry["radius_px"] * math.cos(angle), entry["radius_px"] * math.sin(angle)
        distance = speed * (time_ms - curve_end_ms)
        if entry["kind"] == "sine":
            return PERIODS * entry["wavelength_px"] + tangent_x * distance, tangent_y * distance
        return entry["radius_px"], distance

    index = 0
    while True:
        arrival_ns = round(index * 1e9 / rate)
        time_ms = arrival_ns / 1e6
        x, y = position(time_ms)
        yield arrival_ns, time_ms, x + offset, y + offset
        if time_ms >= total_ms - 1e-9:
            break
        index += 1


def write_csv(output_path):
    entries = catalog()
    with open(output_path, "w", encoding="ascii", newline="") as handle:
        handle.write("stroke,arrival_ns,event_ms,x,y,pressure\n")
        for index, entry in enumerate(entries):
            for arrival_ns, event_ms, x, y in stroke_rows(entry):
                handle.write(
                    "%d,%d,%.6f,%.6f,%.6f,%.6f\n"
                    % (index, arrival_ns, event_ms, x, y, PRESSURE)
                )
    return len(entries)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Write the curve strokes for the prediction replay.")
    parser.add_argument("output", help="CSV for KisStrokePredictionReplay")
    args = parser.parse_args(argv)
    write_csv(args.output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
