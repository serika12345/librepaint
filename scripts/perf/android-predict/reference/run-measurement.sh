#!/usr/bin/env bash
# Measures the Android pen reference app and the current LibrePaint build
# alternately. The target order cycles LibrePaint, swap-earliest,
# swap-deadline and front-buffer, so every target sees the same display drift.
#
# Usage:
#   scripts/perf/android-predict/reference/run-measurement.sh \
#       --serial SERIAL --product-apk PATH --runs 10 [--out DIR]
#
# The app APKs are signed by latency.sh with the local test key. The first
# target is LibrePaint so the stylus plan comes from its canvas rectangle.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd -P)
repo_root=$(cd "$here/../../../.." && pwd -P)
serial=${ANDROID_SERIAL:-}
product_apk=
reference_apk=$here/reference.apk
runs=10
out=
skip_wait=0
state_file=/home/masato/Documents/librepaint/build/agent-loop/oc-android.state

usage() {
    cat >&2 <<'EOF'
usage: run-measurement.sh --serial SERIAL --product-apk PATH
                          [--reference-apk PATH] [--runs N] [--out DIR]
                          [--skip-wait]
EOF
    exit 2
}

while (( $# > 0 )); do
    case "$1" in
        --serial) [[ $# -ge 2 ]] || usage; serial=$2; shift 2 ;;
        --product-apk) [[ $# -ge 2 ]] || usage; product_apk=$2; shift 2 ;;
        --reference-apk) [[ $# -ge 2 ]] || usage; reference_apk=$2; shift 2 ;;
        --runs) [[ $# -ge 2 ]] || usage; runs=$2; shift 2 ;;
        --out) [[ $# -ge 2 ]] || usage; out=$2; shift 2 ;;
        --skip-wait) skip_wait=1; shift ;;
        *) usage ;;
    esac
done

[[ -n "$serial" ]] || usage
[[ -f "$product_apk" ]] || { echo "error: product APK not found: $product_apk" >&2; exit 1; }
[[ -f "$reference_apk" ]] || { echo "error: reference APK not found: $reference_apk" >&2; exit 1; }

# Hold the device lock for the preflight and the measurement. Nested
# latency.sh calls see the marker and do not take the lock again.
if [[ -z "${LIBREPAINT_DEVICE_LOCKED:-}" ]]; then
    exec flock /tmp/android-device.lock env LIBREPAINT_DEVICE_LOCKED=1 "$0" "$@"
fi
# andinput1 and andpace2 use the same tablet. Refuse to start while one of
# their measurements is running; the bracket keeps this check from matching
# its own command line.
if pgrep -f "[l]atency\.sh" >/dev/null; then
    echo "error: another latency.sh is running on the tablet" >&2
    exit 1
fi

# andtl1 uses the tablet before this experiment. Wait for the worker pid once,
# then wait on that value so a state file rewrite cannot move the target.
if (( skip_wait == 0 )); then
    p=$(sed -n "s/^pid=//p" "$state_file")
    [ -n "$p" ] || { echo "pid empty"; exit 1; }
    until ! kill -0 "$p" 2>/dev/null; do sleep 60; done
fi

profile="$repo_root/build/nix-profiles/android-incremental/profile"
[[ -e "$profile" ]] || {
    echo "error: run build-incremental android configure first: $profile" >&2
    exit 1
}
# adb is in the pinned Android SDK, which the profile exports.
sdk=$(sed -n 's/.*export ANDROID_SDK_ROOT=\([^\\]*\).*/\1/p' "$profile" | head -n1)
adb=$sdk/platform-tools/adb
[[ -x "$adb" ]] || { echo "error: adb not found in $sdk" >&2; exit 1; }
adb_cmd=("$adb" -s "$serial")
"${adb_cmd[@]}" get-state >/dev/null 2>&1 || {
    echo "error: no device with serial $serial" >&2
    exit 1
}

pkg=io.github.serika12345.librepaint.reference
activity=.ReferenceActivity
blank=io.github.serika12345.librepaint.blank/.BlankActivity

"${adb_cmd[@]}" install -r "$reference_apk" >/dev/null \
    || { "${adb_cmd[@]}" uninstall "$pkg" >/dev/null 2>&1 || true; \
         "${adb_cmd[@]}" install "$reference_apk" >/dev/null; }

size=$("${adb_cmd[@]}" shell wm size | tr -d '\r' \
    | awk -F': ' '/Physical size/ {print $2; exit}')
[[ -n "$size" ]] || size=$("${adb_cmd[@]}" shell wm size | tr -d '\r' \
    | awk -F': ' '{print $2; exit}')

preflight_dir=$(mktemp -d /tmp/opencode/andref2-preflight.XXXXXX)
short_spec=$preflight_dir/short.json
short_strokes=$preflight_dir/strokes.json
cat >"$short_spec" <<'EOF'
{
  "name": "preflight",
  "trajectory": {
    "hover_passes": 1,
    "strokes": 1,
    "speed": 0.5,
    "dwell": 0.1,
    "rate": 240.0,
    "margin": 0.1
  }
}
EOF
python3 "$repo_root/scripts/perf/android-predict/scenario.py" \
    --display "$size" --view-scale 0.3 --scroll 200,200 \
    --scenario "$short_spec" --out "$short_strokes"

declare -A mode_usable=()
declare -A mode_reason=()

preflight_mode() {
    local target_mode=$1
    local target_dir="$preflight_dir/$target_mode"
    local attempt ids presents inputs deadline_marks gpu_marks vsync_marks
    for attempt in 1 2; do
        rm -rf "$target_dir"
        mkdir -p "$target_dir"
        "${adb_cmd[@]}" logcat -c
        "${adb_cmd[@]}" shell am force-stop "$pkg"
        "${adb_cmd[@]}" shell am start -W -n "$pkg/$activity" \
            --es mode "$target_mode" \
            --es LIBREPAINT_LATENCY_LOG "/sdcard/Android/data/$pkg/files/latency.csv" \
            >/dev/null
        sleep 1
        "${adb_cmd[@]}" shell uinput - <"$short_strokes" >/dev/null 2>&1 || true
        sleep 1
        "${adb_cmd[@]}" pull "/sdcard/Android/data/$pkg/files/latency.csv" \
            "$target_dir/latency.csv" >/dev/null 2>&1 || true
        "${adb_cmd[@]}" logcat -d -s reference:I >"$target_dir/logcat.txt" 2>/dev/null || true
        ids=$(grep -c ',android_frame_id,' "$target_dir/latency.csv" 2>/dev/null || true)
        presents=$(grep -c ',android_present,' "$target_dir/latency.csv" 2>/dev/null || true)
        inputs=$(grep -c ',android_ink_input,' "$target_dir/latency.csv" 2>/dev/null || true)
        deadline_marks=$(grep -c ',android_deadline_present,' "$target_dir/latency.csv" 2>/dev/null || true)
        gpu_marks=$(grep -c ',front_gpu_finish,' "$target_dir/latency.csv" 2>/dev/null || true)
        vsync_marks=$(grep -c ',android_vsync,' "$target_dir/latency.csv" 2>/dev/null || true)
        ids=${ids:-0}
        presents=${presents:-0}
        inputs=${inputs:-0}
        deadline_marks=${deadline_marks:-0}
        gpu_marks=${gpu_marks:-0}
        vsync_marks=${vsync_marks:-0}
        if (( inputs > 0 )); then
            break
        fi
    done

    local reason=
    if (( inputs == 0 )); then
        reason="no ink input reached the app"
    elif [[ "$target_mode" == "front-buffer" ]]; then
        if grep -q "reference front_buffer=0" "$target_dir/logcat.txt"; then
            reason="EGL_KHR_mutable_render_buffer is unavailable"
        elif (( presents == 0 )); then
            reason="no display present timestamps"
        elif (( gpu_marks == 0 )); then
            reason="no front-buffer GPU finish marks"
        elif (( vsync_marks == 0 )); then
            reason="no vsync marks"
        fi
    elif [[ "$target_mode" == "swap-deadline" ]]; then
        if (( presents == 0 )); then
            reason="no display present timestamps"
        elif (( presents * 2 < ids )); then
            reason="display present timestamps for ${presents} of ${ids} frames"
        elif (( deadline_marks == 0 )); then
            reason="no frame timeline choice"
        fi
    elif (( presents == 0 )); then
        reason="no display present timestamps"
    elif (( presents * 2 < ids )); then
        reason="display present timestamps for ${presents} of ${ids} frames"
    fi

    if [[ -z "$reason" ]]; then
        mode_usable[$target_mode]=1
        mode_reason[$target_mode]=usable
    else
        mode_usable[$target_mode]=0
        mode_reason[$target_mode]="$reason"
    fi
}

for target_mode in swap-earliest swap-deadline front-buffer; do
    preflight_mode "$target_mode"
done

"${adb_cmd[@]}" shell am force-stop "$pkg"
"${adb_cmd[@]}" shell am start -n "$blank" >/dev/null 2>&1 || true

for target_mode in swap-earliest swap-deadline front-buffer; do
    echo "preflight: $target_mode ${mode_reason[$target_mode]}"
done
if [[ -n "$out" ]]; then
    mkdir -p "$out"
    {
        for target_mode in swap-earliest swap-deadline front-buffer; do
            printf '%s: %s\n' "$target_mode" "${mode_reason[$target_mode]}"
        done
    } >"$out/preflight.txt"
fi

targets=$(mktemp "$here/targets.XXXXXX")
{
    printf 'librepaint|io.github.serika12345.librepaint|org.krita.android.MainActivity|%s|\n' \
        "$(cd "$(dirname "$product_apk")" && pwd -P)/$(basename "$product_apk")"
    for target_mode in swap-earliest swap-deadline front-buffer; do
        if (( ${mode_usable[$target_mode]:-0} == 1 )); then
            printf '%s|%s|%s|%s|mode=%s\n' \
                "$target_mode" "$pkg" "$activity" \
                "$(cd "$(dirname "$reference_apk")" && pwd -P)/$(basename "$reference_apk")" \
                "$target_mode"
        fi
    done
} >"$targets"

arguments=(--serial "$serial" --targets "$targets" --runs "$runs")
if [[ -n "$out" ]]; then
    arguments+=(--out "$out")
fi

set +e
"$repo_root/scripts/perf/android-predict/latency.sh" "${arguments[@]}"
status=$?
set -e
rm -f "$targets"
rm -rf "$preflight_dir"
exit "$status"
