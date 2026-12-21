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
#   scripts/perf/android-predict/latency.sh --serial ... --plan strokes.json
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
                  [--env NAME=VALUE] [--alternate NAME=VALUE1,VALUE2,...]
                  [--alternate-reverse-half] [--plan FILE] [--preset NAME]
                  [--rest-seconds N] [--trace] [--trace-seconds N]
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

package=io.github.serika12345.librepaint.dev
serial=${ANDROID_SERIAL:-}
apk=
do_build=1
runs=10
conditions=both
result=
experiment_env=()
alternate_name=
alternate_values=()
alternate_reverse_half=0
plan=
preset=
rest_seconds=0
do_trace=0
trace_seconds=0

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
            [[ -n "$alternate_name" && ${#alternate_values[@]} -ge 2 ]] || usage
            shift 2 ;;
        --alternate-reverse-half)
            alternate_reverse_half=1
            shift ;;
        --plan)
            [[ $# -ge 2 ]] || usage
            plan=$2
            shift 2 ;;
        --preset)
            [[ $# -ge 2 && -n "$2" ]] || usage
            preset=$2
            shift 2 ;;
        --rest-seconds)
            [[ $# -ge 2 && "$2" =~ ^[0-9]+$ ]] || usage
            rest_seconds=$2
            shift 2 ;;
        --trace) do_trace=1; shift ;;
        --trace-seconds)
            [[ $# -ge 2 && "$2" =~ ^[1-9][0-9]*$ ]] || usage
            do_trace=1
            trace_seconds=$2
            shift 2 ;;
        -h|--help) usage ;;
        *) usage ;;
    esac
done

[[ -n "$serial" ]] || usage
[[ "$runs" =~ ^[1-9][0-9]*$ ]] || usage
case "$conditions" in both|on|off) ;; *) usage ;; esac
# --alternate varies one environment value over the measured slots. With both
# prediction conditions it would vary two dimensions at once, so it requires
# one condition.
if [[ -n "$alternate_name" && "$conditions" == both ]]; then
    echo "error: --alternate needs --conditions on or off" >&2
    usage
fi
if (( alternate_reverse_half )) && [[ -z "$alternate_name" ]]; then
    echo "error: --alternate-reverse-half needs --alternate" >&2
    usage
fi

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
    "${adb_cmd[@]}" shell am force-stop "$package" >/dev/null 2>&1 || true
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

# Sign the APK with the machine development key.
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
refresh=$("${adb_cmd[@]}" shell dumpsys display 2>/dev/null \
    | grep -o 'renderFrameRate [0-9.]*' | head -n 1 | awk '{print $2}')
echo "device: api=$api_level size=$size render=$refresh"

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
"${adb_cmd[@]}" shell am start -W -n "$package/org.krita.android.MainActivity" >/dev/null
sleep 4
"${adb_cmd[@]}" shell am force-stop "$package"
"${adb_cmd[@]}" shell mkdir -p "$device_files" 2>/dev/null || true

# The brush preset is selected through the kritarc LastPreset keys. Without
# --preset the script leaves the app configuration and the run order alone.
kritarc_path=
kritarc_tmp=
if [[ -n "$preset" ]]; then
    kritarc_path=$("${adb_cmd[@]}" shell \
        "run-as $package sh -c 'find . -name librepaintrc -type f'" 2>/dev/null \
        | tr -d '\r' | head -n 1 || true)
    kritarc_path=${kritarc_path#./}
    if [[ -z "$kritarc_path" ]]; then
        echo "error: cannot find kritarc for $package" >&2
        exit 1
    fi
    echo "kritarc: $kritarc_path"

    read_kritarc() {
        "${adb_cmd[@]}" shell "run-as $package cat /data/user/0/$package/$kritarc_path" >"$1"
    }
    write_kritarc() {
        "${adb_cmd[@]}" shell "run-as $package sh -c 'cat > $kritarc_path'" <"$1"
    }
    update_kritarc_preset() {
        local id=$1
        kritarc_tmp="$result/kritarc.$$.tmp"
        local updated="$kritarc_tmp.new"
        read_kritarc "$kritarc_tmp"
        local args=("$here/kritarc_preset.py" "$kritarc_tmp" "$updated" --preset "$preset")
        if [[ -n "$id" ]]; then
            args+=(--id "$id")
        fi
        python3 "${args[@]}" >/dev/null
        write_kritarc "$updated"
        rm -f "$kritarc_tmp" "$updated"
    }
    # Write the preset into every LastPreset key already present.
    update_kritarc_preset ""
fi

canvas="$result/canvas.png"
python3 "$repo_root/scripts/perf/pen-latency/canvas.py" "$canvas"
scenario="$result/scenario.json"
if [[ -n "$plan" ]]; then
    # The layout of the opened document is the same as the run that produced
    # the plan, so the captured screen is not needed for the stylus path.
    [[ -f "$plan" ]] || { echo "error: the plan file does not exist: $plan" >&2; exit 1; }
    install -m 0644 "$plan" "$scenario"
fi
"${adb_cmd[@]}" push "$canvas" "$device_files/canvas.png" >/dev/null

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
        # An empty value turns the variable off (unset), and adb shell drops an
        # empty argument, so the switch is left out of the intent.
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

trace_config=/data/misc/perfetto-configs/librepaint-trace.cfg
trace_output=/data/misc/perfetto-traces/librepaint-trace.pftrace
trace_pid=
traced=0
trace_stopped=0

# The trace records the buffer lifecycle of the first (warm-up) hover run: the
# SurfaceFlinger layers, the atrace categories of the display path and the
# per-layer frame timeline. The warm-up is not part of the metric, so the
# dumpsys sampling does not disturb a measured run.
start_trace() {
    local run_dir=$1
    cat >"$run_dir/perfetto.cfg" <<EOF
buffers { size_kb: 65536 }
data_sources {
  config {
    name: "linux.ftrace"
    ftrace_config {
      ftrace_events: "sched/sched_switch"
      ftrace_events: "sched/sched_wakeup"
      atrace_categories: "sched"
      atrace_categories: "gfx"
      atrace_categories: "view"
      atrace_categories: "input"
      atrace_categories: "surfaceflinger"
      atrace_apps: "$package"
      buffer_size_kb: 65536
      drain_period_ms: 100
    }
  }
}
data_sources { config { name: "android.surfaceflinger.frametimeline" } }
duration_ms: 120000
EOF
    "${adb_cmd[@]}" push "$run_dir/perfetto.cfg" "$trace_config" >/dev/null
    trace_pid=$("${adb_cmd[@]}" shell perfetto --txt -c "$trace_config" \
        -o "$trace_output" --background | tr -d '\r' | tail -n 1)
    echo "   trace started: pid=$trace_pid"
}

stop_trace() {
    local run_dir=$1
    [[ -n "$trace_pid" ]] || return 0
    "${adb_cmd[@]}" shell kill -TERM "$trace_pid" >/dev/null 2>&1 || true
    sleep 3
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
total=$(python3 "$here/plan.py" slots "$conditions" "$runs")
echo "runs: $total slots (measured $runs per condition)"

attempt=0
failures=0
good_on=0
good_off=0
slot_env=()
scenario_ready=$([[ -n "$plan" ]] && echo 1 || echo 0)

for slot in $(seq 1 "$total"); do
    read -r condition prediction warmup \
        < <(python3 "$here/plan.py" slot "$slot" "$conditions")

    # One environment value can vary over the measured slots. The warm-up uses
    # the first value. With two values the measured slots alternate in slot
    # order; with three or more, one cycle measures every value once and each
    # cycle starts one value later. With --alternate-reverse-half the measured
    # order flips after the first half, so both values lead half of the pairs.
    slot_env=("${experiment_env[@]}")
    if [[ -n "$alternate_name" ]]; then
        alternate_index=$(python3 "$here/plan.py" alternate "$slot" "$runs" \
            "$alternate_reverse_half" "${#alternate_values[@]}")
        slot_env+=("$alternate_name=${alternate_values[$alternate_index]}")
    fi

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
        battery_temperature=$("${adb_cmd[@]}" shell dumpsys battery 2>/dev/null \
            | awk '/temperature:/ {print $2; exit}' || true)
        echo "   battery temperature: ${battery_temperature:-unknown}"

        # The blank document is on the display now. Its white rectangle gives
        # the display magnification and scroll position in display pixels, so
        # the stylus plan can stay inside the document.
        if [[ -n "$preset" ]]; then
            # The app reads LastPreset_<device id> when the stylus input
            # device changes. Register a short-lived uinput device to learn the
            # Android device id sequence, write the requested preset into the
            # key of the next device id, then start the app for this run.
            if (( scenario_ready == 0 )); then
                if ! start_app "$prediction" "$device_files/latency.csv"; then
                    "${adb_cmd[@]}" logcat -d >"$run_dir/logcat.txt" || true
                    exit 1
                fi
                screenshot="$result/document.raw"
                "${adb_cmd[@]}" exec-out screencap >"$screenshot"
                python3 "$here/scenario.py" --display "$size" --screenshot "$screenshot" \
                    --out "$scenario"
                scenario_ready=1
                "${adb_cmd[@]}" shell am force-stop "$package"
                "${adb_cmd[@]}" logcat -c
            fi
            cp "$scenario" "$run_dir/strokes.json"
            dummy_plan="$run_dir/register-delay.json"
            head -n 2 "$run_dir/strokes.json" >"$dummy_plan"
            "${adb_cmd[@]}" shell uinput - <"$dummy_plan" >/dev/null 2>&1 &
            dummy_pid=$!
            dummy_id=
            for _ in $(seq 1 100); do
                dummy_id=$("${adb_cmd[@]}" shell dumpsys input 2>/dev/null \
                    | tr -d '\r' \
                    | awk '/^  Device [0-9]+: LibrePaint Test Stylus$/ {gsub(":", "", $2); print $2; exit}' \
                    || true)
                [[ -n "$dummy_id" ]] && break
                sleep 0.1
            done
            wait "$dummy_pid" 2>/dev/null || true
            if [[ -z "$dummy_id" ]]; then
                echo "error: the stylus device did not register" >&2
                exit 1
            fi
            device_id=$((dummy_id + 1))
            update_kritarc_preset "$device_id"
            # The app selects the startup brush from LastPreset_-1, the key of
            # the mouse device (KoInputDevice uniqueTabletId -1). The replay
            # stylus does not always switch the paintop box to its own key, so
            # the startup key carries the requested preset as well.
            update_kritarc_preset "-1"
            echo "   preset: LastPreset_$device_id=$preset LastPreset_-1=$preset"
            if ! start_app "$prediction" "$device_files/latency.csv"; then
                "${adb_cmd[@]}" logcat -d >"$run_dir/logcat.txt" || true
                exit 1
            fi
        else
            if ! start_app "$prediction" "$device_files/latency.csv"; then
                "${adb_cmd[@]}" logcat -d >"$run_dir/logcat.txt" || true
                exit 1
            fi
            if (( scenario_ready == 0 )); then
                screenshot="$result/document.raw"
                "${adb_cmd[@]}" exec-out screencap >"$screenshot"
                python3 "$here/scenario.py" --display "$size" --screenshot "$screenshot" \
                    --out "$scenario"
                scenario_ready=1
            fi
            cp "$scenario" "$run_dir/strokes.json"
        fi
        if (( do_trace )) && (( warmup == 1 )) && (( traced == 0 )); then
            start_trace "$run_dir"
            traced=1
            trace_stopped=0
            traced_run=$run_dir
        fi

        # The process CPU time covers the stylus plan only, so the two canvas
        # modes are compared on the same work.
        app_pid=$("${adb_cmd[@]}" shell pidof "$package" | tr -d '\r' | awk '{print $1}')
        cpu_start=
        cpu_end=
        if [[ -n "$app_pid" ]]; then
            cpu_start=$("${adb_cmd[@]}" shell \
                "awk '{sub(/.*\\) /,\"\"); s+=\$12+\$13} END{print s+0}' /proc/$app_pid/task/*/stat" \
                2>/dev/null | tr -d '\r')
        fi

        # The injection runs in the background so the display state can be
        # sampled while the stylus moves.
        "${adb_cmd[@]}" shell uinput - <"$run_dir/strokes.json" &
        uinput_pid=$!
        if [[ "${traced_run:-}" == "$run_dir" ]]; then
            sleep 3
            sample_display_state "$run_dir"
            if (( trace_seconds > 3 )); then
                sleep $((trace_seconds - 3))
                stop_trace "$run_dir"
                trace_stopped=1
            fi
        fi
        if ! wait "$uinput_pid"; then
            stop_trace "$run_dir"
            "${adb_cmd[@]}" logcat -d -s UINPUT:* >"$run_dir/uinput.log" 2>&1 || true
            "${adb_cmd[@]}" logcat -d >"$run_dir/logcat.txt" || true
            echo "error: the stylus injection failed; see $run_dir" >&2
            exit 1
        fi
        if [[ -n "$app_pid" ]]; then
            cpu_end=$("${adb_cmd[@]}" shell \
                "awk '{sub(/.*\\) /,\"\"); s+=\$12+\$13} END{print s+0}' /proc/$app_pid/task/*/stat" \
                2>/dev/null | tr -d '\r')
            printf 'pid=%s\nstart_jiffies=%s\nend_jiffies=%s\n' \
                "$app_pid" "$cpu_start" "$cpu_end" >"$run_dir/cpu.txt"
        fi
        if [[ "${traced_run:-}" == "$run_dir" ]] && (( trace_stopped == 0 )); then
            stop_trace "$run_dir"
        fi
        sleep 2

        "${adb_cmd[@]}" pull "$device_files/latency.csv" "$run_dir/latency.csv" >/dev/null 2>&1 \
            || : >"$run_dir/latency.csv"
        "${adb_cmd[@]}" logcat -d >"$run_dir/logcat.txt" || true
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
battery_temperature=$battery_temperature
EOF
        for item in "${slot_env[@]}"; do
            printf 'env.%s=%s\n' "${item%%=*}" "${item#*=}" >>"$run_dir/meta.txt"
        done
        if [[ -n "$alternate_name" ]]; then
            printf 'alternate=%s\n' "$alternate_name" >>"$run_dir/meta.txt"
            printf 'alternate_value=%s\n' "${alternate_values[$alternate_index]}" \
                >>"$run_dir/meta.txt"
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
        if [[ "$condition" == on ]]; then
            good_on=$(( good_on + 1 ))
        else
            good_off=$(( good_off + 1 ))
        fi
    fi
    if (( rest_seconds > 0 && slot < total )); then
        echo "   rest ${rest_seconds}s"
        sleep "$rest_seconds"
    fi
done

if ! python3 "$here/plan.py" complete "$conditions" "$runs" "$good_on" "$good_off"; then
    echo "error: guarded runs on=$good_on off=$good_off, expected $runs per condition" >&2
    exit 1
fi

python3 "$here/analyze_latency.py" "$result"/run-* --json "$result/summary.json" \
    >"$result/summary.txt"
cat "$result/summary.txt"
if [[ -n "$alternate_name" ]]; then
    alternate_group_values=$(IFS=,; echo "${alternate_values[*]}")
    python3 "$here/analyze_latency.py" "$result"/run-* \
        --group-env "$alternate_name" \
        --group-values "$alternate_group_values" \
        --summary-grouped "$result" >/dev/null
fi
echo "pass: $result (failures=$failures)"
