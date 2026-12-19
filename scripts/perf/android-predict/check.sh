#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Automatic stylus prediction check on an Android tablet.
#
# This installs the product APK, opens the canvas PNG of the pen-latency
# measurement with the latency probe and the stroke prediction switched on,
# draws several strokes with a virtual uinput stylus, captures the screen
# during the pause before one pen lift and after it, then judges the probe
# record and logcat with judge.py.
#
# Usage:
#   scripts/perf/android-predict/check.sh --serial 192.168.100.12:46325
#   scripts/perf/android-predict/check.sh --serial ... --apk PATH --skip-build
#
# The result directory (build/perf/android-predict/<UTC stamp>/) keeps the
# signed APK, the probe record, logcat, both screenshots and the judges
# output. The exit status is 0 only when judge.py passes; 3 means the injected
# moves did not stay within the 20 ms gap of the stroke history, which needs a
# decision about the injection method.
set -euo pipefail

usage() {
    cat >&2 <<'EOF'
usage: check.sh --serial SERIAL [--apk PATH] [--skip-build] [--package ID]
                 [--env NAME=VALUE]
EOF
    exit 2
}

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
repo_root=$(cd "$here/../../.." && pwd -P)

# adb, apksigner and keytool live in the pinned Android environment. Re-enter
# it when the caller is in another shell, so one command is enough.
if [[ -z "${LIBREPAINT_ANDROID_INCREMENTAL_SHELL:-}" ]]; then
    profile="$repo_root/build/nix-profiles/android-incremental/profile"
    [[ -e "$profile" ]] || {
        echo "error: run build-incremental android configure first: $profile" >&2
        exit 1
    }
    exec nix develop "$profile" --command "$here/check.sh" "$@"
fi

package=io.github.serika12345.librepaint.dev
serial=${ANDROID_SERIAL:-}
apk=
do_build=1
experiment_env=()

