#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Measure Android stylus hover and ink input-to-display latency.
#
# The script installs the debuggable product APK, opens the blank pen-latency
# canvas, draws the hover passes and ink strokes of
# scripts/perf/scenarios/pen-light.json with a uinput stylus, and pulls the
# latency probe record of every run. It alternates prediction on (the app's
# measurement setting) and off, and skips the first default run as warm-up.
# The stylus plan is generated from the white document rectangle of the opened
# canvas, so every stroke stays inside the document.
#
# Usage:
#   scripts/perf/android-predict/latency.sh --serial 192.168.100.15:40993
#   scripts/perf/android-predict/latency.sh --serial ... --runs 10
#   scripts/perf/android-predict/latency.sh --serial ... --apk APK --skip-build
#
# The result directory (build/perf/android-latency/<UTC stamp>/) holds one
# subdirectory per run with latency.csv, logcat.txt, meta.txt and the uinput
# recording, the signed APK, and summary.json from analyze_latency.py.
set -euo pipefail

usage() {
    cat >&2 <<'EOF'
usage: latency.sh --serial SERIAL [--runs N] [--apk PATH] [--skip-build]
                  [--package ID] [--conditions both|on|off] [--out DIR]
                  [--env NAME=VALUE] [--alternate NAME=VALUE1,VALUE2]
                  [--activity NAME] [--extra NAME=VALUE]
                  [--scenario FILE] [--targets FILE] [--targets-reverse-half]
                  [--trace] [--trace-all] [--trace-mode NAME]

--targets measures several apps alternately. Each line of FILE is
  NAME|PACKAGE|ACTIVITY|APK|KEY=VALUE,KEY=VALUE
and the first target must be LibrePaint so the stylus plan comes from its
canvas. --runs is the number of measured runs per target; one warm-up run of
the first target is added. The condition recorded in meta.txt is NAME.
--targets-reverse-half reverses the target order after the first half of the
measured slots, so each target leads half of the measured pairs.
--trace records the warm-up slot; --trace-all records every slot; --trace-mode
  records every slot whose target or condition is NAME. A trace ends ten
  seconds after the stylus plan of its slot, so it is never killed.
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
    exec nix develop "$profile" --command "$here/latency.sh" "$@"
fi

# The tablet is shared with the other Android experiments (andinput1,
# andpace2). One lock covers the whole run so two scripts cannot drive the
# stylus at once. A caller that already holds the lock exports the marker and
# the nested call skips it.
if [[ -z "${LIBREPAINT_DEVICE_LOCKED:-}" ]]; then
    exec flock /tmp/android-device.lock env LIBREPAINT_DEVICE_LOCKED=1 \
        "$here/latency.sh" "$@"
fi

package=io.github.serika12345.librepaint
serial=${ANDROID_SERIAL:-}
apk=
do_build=1
runs=10
conditions=both
result=
experiment_env=()
alternate_name=
alternate_values=()
activity=org.krita.android.MainActivity
intent_extras=()
scenario_file=
targets_file=
targets_reverse_half=0
do_trace=0
trace_all=0
trace_modes=()

while (( $# > 0 )); do
    case "$1" in
        --serial) [[ $# -ge 2 ]] || usage; serial=$2; shift 2 ;;
        --runs) [[ $# -ge 2 ]] || usage; runs=$2; shift 2 ;;
        --apk) [[ $# -ge 2 ]] || usage; apk=$2; do_build=0; shift 2 ;;
        --skip-build) do_build=0; shift ;;
        --package) [[ $# -ge 2 ]] || usage; package=$2; shift 2 ;;
        --conditions) [[ $# -ge 2 ]] || usage; conditions=$2; shift 2 ;;
        --out) [[ $# -ge 2 ]] || usage; result=$2; shift 2 ;;
        --env)
            [[ $# -ge 2 && "$2" == *=* ]] || usage
            experiment_env+=("$2")
            shift 2 ;;
        --alternate)
            [[ $# -ge 2 && "$2" == *=* ]] || usage
            alternate_name=${2%%=*}
            IFS=',' read -r -a alternate_values <<<"${2#*=}"
            [[ -n "$alternate_name" && ${#alternate_values[@]} -eq 2 ]] || usage
            shift 2 ;;
        --activity) [[ $# -ge 2 ]] || usage; activity=$2; shift 2 ;;
        --extra)
            [[ $# -ge 2 && "$2" == *=* ]] || usage
            intent_extras+=("$2")
            shift 2 ;;
        --scenario) [[ $# -ge 2 ]] || usage; scenario_file=$2; shift 2 ;;
        --targets) [[ $# -ge 2 ]] || usage; targets_file=$2; shift 2 ;;
        --targets-reverse-half)
            targets_reverse_half=1
            shift ;;
        --trace) do_trace=1; shift ;;
        --trace-all) do_trace=1; trace_all=1; shift ;;
        --trace-mode) do_trace=1; trace_modes+=("$2"); shift 2 ;;
        -h|--help) usage ;;
        *) usage ;;
    esac
done

[[ -n "$serial" ]] || usage
[[ "$runs" =~ ^[1-9][0-9]*$ ]] || usage
case "$conditions" in both|on|off) ;; *) usage ;; esac
if [[ -n "$scenario_file" && ! -f "$scenario_file" ]]; then
    echo "error: the scenario file does not exist: $scenario_file" >&2
    exit 1
fi
if [[ -n "$targets_file" && ! -f "$targets_file" ]]; then
    echo "error: the target file does not exist: $targets_file" >&2
    exit 1
fi
if [[ -n "$targets_file" && -n "$alternate_name" ]]; then
    echo "error: --targets cannot be combined with --alternate" >&2
    exit 2
fi
if (( targets_reverse_half )) && [[ -z "$targets_file" ]]; then
    echo "error: --targets-reverse-half needs --targets" >&2
    exit 2
fi
# --alternate varies one environment value over the measured slots. With both
# prediction conditions it would vary two dimensions at once, so it requires
# one condition.
if [[ -n "$alternate_name" && "$conditions" == both ]]; then
    echo "error: --alternate needs --conditions on or off" >&2
    usage
fi

target_names=()
target_packages=()
target_activities=()
target_apks=()
target_extra_specs=()
target_count=0
if [[ -n "$targets_file" ]]; then
    while IFS='|' read -r target_name target_package target_activity target_apk target_extras; do
        [[ -z "$target_name" ]] && continue
        [[ "$target_name" == \#* ]] && continue
        if [[ -z "$target_package" || -z "$target_activity" || -z "$target_apk" ]]; then
            echo "error: a target line needs NAME|PACKAGE|ACTIVITY|APK|EXTRAS: $target_name" >&2
            exit 1
        fi
        [[ -f "$target_apk" ]] || {
            echo "error: target APK does not exist: $target_apk" >&2
            exit 1
        }
        target_names+=("$target_name")
        target_packages+=("$target_package")
        target_activities+=("$target_activity")
        target_apks+=("$target_apk")
        target_extra_specs+=("$target_extras")
    done <"$targets_file"
    target_count=${#target_names[@]}
    if (( target_count == 0 )); then
        echo "error: the target file has no target" >&2
        exit 1
    fi
    package=${target_packages[0]}
    activity=${target_activities[0]}
    if [[ -z "$scenario_file" \
        && "${target_packages[0]}" != "io.github.serika12345.librepaint" ]]; then
        echo "error: the first target must be LibrePaint so the stylus plan comes from its canvas" >&2
        exit 1
    fi
fi
active_package=$package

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

# Leave the tablet on the black screen when the measurement ends, including
# when it fails or is interrupted. The tablet uses an OLED panel and a static
# image would burn in; putting the screen to sleep makes it ask for a PIN.
blank_activity=io.github.serika12345.librepaint.blank/.BlankActivity
screen_restored=0
restore_blank_screen() {
    if (( screen_restored )); then
        return 0
    fi
    screen_restored=1
    "${adb_cmd[@]}" shell am force-stop "$active_package" >/dev/null 2>&1 || true
    "${adb_cmd[@]}" shell am start -n "$blank_activity" >/dev/null 2>&1 || true
}
trap restore_blank_screen EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

stamp=$(date -u +%Y%m%dT%H%M%SZ)
if [[ -z "$result" ]]; then
    result="$repo_root/build/perf/android-latency/$stamp"
fi
mkdir -p "$result/signing"
result=$(cd "$result" && pwd -P)
echo "result: $result"

# The device must be awake and unlocked before the app can take input.
"${adb_cmd[@]}" shell input keyevent KEYCODE_WAKEUP >/dev/null 2>&1 || true
"${adb_cmd[@]}" shell wm dismiss-keyguard >/dev/null 2>&1 || true

# Sign the release APK with a local test key.
keystore="$result/signing/librepaint-test.p12"
keytool=${JAVA_HOME:+$JAVA_HOME/bin/keytool}
keytool=${keytool:-$(command -v keytool || true)}
apksigner=${ANDROID_SDK_ROOT:+$ANDROID_SDK_ROOT/build-tools/35.0.0/apksigner}
apksigner=${apksigner:-$(command -v apksigner || true)}
[[ -x "$keytool" ]] || { echo "error: keytool is unavailable" >&2; exit 1; }
[[ -x "$apksigner" ]] || { echo "error: apksigner is unavailable" >&2; exit 1; }

"$keytool" -genkeypair -noprompt \
    -keystore "$keystore" -storetype PKCS12 \
    -storepass android -keypass android \
    -alias librepaint-test -keyalg RSA -keysize 2048 -validity 10000 \
    -dname "CN=LibrePaint Android Test, O=LibrePaint, C=JP" >/dev/null

sign_apk() {
    local source=$1
    local destination=$2
    install -m 0644 "$source" "$destination"
    "$apksigner" sign --ks "$keystore" --ks-key-alias librepaint-test \
        --ks-pass pass:android --key-pass pass:android "$destination" >/dev/null
    "$apksigner" verify "$destination" >/dev/null
}

signed_apks=()
if (( target_count > 0 )); then
    for index in $(seq 0 $((target_count - 1))); do
        destination="$result/signing/${target_names[$index]}.apk"
        sign_apk "${target_apks[$index]}" "$destination"
        signed_apks+=("$destination")
        echo "signed: ${target_names[$index]} $destination"
    done
    signed=${signed_apks[0]}
    apk=${target_apks[0]}
else
    # Build or locate the product APK.
    if [[ -z "$apk" ]]; then
        if (( do_build )); then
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

    signed="$result/librepaint-test.apk"
    sign_apk "$apk" "$signed"
    echo "signed: $signed"
fi

api_level=$("${adb_cmd[@]}" shell getprop ro.build.version.sdk | tr -d '\r')
size=$("${adb_cmd[@]}" shell wm size | tr -d '\r' | awk -F': ' '/Physical size/ {print $2; exit}')
[[ -n "$size" ]] || size=$("${adb_cmd[@]}" shell wm size | tr -d '\r' | awk -F': ' '{print $2; exit}')
[[ "$size" =~ ^[0-9]+x[0-9]+$ ]] || {
    echo "error: cannot read the display size from wm size: $size" >&2
    exit 1
}
refresh=$("${adb_cmd[@]}" shell dumpsys display 2>/dev/null \
    | grep -o 'renderFrameRate [0-9.]*' | head -n 1 | awk '{print $2}')
echo "device: api=$api_level size=$size render=$refresh"

declare -A installed_packages=()
install_package() {
    local target_pkg=$1
    local target_apk=$2
    if [[ -n "${installed_packages[$target_pkg]:-}" ]]; then
        return 0
    fi
    "${adb_cmd[@]}" uninstall "$target_pkg" >/dev/null 2>&1 || true
    "${adb_cmd[@]}" install -r "$target_apk"
    installed_packages[$target_pkg]=1
    if [[ "$target_pkg" == "io.github.serika12345.librepaint" ]]; then
        "${adb_cmd[@]}" shell am start -W -n "$target_pkg/org.krita.android.MainActivity" \
            >/dev/null
        sleep 4
        "${adb_cmd[@]}" shell am force-stop "$target_pkg"
        "${adb_cmd[@]}" shell mkdir -p "/sdcard/Android/data/$target_pkg/files" \
            >/dev/null 2>&1 || true
    fi
}

if (( target_count > 0 )); then
    for index in $(seq 0 $((target_count - 1))); do
        install_package "${target_packages[$index]}" "${signed_apks[$index]}"
    done
else
    install_package "$package" "$signed"
fi

device_files="/sdcard/Android/data/$package/files"
canvas="$result/canvas.png"
scenario="$result/scenario.json"
if [[ "$package" == "io.github.serika12345.librepaint" ]]; then
    python3 "$repo_root/scripts/perf/pen-latency/canvas.py" "$canvas"
    "${adb_cmd[@]}" push "$canvas" "$device_files/canvas.png" >/dev/null
fi
scenario_ready=0
if [[ -n "$scenario_file" ]]; then
    cp "$scenario_file" "$scenario"
    scenario_ready=1
fi

# A notification shade left open covers the canvas and takes the strokes.
focus_is_app() {
    "${adb_cmd[@]}" shell dumpsys window 2>/dev/null \
        | grep -q "mCurrentFocus=.*$package"
}

start_app() {
    local prediction=$1
    local latency=$2
    local extras=(--es LIBREPAINT_LATENCY_LOG "$latency"
                  --es LIBREPAINT_STROKE_PREDICTION "$prediction")
    # MainActivity copies debuggable LIBREPAINT_* intent extras into the
    # process environment. The display path experiments are read there.
    local item
    for item in "${slot_env[@]}"; do
        # An empty value turns the variable off (unset), and adb shell drops
        # an empty argument, so the switch is left out of the intent.
        [[ "${item#*=}" == "" ]] && continue
        extras+=(--es "${item%%=*}" "${item#*=}")
    done
    # A target line's KEY=VALUE extras apply to its own app, so the
    # front-buffer default is recorded and passed with the target. An empty
    # value leaves the variable unset; adb shell drops an empty argument, so
    # the switch is left out of the intent.
    for item in "${active_extras[@]}"; do
        [[ "${item#*=}" == "" ]] && continue
        extras+=(--es "${item%%=*}" "${item#*=}")
    done
    "${adb_cmd[@]}" shell am start -W -n "$package/org.krita.android.MainActivity" \
        "${extras[@]}" >/dev/null
    local loaded=0
    for _attempt in $(seq 1 120); do
        if "${adb_cmd[@]}" logcat -d -s krita.MainActivity:* 2>/dev/null \
            | grep -q "setLoaded true"; then
            loaded=1
            break
        fi
        sleep 1
    done
    if (( loaded == 0 )); then
        echo "error: the app did not finish loading" >&2
        return 1
    fi
    "${adb_cmd[@]}" shell am start -W -n "$package/org.krita.android.MainActivity" \
        -a android.intent.action.VIEW -t image/png \
        -d "file://$device_files/canvas.png" >/dev/null
    sleep 8
    if ! focus_is_app; then
        "${adb_cmd[@]}" shell cmd statusbar collapse >/dev/null 2>&1 || true
        "${adb_cmd[@]}" shell am start -W -n "$package/org.krita.android.MainActivity" >/dev/null
        sleep 2
    fi
    if ! focus_is_app; then
        echo "error: the document window does not have focus" >&2
        return 1
    fi
}

# Starts a reference app selected by package and activity. The mode and any
# other experiment value arrive as intent extras; the probe path uses the same
# LIBREPAINT_LATENCY_LOG key as LibrePaint so the pull and analysis stay the
# same.
start_reference() {
    local latency=$1
    local extras=(--es LIBREPAINT_LATENCY_LOG "$latency")
    local item
    for item in "${slot_env[@]}"; do
        # An empty value turns the variable off (unset), and adb shell drops
        # an empty argument, so the switch is left out of the intent.
        [[ "${item#*=}" == "" ]] && continue
        extras+=(--es "${item%%=*}" "${item#*=}")
    done
    for item in "${active_extras[@]}"; do
        [[ "${item#*=}" == "" ]] && continue
        extras+=(--es "${item%%=*}" "${item#*=}")
    done
    "${adb_cmd[@]}" shell am start -W -n "$package/$activity" \
        "${extras[@]}" >/dev/null
    local ready=0
    for _attempt in $(seq 1 80); do
        if "${adb_cmd[@]}" logcat -d -s reference:I 2>/dev/null \
            | grep -q "reference ready"; then
            ready=1
            break
        fi
        if "${adb_cmd[@]}" logcat -d -s reference:I 2>/dev/null \
            | grep -q "reference unavailable"; then
            break
        fi
        sleep 0.5
    done
    if (( ready == 0 )); then
        echo "error: the reference app did not become ready" >&2
        return 1
    fi
    sleep 1
    if ! focus_is_app; then
        "${adb_cmd[@]}" shell cmd statusbar collapse >/dev/null 2>&1 || true
        "${adb_cmd[@]}" shell am start -W -n "$package/$activity" \
            "${extras[@]}" >/dev/null
        sleep 1
    fi
    if ! focus_is_app; then
        echo "error: the reference app does not have focus" >&2
        return 1
    fi
}

trace_config=/data/misc/perfetto-configs/librepaint-trace.cfg
trace_output=/data/misc/perfetto-traces/librepaint-trace.pftrace
trace_pid=
traced=0

# The trace records the buffer lifecycle of the slots it covers: the
# SurfaceFlinger layers, the atrace categories of the display path and the
# per-layer frame timeline. Perfetto ends on the configured duration, ten
# seconds after the stylus plan, so no one kills the tracing process and the
# device cannot panic inside a signal.
plan_millis() {
    python3 - "$1" "$2" <<'PY'
import json
import sys
total = 0.0
with open(sys.argv[1], encoding="utf-8") as handle:
    for line in handle:
        line = line.strip()
        if not line:
            continue
        entry = json.loads(line)
        if entry.get("command") == "delay":
            total += float(entry.get("duration", 0))
print(int(total) + int(sys.argv[2]))
PY
}

start_trace() {
    local run_dir=$1
    local trace_ms
    trace_ms=$(plan_millis "$run_dir/strokes.json" 10000)
    cat >"$run_dir/perfetto.cfg" <<EOF
buffers { size_kb: 65536 }
data_sources {
  config {
    name: "linux.ftrace"
    ftrace_config {
      atrace_categories: "surfaceflinger"
      buffer_size_kb: 65536
      drain_period_ms: 100
    }
  }
}
data_sources { config { name: "android.surfaceflinger.frametimeline" } }
duration_ms: $trace_ms
EOF
    "${adb_cmd[@]}" push "$run_dir/perfetto.cfg" "$trace_config" >/dev/null
    trace_pid=$("${adb_cmd[@]}" shell perfetto --txt -c "$trace_config" \
        -o "$trace_output" --background | tr -d '\r' | tail -n 1)
    echo "   trace started: pid=$trace_pid duration_ms=$trace_ms"
}

# Wait for the configured duration to end the trace, then collect it. The
# device-side loop looks at /proc, so this does not signal the process.
finish_trace() {
    local run_dir=$1
    [[ -n "$trace_pid" ]] || return 0
    "${adb_cmd[@]}" shell "while [ -d /proc/$trace_pid ]; do sleep 1; done" \
        >/dev/null 2>&1 || true
    "${adb_cmd[@]}" pull "$trace_output" "$run_dir/perfetto.pftrace" >/dev/null 2>&1 || true
    "${adb_cmd[@]}" shell rm -f "$trace_output" >/dev/null 2>&1 || true
    trace_pid=
}

sample_display_state() {
    local run_dir=$1
    "${adb_cmd[@]}" shell dumpsys SurfaceFlinger >"$run_dir/surfaceflinger-during.txt" 2>/dev/null || true
    "${adb_cmd[@]}" shell dumpsys display >"$run_dir/display-during.txt" 2>/dev/null || true
    "${adb_cmd[@]}" shell dumpsys SurfaceFlinger --list >"$run_dir/layers-during.txt" 2>/dev/null || true
}

# The warm-up is the first default run; the measured slots alternate off/on.
# A slot whose guard fails is marked excluded and re-run, so the alternation
# and the number of measured runs do not depend on a person re-running a run.
# plan.py owns the slot arithmetic, the alternation and the stop rule so they
# can be tested without a device.
#
# With --targets the slot order cycles through the targets, so every target
# sees the same display drift. The first slot is the warm-up of the first
# target and is not part of the metric.
if (( target_count > 0 )); then
    total=$(( target_count * runs + 1 ))
    echo "runs: $total slots (measured $runs per target, $target_count targets)"
else
    total=$(python3 "$here/plan.py" slots "$conditions" "$runs")
    echo "runs: $total slots (measured $runs per condition)"
fi

attempt=0
failures=0
good_on=0
good_off=0
declare -A good_targets=()
slot_env=()
active_extras=()
target_index=0

for slot in $(seq 1 "$total"); do
    if (( target_count > 0 )); then
        target_index=$(python3 "$here/plan.py" target "$slot" "$target_count" \
            "$runs" "$targets_reverse_half")
        condition=${target_names[$target_index]}
        prediction=0
        warmup=$(( slot == 1 ? 1 : 0 ))
        package=${target_packages[$target_index]}
        activity=${target_activities[$target_index]}
        signed=${signed_apks[$target_index]}
        active_extras=()
        if [[ -n "${target_extra_specs[$target_index]}" ]]; then
            IFS=',' read -r -a active_extras <<<"${target_extra_specs[$target_index]}"
        fi
    else
        read -r condition prediction warmup \
            < <(python3 "$here/plan.py" slot "$slot" "$conditions")
        active_extras=("${intent_extras[@]}")
    fi
    device_files="/sdcard/Android/data/$package/files"
    active_package=$package

    # One environment value can vary over the measured slots, alternating in
    # slot order. The warm-up uses the first value.
    slot_env=("${experiment_env[@]}")
    if [[ -n "$alternate_name" ]]; then
        if (( warmup == 1 )); then
            alternate_index=0
        else
            alternate_index=$(( (slot - 2) % 2 ))
        fi
        slot_env+=("$alternate_name=${alternate_values[$alternate_index]}")
    fi

    # The app of this slot is installed once; a repeated target keeps its
    # installation. This also restores a package after a device reboot.
    install_package "$package" "$signed"

    while true; do
        attempt=$(( attempt + 1 ))
        run_dir=$(printf "%s/run-%02d" "$result" "$attempt")
        mkdir -p "$run_dir"
        echo "== slot $slot/$total attempt $attempt condition=$condition warmup=$warmup"

        "${adb_cmd[@]}" shell input keyevent KEYCODE_WAKEUP >/dev/null 2>&1 || true
        "${adb_cmd[@]}" shell wm dismiss-keyguard >/dev/null 2>&1 || true
        "${adb_cmd[@]}" shell am force-stop "$package"
        "${adb_cmd[@]}" shell rm -f "$device_files/latency.csv"
        "${adb_cmd[@]}" logcat -c

        if [[ "$package" == "io.github.serika12345.librepaint" ]]; then
            if ! start_app "$prediction" "$device_files/latency.csv"; then
                "${adb_cmd[@]}" logcat -d >"$run_dir/logcat.txt" || true
                exit 1
            fi
        else
            if ! start_reference "$device_files/latency.csv"; then
                echo "error: the reference app is unavailable or did not start" >&2
                "${adb_cmd[@]}" logcat -d >"$run_dir/logcat.txt" || true
                exit 1
            fi
        fi

        # The blank document is on the display now. Its white rectangle gives
        # the display magnification and scroll position in display pixels, so
        # the stylus plan can stay inside the document.
        if (( scenario_ready == 0 )); then
            screenshot="$result/document.raw"
            "${adb_cmd[@]}" exec-out screencap >"$screenshot"
            python3 "$here/scenario.py" --display "$size" --screenshot "$screenshot" \
                --out "$scenario"
            scenario_ready=1
        fi

        cp "$scenario" "$run_dir/strokes.json"
        trace_this_run=0
        traced_run=
        if (( do_trace )); then
            if (( trace_all )) || { (( warmup == 1 )) && (( traced == 0 )); }; then
                trace_this_run=1
            fi
            for traced_mode in "${trace_modes[@]}"; do
                if [[ "$condition" == "$traced_mode" ]]; then
                    trace_this_run=1
                fi
            done
        fi
        if (( trace_this_run )); then
            start_trace "$run_dir"
            traced=1
            traced_run=$run_dir
        fi

        # The injection runs in the background so the display state can be
        # sampled while the stylus moves.
        "${adb_cmd[@]}" shell uinput - <"$run_dir/strokes.json" &
        uinput_pid=$!
        if [[ "${traced_run:-}" == "$run_dir" ]]; then
            sleep 3
            sample_display_state "$run_dir"
            # The front buffer is visible while the app renders every vsync.
            # Capture 65 % into the plan, inside the strokes, before the app
            # goes idle and the compositor shows its own blank buffer again.
            measured_s=$(($(plan_millis "$run_dir/strokes.json" 0) * 65 / 100000))
            if (( measured_s > 3 )); then
                sleep $((measured_s - 3))
            fi
            "${adb_cmd[@]}" exec-out screencap -p >"$run_dir/screen-during.png" 2>/dev/null || true
        fi
        if ! wait "$uinput_pid"; then
            finish_trace "$run_dir"
            "${adb_cmd[@]}" logcat -d -s UINPUT:* >"$run_dir/uinput.log" 2>&1 || true
            "${adb_cmd[@]}" logcat -d >"$run_dir/logcat.txt" || true
            echo "error: the stylus injection failed; see $run_dir" >&2
            exit 1
        fi
        if [[ "${traced_run:-}" == "$run_dir" ]]; then
            finish_trace "$run_dir"
        fi
        sleep 2

        "${adb_cmd[@]}" pull "$device_files/latency.csv" "$run_dir/latency.csv" >/dev/null 2>&1 \
            || : >"$run_dir/latency.csv"
        "${adb_cmd[@]}" logcat -d >"$run_dir/logcat.txt" || true
        # Keep the drawn frame before the app exits, so the result can show
        # that the front buffer did not tear or drop the stroke.
        if [[ "$condition" == "front-buffer" ]]; then
            "${adb_cmd[@]}" exec-out screencap -p >"$run_dir/screen-after.png" 2>/dev/null || true
        fi
        "${adb_cmd[@]}" shell am force-stop "$package"

        cat >"$run_dir/meta.txt" <<EOF
run=$attempt
slot=$slot
condition=$condition
prediction=$prediction
warmup=$warmup
serial=$serial
display=$size
render_frame_rate=$refresh
api=$api_level
EOF
        for item in "${slot_env[@]}"; do
            printf 'env.%s=%s\n' "${item%%=*}" "${item#*=}" >>"$run_dir/meta.txt"
        done
        for item in "${active_extras[@]}"; do
            printf 'app.%s=%s\n' "${item%%=*}" "${item#*=}" >>"$run_dir/meta.txt"
        done
        if (( target_count > 0 )); then
            printf 'target=%s\n' "$condition" >>"$run_dir/meta.txt"
        fi
        if [[ -n "$alternate_name" ]]; then
            printf 'alternate=%s\n' "$alternate_name" >>"$run_dir/meta.txt"
        fi

        guard_status=0
        python3 "$here/analyze_latency.py" --guard "$run_dir" --package "$package" \
            >"$run_dir/guard.json" || guard_status=$?
        if (( guard_status == 0 )); then
            echo "   guard passed: $(wc -l <"$run_dir/latency.csv") rows"
            break
        fi

        reason=$(python3 - "$run_dir/guard.json" <<'PY'
import json
import sys
try:
    with open(sys.argv[1], encoding="utf-8") as handle:
        data = json.load(handle)
    print("; ".join(data.get("reasons", [])) or "guard failed")
except Exception as error:
    print("guard failed: %s" % error)
PY
)
        printf 'excluded=1\nexclude_reason=%s\n' "$reason" >>"$run_dir/meta.txt"
        failures=$(( failures + 1 ))
        echo "   excluded: $reason" >&2
        if python3 "$here/plan.py" stop "$failures"; then
            echo "error: more than 3 runs failed the guard; stopping" >&2
            exit 1
        fi
        echo "   re-running slot $slot"
    done

    if (( warmup == 0 )); then
        if (( target_count > 0 )); then
            good_targets[$target_index]=$(( ${good_targets[$target_index]:-0} + 1 ))
        elif [[ "$condition" == on ]]; then
            good_on=$(( good_on + 1 ))
        else
            good_off=$(( good_off + 1 ))
        fi
    fi
done

if (( target_count > 0 )); then
    complete=1
    for index in $(seq 0 $((target_count - 1))); do
        count=${good_targets[$index]:-0}
        if (( count < runs )); then
            echo "error: guarded runs for ${target_names[$index]}=$count, expected $runs" >&2
            complete=0
        fi
    done
    (( complete == 1 )) || exit 1
else
    if ! python3 "$here/plan.py" complete "$conditions" "$runs" "$good_on" "$good_off"; then
        echo "error: guarded runs on=$good_on off=$good_off, expected $runs per condition" >&2
        exit 1
    fi
fi

analysis_conditions=$conditions
analysis_arguments=()
if (( target_count > 0 )); then
    analysis_conditions=$(IFS=,; echo "${target_names[*]}")
    analysis_arguments=(--stages --stages-json "$result/stages.json")
fi
python3 "$here/analyze_latency.py" "$result"/run-* --json "$result/summary.json" \
    --conditions "$analysis_conditions" "${analysis_arguments[@]}" \
    >"$result/summary.txt"
cat "$result/summary.txt"
echo "pass: $result (failures=$failures)"
