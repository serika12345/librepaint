#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Convert a getevent -lt recording into the --plan format of latency.sh.

By default, the register command describes the sec_e-pen device read by
`getevent -lp`: the same axes, ranges, fuzz and event types, so a recorded
stroke replays through the same input mapping in the app. --register-from
copies the register command of an original plan instead, for recordings made
through another uinput device. The delay of every
group is the kernel timestamp difference of the recorded SYN_REPORT frames.
A fixed 1000 ms delay starts the plan so the uinput device is registered
before the first event, and a fixed 500 ms delay ends it so the last events
reach the app before the uinput process exits.

Usage:
  getevent_to_plan.py INPUT --out OUTPUT [--device NAME_OR_PATH]
                     [--register-from PLAN]
  getevent_to_plan.py INPUT --out OUTPUT --compare ORIGINAL_PLAN
"""

import argparse
import copy
import json
import re
import sys
from decimal import Decimal, ROUND_HALF_UP

# sec_e-pen as printed by `adb shell getevent -lp /dev/input/event5`.
PEN_REGISTER = {
    "id": "1",
    "command": "register",
    "name": "LibrePaint Test Stylus",
    "vid": "0x18d2",
    "pid": "0x2c43",
    "bus": "usb",
    "configuration": [
        # EV_KEY, EV_ABS, EV_SYN. The pen's switches (SW_LID,
        # SW_PEN_INSERTED) and its keys KEY_HOMEPAGE and 0xfd stay out of
        # the replay device so that it cannot change the lid or pen state.
        {"type": "UI_SET_EVBIT", "data": ["0x1", "0x3", "0x0"]},
        # BTN_DIGI, BTN_TOOL_RUBBER, BTN_TOUCH, BTN_STYLUS
        {"type": "UI_SET_KEYBIT",
         "data": ["0x140", "0x141", "0x14a", "0x14b"]},
        # ABS_X, ABS_Y, ABS_PRESSURE, ABS_DISTANCE, ABS_TILT_X, ABS_TILT_Y
        {"type": "UI_SET_ABSBIT",
         "data": ["0x0", "0x1", "0x18", "0x19", "0x1a", "0x1b"]},
        # INPUT_PROP_DIRECT. sec_e-pen is a touch screen through
        # /vendor/usr/idc/sec_e-pen.idc (touch.deviceType = touchScreen),
        # which does not apply to the replay device; without this property
        # Android treats the replay device as a pointer and no stroke starts.
        {"type": "UI_SET_PROPBIT", "data": ["0x1"]},
    ],
    "abs_info": [
        {"code": "0x0",
         "info": {"value": "0", "minimum": "0", "maximum": "16714",
                  "fuzz": "4", "flat": "0", "resolution": "0"}},
        {"code": "0x1",
         "info": {"value": "0", "minimum": "0", "maximum": "26712",
                  "fuzz": "4", "flat": "0", "resolution": "0"}},
        {"code": "0x18",
         "info": {"value": "0", "minimum": "0", "maximum": "4095",
                  "fuzz": "0", "flat": "0", "resolution": "0"}},
        {"code": "0x19",
         "info": {"value": "0", "minimum": "0", "maximum": "255",
                  "fuzz": "0", "flat": "0", "resolution": "0"}},
        {"code": "0x1a",
         "info": {"value": "0", "minimum": "-63", "maximum": "63",
                  "fuzz": "0", "flat": "0", "resolution": "0"}},
        {"code": "0x1b",
         "info": {"value": "0", "minimum": "-63", "maximum": "63",
                  "fuzz": "0", "flat": "0", "resolution": "0"}},
    ],
}

# Axis limits of sec_e-pen, used to map raw coordinates to display pixels.
PEN_AXES = {
    0x0: (0, 16714),
    0x1: (0, 26712),
    0x18: (0, 4095),
    0x19: (0, 255),
    0x1a: (-63, 63),
    0x1b: (-63, 63),
}

def axes_from_register(register):
    """Return {code: (minimum, maximum)} of a register command."""
    axes = {}
    for entry in register.get("abs_info", []):
        info = entry["info"]
        axes[int(entry["code"], 16)] = (
            int(info["minimum"]), int(info["maximum"]))
    return axes


EV_SYN = 0x0
EV_KEY = 0x1
EV_ABS = 0x3
EV_SW = 0x5
BTN_TOUCH = 0x14a
BTN_DIGI = 0x140
SYN_REPORT = 0x0
SYN_DROPPED = 0x3

EVENT_TYPE_CODES = {
    "EV_SYN": 0x0,
    "EV_KEY": 0x1,
    "EV_REL": 0x2,
    "EV_ABS": 0x3,
    "EV_MSC": 0x4,
    "EV_SW": 0x5,
    "EV_LED": 0x11,
    "EV_SND": 0x12,
    "EV_REP": 0x14,
    "EV_FF": 0x15,
}

EVENT_CODE_NAMES = {
    "EV_SYN": {
        "SYN_REPORT": 0x0,
        "SYN_CONFIG": 0x1,
        "SYN_MT_REPORT": 0x2,
        "SYN_DROPPED": 0x3,
    },
    "EV_KEY": {
        "KEY_BACK": 0x9e,
        "KEY_HOMEPAGE": 0xac,
        "KEY_MENU": 0x8b,
        "KEY_VOLUMEUP": 0x73,
        "KEY_VOLUMEDOWN": 0x72,
        "KEY_POWER": 0x74,
        "BTN_MISC": 0x100,
        "BTN_0": 0x100,
        "BTN_1": 0x101,
        "BTN_2": 0x102,
        "BTN_3": 0x103,
        "BTN_LEFT": 0x110,
        "BTN_RIGHT": 0x111,
        "BTN_MIDDLE": 0x112,
        "BTN_SIDE": 0x113,
        "BTN_EXTRA": 0x114,
        "BTN_FORWARD": 0x115,
        "BTN_BACK": 0x116,
        "BTN_TASK": 0x117,
        "BTN_TOOL_PEN": 0x140,
        "BTN_DIGI": 0x140,
        "BTN_TOOL_RUBBER": 0x141,
        "BTN_TOOL_BRUSH": 0x142,
        "BTN_TOOL_PENCIL": 0x143,
        "BTN_TOOL_AIRBRUSH": 0x144,
        "BTN_TOOL_FINGER": 0x145,
        "BTN_TOOL_MOUSE": 0x146,
        "BTN_TOOL_LENS": 0x147,
        "BTN_TOOL_QUINTTAP": 0x148,
        "BTN_STYLUS3": 0x149,
        "BTN_TOUCH": 0x14a,
        "BTN_STYLUS": 0x14b,
        "BTN_STYLUS2": 0x14c,
        "BTN_TOOL_DOUBLETAP": 0x14d,
        "BTN_TOOL_TRIPLETAP": 0x14e,
        "BTN_TOOL_QUADTAP": 0x14f,
        "BTN_GEAR_DOWN": 0x150,
        "BTN_GEAR_UP": 0x151,
        "BTN_TRIGGER_HAPPY1": 0x2c0,
    },
    "EV_ABS": {
        "ABS_X": 0x0,
        "ABS_Y": 0x1,
        "ABS_Z": 0x2,
        "ABS_RX": 0x3,
        "ABS_RY": 0x4,
        "ABS_RZ": 0x5,
        "ABS_THROTTLE": 0x6,
        "ABS_RUDDER": 0x7,
        "ABS_WHEEL": 0x8,
        "ABS_GAS": 0x9,
        "ABS_BRAKE": 0xa,
        "ABS_HAT0X": 0x10,
        "ABS_HAT0Y": 0x11,
        "ABS_HAT1X": 0x12,
        "ABS_HAT1Y": 0x13,
        "ABS_HAT2X": 0x14,
        "ABS_HAT2Y": 0x15,
        "ABS_HAT3X": 0x16,
        "ABS_HAT3Y": 0x17,
        "ABS_PRESSURE": 0x18,
        "ABS_DISTANCE": 0x19,
        "ABS_TILT_X": 0x1a,
        "ABS_TILT_Y": 0x1b,
        "ABS_TOOL_WIDTH": 0x1c,
        "ABS_VOLUME": 0x20,
        "ABS_PROFILE": 0x21,
        "ABS_MISC": 0x28,
        "ABS_MT_SLOT": 0x2f,
        "ABS_MT_TOUCH_MAJOR": 0x30,
        "ABS_MT_TOUCH_MINOR": 0x31,
        "ABS_MT_WIDTH_MAJOR": 0x32,
        "ABS_MT_WIDTH_MINOR": 0x33,
        "ABS_MT_ORIENTATION": 0x34,
        "ABS_MT_POSITION_X": 0x35,
        "ABS_MT_POSITION_Y": 0x36,
        "ABS_MT_TOOL_TYPE": 0x37,
        "ABS_MT_BLOB_ID": 0x38,
        "ABS_MT_TRACKING_ID": 0x39,
        "ABS_MT_PRESSURE": 0x3a,
        "ABS_MT_DISTANCE": 0x3b,
        "ABS_MT_TOOL_X": 0x3c,
        "ABS_MT_TOOL_Y": 0x3d,
    },
    "EV_SW": {
        "SW_LID": 0x0,
        "SW_TABLET_MODE": 0x1,
        "SW_HEADPHONE_INSERT": 0x2,
        "SW_RFKILL_ALL": 0x3,
        "SW_MICROPHONE_INSERT": 0x4,
        "SW_DOCK": 0x5,
        "SW_LINEOUT_INSERT": 0x6,
        "SW_JACK_PHYSICAL_INSERT": 0x7,
        "SW_VIDEOOUT_INSERT": 0x8,
        "SW_CAMERA_LENS_COVER": 0x9,
        "SW_KEYPAD_SLIDE": 0xa,
        "SW_FRONT_PROXIMITY": 0xb,
        "SW_ROTATE_LOCK": 0xc,
        "SW_LINEIN_INSERT": 0xd,
        "SW_MUTE_DEVICE": 0xe,
        "SW_PEN_INSERTED": 0xf,
        "SW_MACHINE_COVER": 0x10,
    },
    "EV_MSC": {
        "MSC_SERIAL": 0x0,
        "MSC_PULSELED": 0x1,
        "MSC_GESTURE": 0x2,
        "MSC_RAW": 0x3,
        "MSC_SCAN": 0x4,
        "MSC_TIMESTAMP": 0x5,
    },
}

VALUE_STATES = {
    "UP": 0,
    "DOWN": 1,
    "REPEAT": 2,
    "OFF": 0,
    "ON": 1,
}

HEADER_DEVICE_RE = re.compile(r"^add device \d+: (/dev/input/\S+)\s*$")
HEADER_NAME_RE = re.compile(r'^\s+name:\s+"([^"]*)"\s*$')
RELEASE_DEVICE_RE = re.compile(r"^remove device \d+: (/dev/input/\S+)\s*$")
EVENT_RE = re.compile(
    r"^\[\s*([0-9]+\.[0-9]+)\]\s+"
    r"(?:(/dev/input/\S+):\s+)?"
    r"(\S+)\s+(\S+)\s+(\S+)\s*$")


class Event:
    """One labeled getevent line of the selected device."""

    __slots__ = ("time", "type_code", "code", "value", "line")

    def __init__(self, time, type_code, code, value, line):
        self.time = time
        self.type_code = type_code
        self.code = code
        self.value = value
        self.line = line


def device_names(text):
    """Return {name: path} and {path: name} for the recording headers."""
    by_name = {}
    by_path = {}
    pending_path = None
    for line in text.splitlines():
        match = HEADER_DEVICE_RE.match(line)
        if match:
            pending_path = match.group(1)
            continue
        if line.startswith("remove device"):
            match = RELEASE_DEVICE_RE.match(line)
            if match:
                by_path.pop(match.group(1), None)
            continue
        match = HEADER_NAME_RE.match(line)
        if match and pending_path is not None:
            name = match.group(1)
            by_name[name] = pending_path
            by_path[pending_path] = name
            pending_path = None
            continue
        if line and not line.startswith(" "):
            pending_path = None
    return by_name, by_path


def resolve_event_type(name):
    if name in EVENT_TYPE_CODES:
        return EVENT_TYPE_CODES[name]
    if name.startswith("0x"):
        return int(name, 16)
    raise ValueError("unknown event type in getevent recording: %s" % name)


def resolve_event_code(type_name, type_code, name):
    table = EVENT_CODE_NAMES.get(type_name, {})
    if name in table:
        return table[name]
    if name.startswith("0x"):
        return int(name, 16)
    # getevent -l prints codes without a label as plain hex digits (00fd).
    if all(character in "0123456789abcdefABCDEF" for character in name):
        return int(name, 16)
    raise ValueError("unknown event code for %s: %s" % (type_name, name))


def parse_event_value(type_code, token):
    if token in VALUE_STATES:
        return VALUE_STATES[token]
    if token.startswith("-"):
        return int(token, 10)
    # getevent prints every numeric event value in hexadecimal.
    value = int(token, 16)
    if value >= 0x80000000:
        value -= 0x100000000
    return value


def extract_device_events(text, device="sec_e-pen"):
    """Return the Event list of one device named or pathed in the recording."""
    by_name, by_path = device_names(text)
    if device.startswith("/dev/input/"):
        path = device
        if by_path and path not in by_path:
            raise ValueError("device path is not in the recording: %s" % device)
    else:
        if device in by_name:
            path = by_name[device]
        elif by_name:
            raise ValueError("device name is not in the recording: %s" % device)
        else:
            path = None

    events = []
    for line_number, line in enumerate(text.splitlines(), 1):
        match = EVENT_RE.match(line)
        if not match:
            continue
        timestamp, line_path, type_name, code_name, value_name = match.groups()
        if line_path is not None:
            if path is None:
                # A single-device recording with no header can omit the name.
                path = line_path
            if line_path != path:
                continue
        type_code = resolve_event_type(type_name)
        code = resolve_event_code(type_name, type_code, code_name)
        value = parse_event_value(type_code, value_name)
        events.append(Event(Decimal(timestamp), type_code, code, value,
                            line_number))
    if not events:
        raise ValueError("no events for device %s in the recording" % device)
    return events


def group_events(events):
    """Group events into SYN_REPORT frames: [(time, [events])]."""
    groups = []
    current = []
    current_time = None
    for event in events:
        if not current:
            current_time = event.time
        current.append(event)
        if event.type_code != EV_SYN:
            continue
        if event.code == SYN_DROPPED:
            raise ValueError(
                "the recording has SYN_DROPPED at line %d" % event.line)
        if event.code != SYN_REPORT:
            continue
        groups.append((current_time, current))
        current = []
        current_time = None
    return groups


def round_ms(seconds):
    value = seconds * Decimal(1000)
    return int(value.quantize(Decimal("1"), rounding=ROUND_HALF_UP))


def registered_filter(register):
    """Return a predicate that keeps the events the register declares.

    uinput rejects nothing at injection, so an event whose type or code the
    replay device does not declare would reach the kernel unchecked; the
    predicate drops such events, for example the pen's switch events.
    """
    types = set()
    codes = {}
    bit_types = {"UI_SET_KEYBIT": EV_KEY, "UI_SET_ABSBIT": EV_ABS,
                 "UI_SET_SWBIT": EV_SW}
    for item in register.get("configuration", []):
        values = {int(str(value), 0) for value in item.get("data", [])}
        if item.get("type") == "UI_SET_EVBIT":
            types |= values
        elif item.get("type") in bit_types:
            codes.setdefault(bit_types[item["type"]], set()).update(values)

    def keep(event):
        if event.type_code not in types:
            return False
        allowed = codes.get(event.type_code)
        return allowed is None or event.code in allowed

    return keep


def build_plan(groups, register=None):
    """Return the --plan command list for the grouped pen events."""
    if register is None:
        register = PEN_REGISTER
    lines = [json.dumps(copy.deepcopy(register))]
    registered = registered_filter(register)

    def command(fields):
        lines.append(json.dumps({
            key: str(value) if not isinstance(value, list)
            else [str(item) for item in value]
            for key, value in fields.items()}))

    command({"command": "delay", "id": "1", "duration": 1000})
    if not groups:
        command({"command": "delay", "id": "1", "duration": 500})
        return lines
    origin = groups[0][0]
    previous_ms = 0
    for group_time, events in groups:
        now_ms = round_ms(group_time - origin)
        delay = now_ms - previous_ms
        if delay > 0:
            command({"command": "delay", "id": "1", "duration": delay})
        previous_ms = now_ms
        packed = []
        for event in events:
            if not registered(event):
                continue
            packed.extend(["0x%x" % event.type_code,
                           "0x%x" % event.code,
                           str(event.value)])
        command({"command": "inject", "id": "1", "events": packed})
    command({"command": "delay", "id": "1", "duration": 500})
    return lines


def write_plan(path, lines):
    with open(path, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")


def latency_stroke_starts(path):
    """Return the stroke_begin times in nanoseconds of a latency.csv.

    The times are in the probe clock, the same clock as the marks in the
    file. The recording's stroke_begin marks come from the application and
    let select_latency_strokes keep only the contact strokes that reached the
    canvas instead of UI taps or other touches.
    """
    starts = []
    with open(path, encoding="utf-8-sig") as handle:
        header = False
        for line in handle:
            if not line.strip() or line.startswith("#"):
                continue
            if not header:
                header = True
                continue
            if ",stroke_begin," in line:
                starts.append(int(line.split(",", 1)[0]))
    starts.sort()
    return starts


def contact_groups(groups):
    """Return [(start_ns, end_ns, first_group, last_group)] of BTN_TOUCH."""
    intervals = []
    start_ns = None
    start_index = None
    last_ns = None
    last_index = None
    for index, (group_time, events) in enumerate(groups):
        for event in events:
            event_ns = int(event.time * 1_000_000_000)
            last_ns = event_ns
            last_index = index
            if event.type_code != EV_KEY or event.code != BTN_TOUCH:
                continue
            if event.value and start_ns is None:
                start_ns = event_ns
                start_index = index
            elif not event.value and start_ns is not None:
                intervals.append((start_ns, event_ns, start_index, index))
                start_ns = None
                start_index = None
    if start_ns is not None and last_ns is not None:
        intervals.append((start_ns, last_ns + 1_000_000_000,
                          start_index, last_index))
    return intervals


def proximity_segments(groups):
    """Return [(first_group, last_group)] between BTN_DIGI down and up."""
    segments = []
    active = False
    start_index = None
    had_proximity = False
    for index, (_group_time, events) in enumerate(groups):
        for event in events:
            if event.type_code != EV_KEY or event.code != BTN_DIGI:
                continue
            had_proximity = True
            if event.value and not active:
                active = True
                start_index = index
            elif not event.value and active:
                segments.append((start_index, index))
                active = False
                start_index = None
    if active and start_index is not None:
        segments.append((start_index, len(groups) - 1))
    return segments if had_proximity else []


def select_latency_strokes(groups, stroke_starts,
                           tolerance_ns=200_000_000):
    """Keep the groups of the recorded contact strokes that were drawn.

    A contact interval is matched to one stroke_begin mark by nearest start,
    as session_analyze.match_intervals does. For every matched contact the
    surrounding pen-proximity segment is kept, including the hover events and
    the BTN_DIGI down/up edges, so the replay starts and ends each stroke with
    the same stylus state. Unmatched touches, such as the taps that choose a
    brush preset, stay out of the returned groups.
    """
    intervals = contact_groups(groups)
    matched = [None] * len(stroke_starts)
    used = set()
    for stroke_index, stroke_start in enumerate(stroke_starts):
        best_index = None
        best_distance = None
        for index, interval in enumerate(intervals):
            if index in used:
                continue
            distance = abs(interval[0] - stroke_start)
            if best_distance is None or distance < best_distance:
                best_index = index
                best_distance = distance
        if best_index is not None and best_distance <= tolerance_ns:
            matched[stroke_index] = best_index
            used.add(best_index)
    segments = proximity_segments(groups)
    selected = set()
    for index in used:
        _start_ns, _end_ns, first, last = intervals[index]
        containing = [segment for segment in segments
                      if segment[0] <= first and last <= segment[1]]
        if containing:
            selected.update(range(containing[0][0], containing[0][1] + 1))
        else:
            selected.update(range(first, last + 1))
    selected_groups = [group for index, group in enumerate(groups)
                       if index in selected]
    summary = {
        "latency_strokes": len(stroke_starts),
        "contact_intervals": len(intervals),
        "matched_strokes": sum(1 for item in matched if item is not None),
        "excluded_touches": len(intervals) - len(used),
        "selected_frames": len(selected_groups),
    }
    return selected_groups, summary


def read_plan(path):
    commands = []
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            line = line.strip()
            if line:
                commands.append(json.loads(line))
    return commands


def register_from_plan(path):
    """Return the register command of an existing plan file."""
    for command in read_plan(path):
        if command.get("command") == "register":
            return copy.deepcopy(command)
    raise ValueError("no register command in plan: %s" % path)


def _event_triples(events):
    if len(events) % 3:
        raise ValueError("an inject command has a partial event triple")
    return [(int(events[index], 16), int(events[index + 1], 16),
             int(events[index + 2]))
            for index in range(0, len(events), 3)]


def normalize_plan(commands):
    """Return [(time_ms, [(type, code, value)])] of actual state changes.

    A uinput device does not deliver an event whose value equals the current
    state, and a SYN_REPORT frame with no delivered event is not delivered.
    The register abs_info value starts the state, and keys and switches start
    at zero. The first frame time becomes zero so the fixed start and end
    delays are excluded from the comparison.
    """
    state = {}
    for command in commands:
        if command.get("command") != "register":
            continue
        for entry in command.get("abs_info", []):
            code = int(entry["code"], 16)
            state[(EV_ABS, code)] = int(entry["info"].get("value", "0"))
    frames = []
    elapsed_ms = 0
    for command in commands:
        kind = command.get("command")
        if kind == "delay":
            elapsed_ms += int(command.get("duration", "0"))
        elif kind == "inject":
            changed = []
            for type_code, code, value in _event_triples(
                    command.get("events", [])):
                if type_code == EV_SYN:
                    changed.append((type_code, code, value))
                    continue
                key = (type_code, code)
                if state.get(key, 0) == value:
                    continue
                state[key] = value
                changed.append((type_code, code, value))
            if len(changed) == 1 and changed[0][0] == EV_SYN \
                    and changed[0][1] == SYN_REPORT:
                continue
            if changed:
                frames.append((elapsed_ms, changed))
    if not frames:
        return []
    origin = frames[0][0]
    return [(time - origin, events) for time, events in frames]


def compare_plans(original_commands, converted_commands):
    """Compare event order and group intervals of two plans.

    Returns a dictionary with event_match (bool), frame counts and the
    interval difference statistics in milliseconds.
    """
    original = normalize_plan(original_commands)
    converted = normalize_plan(converted_commands)
    event_match = [events for _, events in original] == \
        [events for _, events in converted]
    offsets = [abs(after[0] - before[0])
               for before, after in zip(original, converted)]
    steps = []
    for index in range(1, len(original)):
        if index >= len(converted):
            break
        original_step = original[index][0] - original[index - 1][0]
        converted_step = converted[index][0] - converted[index - 1][0]
        steps.append(abs(converted_step - original_step))
    return {
        "event_match": event_match,
        "original_frames": len(original),
        "converted_frames": len(converted),
        "compared_frames": len(offsets),
        "max_frame_time_difference_ms": max(offsets) if offsets else 0,
        "mean_frame_time_difference_ms": (
            sum(offsets) / len(offsets) if offsets else 0.0),
        "max_interval_difference_ms": max(steps) if steps else 0,
        "mean_interval_difference_ms": (
            sum(steps) / len(steps) if steps else 0.0),
        "original_duration_ms": original[-1][0] if original else 0,
        "converted_duration_ms": converted[-1][0] if converted else 0,
    }


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("input", help="getevent -lt recording file")
    parser.add_argument("--out", required=True, help="output plan file")
    parser.add_argument("--device", default="sec_e-pen",
                        help="input device name or /dev/input path")
    parser.add_argument("--register-from",
                        help="plan file whose register command is copied")
    parser.add_argument("--compare",
                        help="original plan file to compare with the result")
    parser.add_argument("--match-latency",
                        help="latency.csv whose stroke_begin marks select the "
                             "drawn contact strokes to keep")
    args = parser.parse_args(argv[1:])

    try:
        with open(args.input, encoding="utf-8") as handle:
            text = handle.read()
        register = None
        if args.register_from:
            register = register_from_plan(args.register_from)
        events = extract_device_events(text, args.device)
        groups = group_events(events)
        selection = None
        if args.match_latency:
            starts = latency_stroke_starts(args.match_latency)
            groups, selection = select_latency_strokes(groups, starts)
            if selection["matched_strokes"] == 0:
                raise ValueError("no recorded stroke matches latency stroke_begin")
        lines = build_plan(groups, register=register)
        write_plan(args.out, lines)
    except (OSError, ValueError, KeyError) as error:
        print("error: %s" % error, file=sys.stderr)
        return 1
    print("events=%d frames=%d out=%s" % (len(events), len(groups), args.out))
    if selection is not None:
        print("matched_strokes=%d excluded_touches=%d "
              "contact_intervals=%d selected_frames=%d latency_strokes=%d" % (
                  selection["matched_strokes"], selection["excluded_touches"],
                  selection["contact_intervals"], selection["selected_frames"],
                  selection["latency_strokes"]))
    if args.compare:
        try:
            original = read_plan(args.compare)
            converted = read_plan(args.out)
            result = compare_plans(original, converted)
        except (OSError, ValueError, KeyError) as error:
            print("error: %s" % error, file=sys.stderr)
            return 1
        print("event_match=%s original_frames=%d converted_frames=%d "
              "max_interval_difference_ms=%.3f mean_interval_difference_ms=%.3f "
              "max_frame_time_difference_ms=%.3f "
              "mean_frame_time_difference_ms=%.3f "
              "original_duration_ms=%.3f converted_duration_ms=%.3f" % (
                  "yes" if result["event_match"] else "no",
                  result["original_frames"], result["converted_frames"],
                  result["max_interval_difference_ms"],
                  result["mean_interval_difference_ms"],
                  result["max_frame_time_difference_ms"],
                  result["mean_frame_time_difference_ms"],
                  result["original_duration_ms"] / 1000.0,
                  result["converted_duration_ms"] / 1000.0))
        if not result["event_match"]:
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