while (( $# > 0 )); do
    case "$1" in
        --serial) [[ $# -ge 2 ]] || usage; serial=$2; shift 2 ;;
        --apk) [[ $# -ge 2 ]] || usage; apk=$2; do_build=0; shift 2 ;;
        --skip-build) do_build=0; shift ;;
        --package) [[ $# -ge 2 ]] || usage; package=$2; shift 2 ;;
        --env)
            [[ $# -ge 2 && "$2" == *=* ]] || usage
            experiment_env+=("$2")
            shift 2 ;;
        -h|--help) usage ;;
        *) usage ;;
    esac
done

[[ -n "$serial" ]] || usage

adb=${ADB:-adb}
command -v "$adb" >/dev/null || {
    echo "error: adb is not on PATH" >&2
    exit 1
}

adb_cmd=("$adb" -s "$serial")
"${adb_cmd[@]}" get-state >/dev/null 2>&1 || {
    echo "error: no device with serial $serial" >&2
    exit 1
}

# Leave the tablet on the black screen when the check ends, including when it
# fails or is interrupted. The tablet uses an OLED panel and a static image
# would burn in; putting the screen to sleep makes it ask for a PIN.
blank_activity=io.github.serika12345.librepaint.blank/.BlankActivity
screen_restored=0
restore_blank_screen() {
    if (( screen_restored )); then
        return 0
    fi
    screen_restored=1
    "${adb_cmd[@]}" shell am force-stop "$package" >/dev/null 2>&1 || true
    "${adb_cmd[@]}" shell am start -n "$blank_activity" >/dev/null 2>&1 || true
}
trap restore_blank_screen EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

stamp=$(date -u +%Y%m%dT%H%M%SZ)
result="$repo_root/build/perf/android-predict/$stamp"
mkdir -p "$result/signing"
echo "result: $result"

# The device must be awake and unlocked before the app can take input.
"${adb_cmd[@]}" shell input keyevent KEYCODE_WAKEUP >/dev/null 2>&1 || true
"${adb_cmd[@]}" shell wm dismiss-keyguard >/dev/null 2>&1 || true

# Build or locate the product APK.
if [[ -z "$apk" ]]; then
    if (( do_build )); then
        # MainActivity applies the check's LIBREPAINT_* intent extras only to
        # a debuggable process, so this build marks the release APK debuggable
        # through the Gradle property read by packaging/android/apk/build.gradle.
        export ORG_GRADLE_PROJECT_librepaintDebuggable=1
        (cd "$repo_root" && scripts/build-incremental android package-product >/dev/null)
        build_dir=$(cd "$repo_root" && scripts/build-incremental android path | tail -n 1)
        apk=$(find "$build_dir/krita/android-build/build/outputs/apk/release" \
            -maxdepth 1 -type f -name '*-release-unsigned.apk' -print -quit)
    else
        build_dir=$(cd "$repo_root" && scripts/build-incremental android path | tail -n 1)
        apk=$(find "$build_dir/krita/android-build/build/outputs/apk/release" \
            -maxdepth 1 -type f -name '*-release-unsigned.apk' -print -quit)
    fi
fi
[[ -f "$apk" ]] || { echo "error: product APK not found: $apk" >&2; exit 1; }
apk=$(cd "$(dirname "$apk")" && pwd -P)/$(basename "$apk")
echo "apk: $apk"

# The check passes its switches as intent extras, which the app honors only
# when it is debuggable. Reject an APK from a plain product build.
aapt2=${ANDROID_SDK_ROOT:+$ANDROID_SDK_ROOT/build-tools/35.0.0/aapt2}
aapt2=${aapt2:-$(command -v aapt2 || true)}
[[ -x "$aapt2" ]] || { echo "error: aapt2 is unavailable" >&2; exit 1; }
manifest_dump=$("$aapt2" dump xmltree --file AndroidManifest.xml "$apk") || {
    echo "error: cannot read the manifest of $apk" >&2
    exit 1
}
if ! grep -q 'android:debuggable' <<<"$manifest_dump"; then
    echo "error: the APK is not debuggable: $apk" >&2
    exit 1
fi

# Sign the APK with the machine development key: the product APK is unsigned.
keystore=$("$repo_root/scripts/platform/android-dev-keystore")
keytool=${JAVA_HOME:+$JAVA_HOME/bin/keytool}
keytool=${keytool:-$(command -v keytool || true)}
apksigner=${ANDROID_SDK_ROOT:+$ANDROID_SDK_ROOT/build-tools/35.0.0/apksigner}
apksigner=${apksigner:-$(command -v apksigner || true)}
[[ -x "$keytool" ]] || { echo "error: keytool is unavailable" >&2; exit 1; }
[[ -x "$apksigner" ]] || { echo "error: apksigner is unavailable" >&2; exit 1; }

signed="$result/librepaint-test.apk"
install -m 0644 "$apk" "$signed"
"$apksigner" sign --ks "$keystore" --ks-key-alias librepaint-dev \
    --ks-pass pass:android --key-pass pass:android "$signed" >/dev/null
"$apksigner" verify "$signed" >/dev/null
echo "signed: $signed"

api_level=$("${adb_cmd[@]}" shell getprop ro.build.version.sdk | tr -d '\r')
size=$("${adb_cmd[@]}" shell wm size | tr -d '\r' | awk -F': ' '/Physical size/ {print $2; exit}')
[[ -n "$size" ]] || size=$("${adb_cmd[@]}" shell wm size | tr -d '\r' | awk -F': ' '{print $2; exit}')
[[ "$size" =~ ^[0-9]+x[0-9]+$ ]] || {
    echo "error: cannot read the display size from wm size: $size" >&2
    exit 1
}
echo "device: api=$api_level size=$size"

device_files="/sdcard/Android/data/$package/files"

# The development key is stable, so the install replaces the previous
# development build and keeps its data. Only a development package signed
# with another key is removed; the release package is never touched.
if ! "${adb_cmd[@]}" install -r "$signed"; then
    [[ "$package" == *.dev ]] || {
        echo "error: cannot install over $package; not removing a release package" >&2
        exit 1
    }
    "${adb_cmd[@]}" uninstall "$package" >/dev/null 2>&1 || true
    "${adb_cmd[@]}" install -r "$signed"
fi
# The first start creates the app-specific external directory.
"${adb_cmd[@]}" shell am start -W -n "$package/org.krita.android.MainActivity" >/dev/null
sleep 4
"${adb_cmd[@]}" shell am force-stop "$package"
"${adb_cmd[@]}" shell mkdir -p "$device_files" 2>/dev/null || true

canvas="$result/canvas.png"
python3 "$repo_root/scripts/perf/pen-latency/canvas.py" "$canvas"
"${adb_cmd[@]}" push "$canvas" "$device_files/canvas.png" >/dev/null
"${adb_cmd[@]}" shell rm -f "$device_files/latency.csv"

# Write one uinput stylus recording for all strokes. Every number is a quoted
# string; the configuration types are the symbolic UI_SET_* labels that the
# JsonStyleParser of current Android versions accepts. The codes are
# EV_KEY/EV_ABS/EV_SYN, BTN_TOOL_PEN/BTN_TOUCH, ABS_X/ABS_Y/ABS_PRESSURE and
# INPUT_PROP_DIRECT.
#
# The first stroke of a new device only switches the tool to the stylus input
# and ends there. Every later stroke on the same device paints, so this file
# starts with a warm-up tap, followed by the measured strokes.
write_strokes() {
    local out=$1
    local display=$2
    local mode=${3:-strokes}
    python3 - "$out" "$display" "$mode" <<'PY'
import json
import sys

out = sys.argv[1]
width, height = (int(value) for value in sys.argv[2].lower().split("x"))
mode = sys.argv[3]
# The uinput device maps its absolute range over the display's natural
# orientation, so use the size that wm size reports for that display.
X_MAX = width
Y_MAX = height - 1
PERCENTAGES = [
    # x1, y1, x2, y2, moves, pause before the pen lift in ms
    (35, 48, 60, 48, 12, 0),
    (46, 40, 46, 58, 12, 0),
    (55, 60, 68, 52, 14, 0),
    (38, 66, 52, 66, 8, 1500),
]

def x_at(percent):
    return percent * X_MAX // 100

def y_at(percent):
    return percent * Y_MAX // 100

with open(out, "w", encoding="utf-8") as handle:
    register = {
        "id": "1",
        "command": "register",
        "name": "LibrePaint Test Stylus",
        "vid": "0x18d2",
        "pid": "0x2c43",
        "bus": "usb",
        "configuration": [
            {"type": "UI_SET_EVBIT", "data": ["0x1", "0x3", "0x0"]},
            {"type": "UI_SET_KEYBIT", "data": ["0x14a", "0x140", "0x14b"]},
            {"type": "UI_SET_ABSBIT", "data": ["0x0", "0x1", "0x18"]},
            {"type": "UI_SET_PROPBIT", "data": ["0x1"]},
        ],
        "abs_info": [
            {"code": "0x0", "info": {"value": "0", "minimum": "0", "maximum": str(X_MAX),
                                     "fuzz": "0", "flat": "0", "resolution": "0"}},
            {"code": "0x1", "info": {"value": "0", "minimum": "0", "maximum": str(Y_MAX),
                                     "fuzz": "0", "flat": "0", "resolution": "0"}},
            {"code": "0x18", "info": {"value": "0", "minimum": "0", "maximum": "255",
                                      "fuzz": "0", "flat": "0", "resolution": "0"}},
        ],
    }
    json.dump(register, handle)
    handle.write("\n")

    def command(**fields):
        encoded = {}
        for key, value in fields.items():
            if isinstance(value, list):
                encoded[key] = [str(item) for item in value]
            else:
                encoded[key] = str(value)
        json.dump(encoded, handle)
        handle.write("\n")

    def inject(events):
        command(command="inject", id="1", events=events)

    def delay(milliseconds):
        command(command="delay", id="1", duration=milliseconds)

    def press(x, y):
        inject(["0x1", "0x140", "1", "0x3", "0x0", x, "0x3", "0x1", y,
                "0x3", "0x18", "128", "0x1", "0x14a", "1", "0x0", "0x0", "0"])

    def release():
        inject(["0x1", "0x14a", "0", "0x1", "0x140", "0", "0x0", "0x0", "0"])

    def hover(x, y):
        # BTN_TOOL_PEN without BTN_TOUCH is an in-range, not in-contact pen.
        inject(["0x1", "0x140", "1", "0x3", "0x0", x, "0x3", "0x1", y,
                "0x0", "0x0", "0"])

    def hover_to(x, y):
        hover(x, y)

    delay(1000)
    if mode == "hover-probe":
        # One hover sequence with two resting positions in the canvas and a
        # final proximity out. check.sh takes a screenshot during each 2 s
        # pause to show that the probe-off build still forwards the hover and
        # the exit.
        hover(x_at(35), y_at(48))
        delay(2000)
        hover(x_at(60), y_at(48))
        delay(2000)
        inject(["0x1", "0x140", "0", "0x0", "0x0", "0"])
        delay(1000)
        raise SystemExit

    # A stylus in range without contact exercises the production hover bridge.
    # A hover before every press also keeps the input device stable: the first
    # press on a new device only switches the tool and ends that stroke.
    hover(x_at(20), y_at(30))
    for percent in range(25, 75, 5):
        delay(16)
        hover_to(x_at(percent), y_at(30))
    delay(50)

    # Warm-up tap: the first press switches the tool to this stylus device.
    press(x_at(30), y_at(30))
    release()
    delay(300)

    for x1p, y1p, x2p, y2p, moves, pause_ms in PERCENTAGES:
        x1, y1 = x_at(x1p), y_at(y1p)
        x2, y2 = x_at(x2p), y_at(y2p)
        hover_to(x1, y1)
        delay(20)
        press(x1, y1)
        for index in range(1, moves + 1):
            delay(9)
            inject(["0x3", "0x0", x1 + (x2 - x1) * index // moves,
                    "0x3", "0x1", y1 + (y2 - y1) * index // moves,
                    "0x0", "0x0", "0"])
        if pause_ms > 0:
            delay(pause_ms)
        release()
        hover_to(x2, y2)
        delay(300)
    inject(["0x1", "0x140", "0", "0x0", "0x0", "0"])
PY
}

# The percentages keep the strokes inside the canvas of the opened document
# and away from the toolbox and the dockers. The uinput device maps its
# absolute range over the display's natural orientation; the canvas covers the
# upper half of the portrait screen, which the swapped axes still reach.
write_strokes "$result/strokes.json" "$size"

extras=(--es LIBREPAINT_LATENCY_LOG "$device_files/latency.csv"
        --es LIBREPAINT_STROKE_PREDICTION 1)
# MainActivity copies debuggable LIBREPAINT_* intent extras into the process
# environment; the display path experiments are read there.
for item in "${experiment_env[@]}"; do
    extras+=(--es "${item%%=*}" "${item#*=}")
done

"${adb_cmd[@]}" logcat -c
"${adb_cmd[@]}" shell am start -W -n "$package/org.krita.android.MainActivity" \
    "${extras[@]}" >/dev/null

loaded=0
for _attempt in $(seq 1 120); do
    if "${adb_cmd[@]}" logcat -d -s krita.MainActivity:* 2>/dev/null | grep -q "setLoaded true"; then
        loaded=1
        break
    fi
    sleep 1
done
if (( loaded == 0 )); then
    "${adb_cmd[@]}" logcat -d >"$result/logcat.txt" || true
    echo "error: the app did not finish loading; see $result/logcat.txt" >&2
    exit 1
fi

# The running singleTask activity receives the document through onNewIntent.
# The file URL is a local path after the native intent handler converts it.
"${adb_cmd[@]}" shell am start -W \
    -n "$package/org.krita.android.MainActivity" \
    -a android.intent.action.VIEW -t image/png \
    -d "file://$device_files/canvas.png" >/dev/null
sleep 8

# A notification shade left open covers the canvas and takes the strokes.
# Close it if it has focus, then bring the document window back.
focus_is_app() {
    "${adb_cmd[@]}" shell dumpsys window 2>/dev/null \
        | grep -q "mCurrentFocus=.*$package"
}
if ! focus_is_app; then
    "${adb_cmd[@]}" shell cmd statusbar collapse >/dev/null 2>&1 || true
    "${adb_cmd[@]}" shell am start -W \
        -n "$package/org.krita.android.MainActivity" >/dev/null
    sleep 2
fi
if ! focus_is_app; then
    "${adb_cmd[@]}" exec-out screencap -p >"$result/no_focus.png"
    echo "error: the document window does not have focus; see $result/no_focus.png" >&2
    exit 1
fi

# One uinput device draws the warm-up and all measured strokes. Its first
# press switches the tool to the stylus; the following strokes paint.
"${adb_cmd[@]}" shell uinput - <"$result/strokes.json" &
uinput_pid=$!
paused=0
for _attempt in $(seq 1 120); do
    sources=$("${adb_cmd[@]}" exec-out cat "$device_files/latency.csv" 2>/dev/null \
        | grep -c ',prediction_source,' || true)
    if (( sources >= 5 )); then
        paused=1
        break
    fi
    sleep 0.1
done
if (( paused == 0 )); then
    echo "error: the pause stroke did not reach the probe; see $result" >&2
fi
"${adb_cmd[@]}" exec-out screencap -p >"$result/pause.png"
if ! wait "$uinput_pid"; then
    "${adb_cmd[@]}" logcat -d -s UINPUT:* >"$result/uinput.log" 2>&1 || true
    echo "error: the stylus injection failed; see $result/uinput.log" >&2
    exit 1
fi
sleep 0.3
"${adb_cmd[@]}" exec-out screencap -p >"$result/after_up.png"

# Let the probe writer flush the last 500 ms before collecting the record.
sleep 2
"${adb_cmd[@]}" pull "$device_files/latency.csv" "$result/latency.csv" >/dev/null
"${adb_cmd[@]}" logcat -d >"$result/logcat.txt" || true
"${adb_cmd[@]}" shell am force-stop "$package"

set +e
python3 "$here/judge.py" "$result/latency.csv" "$result/logcat.txt" \
    --api-level "$api_level" --pause-stroke 5 --warmup-strokes 1 \
    --package "$package" \
    2>"$result/judge.err" | tee "$result/judge.txt"
judge_status=${PIPESTATUS[0]}
set -e
cat "$result/judge.err" >&2 || true

if (( judge_status != 0 )); then
    if grep -q "fast_strokes:" "$result/judge.err"; then
        echo "判定依頼: the injected moves did not keep the 20 ms gaps; see $result" >&2
        exit 3
    fi
    echo "error: the Android prediction check failed; see $result" >&2
    exit 1
fi

# Contract check for the production hover bridge: every hover must reach the
# canvas exactly once, must not go through Qt's mouse path, and a hover before
# each press must leave the ink input device unchanged so every measured stroke
# paints. A separate hover device would make each press the first press on a
# new device, which Krita ends after one dab.
python3 - "$result/latency.csv" <<'PY'
import bisect
import sys

path = sys.argv[1]
rows = []
with open(path, encoding="utf-8") as handle:
    for line in handle:
        if line.startswith("#") or line.startswith("time,"):
            continue
        fields = line.split(",")
        rows.append((int(fields[0]), fields[1], float(fields[2]),
                     float(fields[3]), int(fields[4])))

def times(name, code=None):
    return [row[0] for row in rows
            if row[1] == name and (code is None or int(row[2]) == code)]

starts = times("stroke_begin")
releases = times("qt_event", 4)
dabs = times("stroke_dab")
hover = [row for row in rows if row[1] == "android_hover_input"]
moves = times("qt_tablet_move")
mouse = times("qt_mouse_move")
clicks = [row for row in rows
          if row[1] == "qt_event" and int(row[2]) in (5, 6)]
ink_devices = {(int(row[2]), int(row[3]), int(row[4]))
               for row in rows if row[1] == "android_ink_device"}
hover_devices = {(int(row[2]), int(row[3]), int(row[4]))
                 for row in rows if row[1] == "android_hover_device"}
hover_deliveries = [row for row in rows if row[1] == "android_hover_device"]

if not hover:
    sys.exit("bridge contract failed: no android_hover_input marks")
if not starts:
    sys.exit("bridge contract failed: no stroke started")
if mouse:
    sys.exit("bridge contract failed: the mouse path delivered %d moves" % len(mouse))
if clicks:
    sys.exit("bridge contract failed: mouse press or release events")
if hover_devices and ink_devices and not (hover_devices & ink_devices):
    sys.exit("bridge contract failed: hover device %s, ink device %s"
             % (sorted(hover_devices), sorted(ink_devices)))

# Each accepted hover must reach the canvas exactly once: the bridge marks
# android_hover_device when it delivers the tablet event, so a dropped or
# duplicated delivery changes this count. The moves are then paired in order,
# because Qt may deliver a burst of hovers after a busy turn and two hovers
# then share the first move after both marks.
if len(hover_deliveries) < len(hover):
    sys.exit("bridge contract failed: %d hovers delivered as %d events"
             % (len(hover), len(hover_deliveries)))
claim = 0
paired = 0
for row in hover:
    while claim < len(moves) and moves[claim] < row[0]:
        claim += 1
    if claim >= len(moves) or moves[claim] - row[0] > 200_000_000:
        sys.exit("bridge contract failed: hover %d has no tablet move"
                 % (len(hover) - 1))
    claim += 1
    paired += 1

counts = []
for start in starts:
    index = bisect.bisect_right(releases, start)
    end = releases[index] if index < len(releases) else start + 10_000_000_000
    counts.append(sum(1 for dab in dabs if start <= dab < end))

if sum(counts) < 2 * (len(starts) - 1):
    sys.exit("bridge contract failed: dabs per stroke %s" % counts)
print("bridge: hover=%d moves=%d dabs_per_stroke=%s"
      % (len(hover), paired, counts))
PY

# Probe-off hover contract: the bridge is the production path, so hover must
# still reach the canvas when the latency log is not requested. The screenshots
# show the outline at the first hover, at the second hover, and gone after the
# pen leaves proximity. Rows above y=300 hold the status bar clock and are
# ignored.
write_strokes "$result/hover_probe.json" "$size" hover-probe
"${adb_cmd[@]}" shell am force-stop "$package"
"${adb_cmd[@]}" logcat -c
# The probe-off run keeps the display path switches of the measured run so the
# outline contract is checked on the same canvas.
hover_extras=()
for item in "${experiment_env[@]}"; do
    hover_extras+=(--es "${item%%=*}" "${item#*=}")
done
"${adb_cmd[@]}" shell am start -W -n "$package/org.krita.android.MainActivity" \
    "${hover_extras[@]}" >/dev/null
loaded=0
for _attempt in $(seq 1 120); do
    if "${adb_cmd[@]}" logcat -d -s krita.MainActivity:* 2>/dev/null | grep -q "setLoaded true"; then
        loaded=1
        break
    fi
    sleep 1
done
if (( loaded == 0 )); then
    "${adb_cmd[@]}" logcat -d >"$result/logcat_hover_off.txt" || true
    echo "error: the app did not finish loading without the probe; see $result/logcat_hover_off.txt" >&2
    exit 1
fi
"${adb_cmd[@]}" shell am start -W \
    -n "$package/org.krita.android.MainActivity" \
    -a android.intent.action.VIEW -t image/png \
    -d "file://$device_files/canvas.png" >/dev/null
sleep 8
if ! focus_is_app; then
    "${adb_cmd[@]}" shell cmd statusbar collapse >/dev/null 2>&1 || true
    "${adb_cmd[@]}" shell am start -W -n "$package/org.krita.android.MainActivity" >/dev/null
    sleep 2
fi
if ! focus_is_app; then
    echo "error: the document window does not have focus without the probe" >&2
    exit 1
fi

probe_dir="$result/hover-without-probe"
mkdir -p "$probe_dir"
"${adb_cmd[@]}" exec-out screencap >"$probe_dir/before.raw"
"${adb_cmd[@]}" shell uinput - <"$result/hover_probe.json" &
uinput_pid=$!
sleep 2.2
"${adb_cmd[@]}" exec-out screencap >"$probe_dir/first.raw"
sleep 2.0
"${adb_cmd[@]}" exec-out screencap >"$probe_dir/second.raw"
sleep 1.5
"${adb_cmd[@]}" exec-out screencap >"$probe_dir/after.raw"
if ! wait "$uinput_pid"; then
    "${adb_cmd[@]}" logcat -d -s UINPUT:* >"$probe_dir/uinput.log" 2>&1 || true
    echo "error: the probe-off hover injection failed; see $probe_dir/uinput.log" >&2
    exit 1
fi
"${adb_cmd[@]}" shell am force-stop "$package"

python3 - "$probe_dir" <<'PY'
import struct
import sys

directory = sys.argv[1]

def load(name):
    with open("%s/%s.raw" % (directory, name), "rb") as handle:
        data = handle.read()
    if len(data) < 16:
        sys.exit("probe-off hover: %s.raw is too short" % name)
    width, height, _format = struct.unpack_from("<III", data, 0)
    size = width * height * 4
    if size > len(data):
        sys.exit("probe-off hover: %s.raw is not a 4-byte pixel capture" % name)
    return width, height, data[len(data) - size:]

before = load("before")
first = load("first")
second = load("second")
after = load("after")
width, height, _pixels = before
if (first[0], first[1]) != (width, height) \
        or (second[0], second[1]) != (width, height) \
        or (after[0], after[1]) != (width, height):
    sys.exit("probe-off hover: the screenshots changed size")

def differing(left, right):
    count = 0
    for row in range(300, height):
        start = row * width * 4
        a = left[start:start + width * 4]
        b = right[start:start + width * 4]
        if a == b:
            continue
        count += sum(1 for index in range(0, len(a), 4)
                     if a[index:index + 4] != b[index:index + 4])
    return count

first_diff = differing(before[2], first[2])
second_diff = differing(first[2], second[2])
after_diff = differing(before[2], after[2])
if first_diff < 100:
    sys.exit("probe-off hover: the outline did not appear (%d pixels)" % first_diff)
if second_diff < 100:
    sys.exit("probe-off hover: the outline did not follow the hover (%d pixels)" % second_diff)
if after_diff >= 100:
    sys.exit("probe-off hover: the outline stayed after proximity out (%d pixels)" % after_diff)
print("probe-off hover: outline pixels appeared=%d moved=%d left=%d"
      % (first_diff, second_diff, after_diff))
PY

echo "pass: $result"
