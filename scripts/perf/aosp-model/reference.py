#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Reference executor and fixed test inputs for the AOSP motion model.

The FlatBuffer reader follows tflite_dump.py. The three operations of the
model run in double precision, with math.erf for the exact GELU. Only the
standard library is used.

The inputs and outputs are written to a CSV file for the C++ contract test.
Run without arguments after the model is installed in krita/data/predictor:

  python3 scripts/perf/aosp-model/reference.py
"""

import argparse
import csv
import math
import random
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
DEFAULT_MODEL = ROOT / "krita" / "data" / "predictor" / "motion_predictor_model.tflite"
DEFAULT_OUTPUT = ROOT / "libs" / "tools" / "tests" / "data" / "aosp_model_reference.csv"

INPUT_NAMES = ("r", "phi", "pressure", "tilt", "orientation")
OUTPUT_NAMES = ("r", "phi", "pressure", "z")
LENGTH = 5
RANDOM_SEED = 20261215
RANDOM_CASES = 40


def u8(d, o):
    return d[o]


def i8(d, o):
    return struct.unpack_from("<b", d, o)[0]


def u16(d, o):
    return struct.unpack_from("<H", d, o)[0]


def i32(d, o):
    return struct.unpack_from("<i", d, o)[0]


def u32(d, o):
    return struct.unpack_from("<I", d, o)[0]


def field(d, t, i):
    vt = t - i32(d, t)
    vsz = u16(d, vt)
    slot = 4 + 2 * i
    if slot >= vsz:
        return None
    off = u16(d, vt + slot)
    return None if off == 0 else t + off


def tab(d, p):
    return p + u32(d, p)


def vec(d, p):
    v = p + u32(d, p)
    return u32(d, v), v + 4


def string(d, p):
    n, s = vec(d, p)
    return d[s:s + n].decode("utf-8", "replace")


def tables(d, p):
    n, s = vec(d, p)
    return [tab(d, s + 4 * k) for k in range(n)]


def ints(d, p, fmt="<i", size=4):
    n, s = vec(d, p)
    return [struct.unpack_from(fmt, d, s + size * k)[0] for k in range(n)]


class Model:
    def __init__(self, path):
        d = Path(path).read_bytes()
        if d[4:8] != b"TFL3":
            raise ValueError("file identifier is not TFL3")
        m = tab(d, 0)

        codes = []
        for table in tables(d, field(d, m, 1)):
            tf = field(d, table, 3)
            if tf is not None:
                codes.append(i32(d, tf))
            else:
                df = field(d, table, 0)
                codes.append(i8(d, df) if df is not None else 0)
        for code in codes:
            if code not in (2, 9, 150):
                raise ValueError(f"unsupported operator code {code}")

        buffers = []
        for table in tables(d, field(d, m, 4)):
            df = field(d, table, 0)
            if df is None:
                buffers.append(b"")
            else:
                n, s = vec(d, df)
                buffers.append(d[s:s + n])

        subgraphs = tables(d, field(d, m, 2))
        if len(subgraphs) != 1:
            raise ValueError("expected one subgraph")
        subgraph = subgraphs[0]

        tensors = []
        for table in tables(d, field(d, subgraph, 0)):
            sf = field(d, table, 0)
            shape = ints(d, sf) if sf is not None else []
            type_field = field(d, table, 1)
            tensor_type = u8(d, type_field) if type_field is not None else 0
            if tensor_type != 0:
                raise ValueError("tensor is not float32")
            buffer_field = field(d, table, 2)
            buffer_index = u32(d, buffer_field) if buffer_field is not None else 0
            tensors.append({"shape": shape, "buffer": buffer_index})

        operators = []
        for table in tables(d, field(d, subgraph, 3)):
            opcode_field = field(d, table, 0)
            opcode_index = u32(d, opcode_field) if opcode_field is not None else 0
            input_field = field(d, table, 1)
            output_field = field(d, table, 2)
            inputs = ints(d, input_field) if input_field is not None else []
            outputs = ints(d, output_field) if output_field is not None else []
            operators.append(
                {"code": codes[opcode_index], "inputs": inputs, "outputs": outputs}
            )

        signature_inputs = {}
        signature_outputs = {}
        for signature in tables(d, field(d, m, 7)):
            key_field = field(d, signature, 2)
            if key_field is None or string(d, key_field) != "serving_default":
                continue
            for name, target in (("input", signature_inputs), ("output", signature_outputs)):
                map_field = field(d, signature, 0 if name == "input" else 1)
                for entry in tables(d, map_field):
                    name_field = field(d, entry, 0)
                    index_field = field(d, entry, 1)
                    tensor_name = string(d, name_field)
                    index = u32(d, index_field) if index_field is not None else 0
                    target[tensor_name] = index
            break

        if len(signature_inputs) != 5 or len(signature_outputs) != 4:
            raise ValueError("unexpected signature")

        self.tensors = tensors
        self.buffers = buffers
        self.operators = operators
        self.signature_inputs = signature_inputs
        self.signature_outputs = signature_outputs


def tensor_count(tensor):
    count = 1
    for dim in tensor["shape"]:
        count *= dim
    return count


def run_model(model, inputs):
    values = {}
    for index, tensor in enumerate(model.tensors):
        count = tensor_count(tensor)
        data = model.buffers[tensor["buffer"]]
        if data:
            values[index] = list(struct.unpack_from("<" + "f" * count, data, 0))
        else:
            values[index] = [0.0] * count

    for name in INPUT_NAMES:
        values[model.signature_inputs[name]] = [float(v) for v in inputs[name]]

    for operator in model.operators:
        code = operator["code"]
        if code == 2:  # CONCATENATION on the last axis
            result = []
            for input_index in operator["inputs"]:
                result.extend(values[input_index])
            values[operator["outputs"][0]] = result
        elif code == 9:  # FULLY_CONNECTED, weight [out, in]
            x = values[operator["inputs"][0]]
            weight = values[operator["inputs"][1]]
            bias = None
            if len(operator["inputs"]) > 2 and operator["inputs"][2] >= 0:
                bias = values[operator["inputs"][2]]
            output = values[operator["outputs"][0]]
            out_dim = len(output)
            in_dim = len(x)
            y = [0.0] * out_dim
            for j in range(out_dim):
                row_start = j * in_dim
                acc = bias[j] if bias is not None else 0.0
                for i in range(in_dim):
                    acc += weight[row_start + i] * x[i]
                y[j] = acc
            values[operator["outputs"][0]] = y
        elif code == 150:  # GELU, approximate = false
            x = values[operator["inputs"][0]]
            values[operator["outputs"][0]] = [
                v * 0.5 * (1.0 + math.erf(v / math.sqrt(2.0))) for v in x
            ]
        else:
            raise ValueError(f"unsupported operator code {code}")

    return {
        name: values[model.signature_outputs[name]] for name in OUTPUT_NAMES
    }


def float32(value):
    return struct.unpack("<f", struct.pack("<f", float(value)))[0]


def case_inputs(columns):
    return {
        name: [float32(v) for v in columns[name]] for name in INPUT_NAMES
    }


def make_random_cases():
    cases = []

    # The edges of the real range: r 0 to 50 and phi +-pi.
    zero = [0.0] * LENGTH
    cases.append(
        (
            "random_00",
            "random",
            case_inputs(
                {
                    "r": zero,
                    "phi": [math.pi] * LENGTH,
                    "pressure": [0.5] * LENGTH,
                    "tilt": zero,
                    "orientation": zero,
                }
            ),
        )
    )
    cases.append(
        (
            "random_01",
            "random",
            case_inputs(
                {
                    "r": [50.0] * LENGTH,
                    "phi": [-math.pi] * LENGTH,
                    "pressure": [1.0] * LENGTH,
                    "tilt": zero,
                    "orientation": zero,
                }
            ),
        )
    )

    rng = random.Random(RANDOM_SEED)
    for index in range(2, RANDOM_CASES):
        r = [rng.uniform(0.0, 50.0) for _ in range(LENGTH)]
        phi = [rng.uniform(-math.pi, math.pi) for _ in range(LENGTH)]
        pressure = [rng.uniform(0.0, 1.0) for _ in range(LENGTH)]
        if index % 2 == 0:
            tilt = [0.0] * LENGTH
            orientation = [0.0] * LENGTH
        else:
            tilt = [rng.uniform(-0.6, 0.6) for _ in range(LENGTH)]
            orientation = [rng.uniform(-2.0, 2.0) for _ in range(LENGTH)]
        cases.append(
            (
                f"random_{index:02d}",
                "random",
                case_inputs(
                    {
                        "r": r,
                        "phi": phi,
                        "pressure": pressure,
                        "tilt": tilt,
                        "orientation": orientation,
                    }
                ),
            )
        )
    return cases


def stroke_history(points, pressures, angle=0.0):
    """Runs the AOSP pushSample state on a stroke and returns its 5-sample buffers."""
    axis_from = None
    axis_to = None
    buffers = {name: [0.0] * LENGTH for name in INPUT_NAMES}

    for position, pressure in zip(points, pressures):
        if axis_to is None:
            axis_to = (position, pressure)
            continue

        vx = position[0] - axis_to[0][0]
        vy = position[1] - axis_to[0][1]
        r = math.hypot(vx, vy)
        phi = 0.0
        orientation = 0.0
        if axis_from is None:
            if r > 0.0:
                axis_phi = math.atan2(vy, vx)
                orientation = math.pi / 2.0 - angle - axis_phi
        else:
            ax = axis_to[0][0] - axis_from[0][0]
            ay = axis_to[0][1] - axis_from[0][1]
            axis_phi = math.atan2(ay, ax)
            phi = math.atan2(vy, vx) - axis_phi
            if math.hypot(ax, ay) > 0.0:
                orientation = math.pi / 2.0 - angle - axis_phi
        if r > 0.0:
            axis_from = axis_to
            axis_to = (position, pressure)

        pushed = {
            "r": r,
            "phi": phi,
            "pressure": pressure,
            "tilt": 0.0,
            "orientation": orientation,
        }
        for name in INPUT_NAMES:
            buffers[name] = buffers[name][1:] + [float32(pushed[name])]
    return buffers


def make_stroke_cases():
    interval_ms = 4.1667
    times = [interval_ms * i for i in range(12)]

    sine_points = [(1.2 * t, 30.0 * math.sin(2.0 * math.pi * 1.2 * t / 120.0)) for t in times]
    sine_pressures = [float32(0.5 + 0.2 * math.sin(t / 20.0)) for t in times]

    circle_points = [
        (30.0 * math.cos(2.0 * math.pi * t / 240.0), 30.0 * math.sin(2.0 * math.pi * t / 240.0))
        for t in times
    ]
    circle_pressures = [0.6] * len(times)

    line_points = [(4.0 * i, 0.0) for i in range(10)]
    line_pressures = [0.5] * len(line_points)

    return [
        ("sine", "sine", stroke_history(sine_points, sine_pressures)),
        ("circle", "circle", stroke_history(circle_points, circle_pressures)),
        ("line", "line", stroke_history(line_points, line_pressures)),
    ]


def write_csv(path, model):
    cases = make_random_cases() + make_stroke_cases()
    header = ["case", "kind"]
    for name in INPUT_NAMES:
        for index in range(LENGTH):
            header.append(f"input_{name}_{index}")
    for name in OUTPUT_NAMES:
        for index in range(LENGTH):
            header.append(f"output_{name}_{index}")

    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="") as handle:
        writer = csv.writer(handle, lineterminator="\n")
        writer.writerow(header)
        for case_name, kind, inputs in cases:
            outputs = run_model(model, inputs)
            row = [case_name, kind]
            for name in INPUT_NAMES:
                row.extend(format(v, ".17g") for v in inputs[name])
            for name in OUTPUT_NAMES:
                row.extend(format(v, ".17g") for v in outputs[name])
            writer.writerow(row)
    return len(cases)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--model", type=Path, default=DEFAULT_MODEL)
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    arguments = parser.parse_args()

    model = Model(arguments.model)
    count = write_csv(arguments.output, model)
    print(f"wrote {count} cases to {arguments.output}")


if __name__ == "__main__":
    main()
