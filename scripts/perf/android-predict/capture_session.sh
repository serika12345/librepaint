#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Record one hand-drawn Android stroke session and analyze it.
#
# start installs the debug-build APK ~/pen-latency/andlag2/apk-build.apk,
# opens the normal document view with LIBREPAINT_LATENCY_LOG set through the
# same intent extra as latency.sh, starts `getevent -lt` on the tablet into a
# file there, and saves dumpsys SurfaceFlinger. stop stops only the getevent
# process started by start, pulls the getevent recording, latency.csv and
# kritarc, reads the app state, and force-stops the app. analyze reports the
# drawn-point and andlag1 metrics of lag_over_stroke.py per stroke and per
# second next to the pen speed, pressure and tilt of the getevent recording.
#
# Usage:
#   capture_session.sh start [--out DIR] [--serial SERIAL] [--preset NAME]
#   capture_session.sh stop
#   capture_session.sh analyze DIR [--device NAME_OR_PATH] [--panel FILE]
#                                    [--register-from PLAN]

set -euo pipefail

usage() {
    cat >&2 <<'EOF'
usage: capture_session.sh start [--out DIR] [--serial SERIAL] [--preset NAME]
       capture_session.sh stop
       capture_session.sh analyze DIR [--device NAME_OR_PATH] [--panel FILE]
                                      [--register-from PLAN]
EOF
    exit 2
}

die() {
    echo "error: $*" >&2
    exit 1
}

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
repo_root=$(cd "$here/../../.." && pwd -P)
state_file="$HOME/pen-latency/capture-session.state"
package=io.github.serika12345.librepaint
blank_activity=io.github.serika12345.librepaint.blank/.BlankActivity
apk_default="$HOME/pen-latency/andlag2/apk-build.apk"
adb=${ADB:-adb}

require_adb() {
    command -v "$adb" >/dev/null || die "adb is not on PATH"
}

resolve_serial() {
    local given=$1
    if [[ -n "$given" ]]; then
        echo "$given"
        return 0
    fi
    local serial
    serial=$("$HOME/pen-latency/adb-reconnect.sh" 2>/dev/null || true)
    [[ -n "$serial" ]] || return 1
    echo "$serial"
}

require_device() {
    local serial=$1
    "$adb" -s "$serial" get-state >/dev/null 2>&1 \
        || die "no device with serial $serial"
}

check_unlocked() {
    local serial=$1
    local state
    state=$("$adb" -s "$serial" shell dumpsys user 2>/dev/null \
        | tr -d '\r' | awk '/State:/ && !seen {print $2; seen=1}')
    [[ "$state" == "RUNNING_UNLOCKED" ]] \
        || die "the tablet is not RUNNING_UNLOCKED: ${state:-unknown}"
}

start_session() {
    require_adb
    local out=
    local serial=
    local preset=
    local apk=$apk_default
    while (( $# > 0 )); do
        case "$1" in
            --out) [[ $# -ge 2 ]] || usage; out=$2; shift 2 ;;
            --serial) [[ $# -ge 2 ]] || usage; serial=$2; shift 2 ;;
            --preset) [[ $# -ge 2 && -n "$2" ]] || usage; preset=$2; shift 2 ;;
            --apk) [[ $# -ge 2 ]] || usage; apk=$2; shift 2 ;;
            *) usage ;;
        esac
    done
    [[ ! -e "$state_file" ]] \
        || die "an active capture session exists: $state_file"

    serial=$(resolve_serial "$serial") \
        || die "cannot connect to the tablet with adb-reconnect.sh"
    require_device "$serial"
    check_unlocked "$serial"
    adb_cmd=("$adb" -s "$serial")

    if [[ -z "$out" ]]; then
        out="$repo_root/build/perf/android-latency/andcap1-$(date -u +%Y%m%dT%H%M%SZ)"
    fi
    [[ ! -e "$out" ]] || die "the output directory already exists: $out"
    mkdir -p "$out/signing"
    out=$(cd "$out" && pwd -P)

    [[ -f "$apk" ]] || die "APK not found: $apk"
    apk=$(cd "$(dirname "$apk")" && pwd -P)/$(basename "$apk")
    apk_sha=$(sha256sum "$apk" | awk '{print $1}')
    echo "apk: $apk"
    echo "sha256: $apk_sha"
    echo "$apk_sha  $apk" > "$out/apk.sha256"

    local aapt2=${ANDROID_SDK_ROOT:+$ANDROID_SDK_ROOT/build-tools/35.0.0/aapt2}
    aapt2=${aapt2:-$(command -v aapt2 || true)}
    [[ -x "$aapt2" ]] || die "aapt2 is unavailable"
    "$aapt2" dump xmltree --file AndroidManifest.xml "$apk" \
        > "$out/manifest.txt"
    grep -q 'android:debuggable' "$out/manifest.txt" \
        || die "the APK is not debuggable: $apk"

    local keytool=${JAVA_HOME:+$JAVA_HOME/bin/keytool}
    keytool=${keytool:-$(command -v keytool || true)}
    local apksigner=${ANDROID_SDK_ROOT:+$ANDROID_SDK_ROOT/build-tools/35.0.0/apksigner}
    apksigner=${apksigner:-$(command -v apksigner || true)}
    [[ -x "$keytool" ]] || die "keytool is unavailable"
    [[ -x "$apksigner" ]] || die "apksigner is unavailable"

    local keystore="$out/signing/librepaint-test.p12"
    "$keytool" -genkeypair -noprompt \
        -keystore "$keystore" -storetype PKCS12 \
        -storepass android -keypass android \
        -alias librepaint-test -keyalg RSA -keysize 2048 -validity 10000 \
        -dname "CN=LibrePaint Android Test, O=LibrePaint, C=JP" >/dev/null
    local signed="$out/librepaint-test.apk"
    install -m 0644 "$apk" "$signed"
    "$apksigner" sign --ks "$keystore" --ks-key-alias librepaint-test \
        --ks-pass pass:android --key-pass pass:android "$signed" >/dev/null
    "$apksigner" verify "$signed" >/dev/null

    local api_level size refresh
    api_level=$("${adb_cmd[@]}" shell getprop ro.build.version.sdk | tr -d '\r')
    size=$("${adb_cmd[@]}" shell wm size | tr -d '\r' \
        | awk -F': ' '/Physical size/ && !seen {print $2; seen=1}')
    if [[ ! "$size" =~ ^[0-9]+x[0-9]+$ ]]; then
        size=$("${adb_cmd[@]}" shell wm size | tr -d '\r' \
            | awk -F': ' '!seen {print $2; seen=1}')
    fi
    [[ "$size" =~ ^[0-9]+x[0-9]+$ ]] \
        || die "cannot read the display size from wm size: $size"
    refresh=$("${adb_cmd[@]}" shell dumpsys display 2>/dev/null \
        | grep -o 'renderFrameRate [0-9.]*' | head -n 1 | awk '{print $2}' \
        || true)
    echo "device: api=$api_level size=$size render=${refresh:-unknown}"

    local device_files="/sdcard/Android/data/$package/files"
    "${adb_cmd[@]}" uninstall "$package" >/dev/null 2>&1 || true
    "${adb_cmd[@]}" install -r "$signed" > "$out/install.txt"
    "${adb_cmd[@]}" shell am start -W -n \
        "$package/org.krita.android.MainActivity" >/dev/null
    sleep 4
    "${adb_cmd[@]}" shell am force-stop "$package"
    "${adb_cmd[@]}" shell mkdir -p "$device_files" 2>/dev/null || true

    local kritarc_path
    kritarc_path=$("${adb_cmd[@]}" shell \
        "run-as $package sh -c 'find . -name librepaintrc -type f'" 2>/dev/null \
        | tr -d '\r' | head -n 1 || true)
    kritarc_path=${kritarc_path#./}
    [[ -n "$kritarc_path" ]] || die "cannot find kritarc for $package"
    echo "kritarc: $kritarc_path"

    local pen_device_id
    pen_device_id=$("${adb_cmd[@]}" shell dumpsys input 2>/dev/null \
        | tr -d '\r' \
        | awk '/^  Device [0-9]+: sec_e-pen$/ && !seen {gsub(":", "", $2); print $2; seen=1}')
    [[ -n "$pen_device_id" ]] || die "sec_e-pen is not in dumpsys input"
    echo "pen device: sec_e-pen id=$pen_device_id"

    if [[ -n "$preset" ]]; then
        "${adb_cmd[@]}" shell \
            "run-as $package cat /data/user/0/$package/$kritarc_path" \
            > "$out/kritarc-before.txt"
        python3 "$here/kritarc_preset.py" "$out/kritarc-before.txt" \
            "$out/kritarc-set.tmp" --preset "$preset" --id "$pen_device_id" \
            >/dev/null
        "${adb_cmd[@]}" shell \
            "run-as $package sh -c 'cat > $kritarc_path'" \
            < "$out/kritarc-set.tmp"
        rm -f "$out/kritarc-set.tmp"
    fi

    local canvas="$out/canvas.png"
    python3 "$repo_root/scripts/perf/pen-latency/canvas.py" "$canvas"
    "${adb_cmd[@]}" push "$canvas" "$device_files/canvas.png" >/dev/null

    "${adb_cmd[@]}" shell am force-stop "$package"
    "${adb_cmd[@]}" shell rm -f "$device_files/latency.csv"
    "${adb_cmd[@]}" logcat -c
    local latency="$device_files/latency.csv"
    "${adb_cmd[@]}" shell am start -W -n \
        "$package/org.krita.android.MainActivity" \
        --es LIBREPAINT_LATENCY_LOG "$latency" >/dev/null
    local loaded=0
    for _attempt in $(seq 1 120); do
        if "${adb_cmd[@]}" logcat -d -s krita.MainActivity:* 2>/dev/null \
            | grep "setLoaded true" >/dev/null; then
            loaded=1
            break
        fi
        sleep 1
    done
    (( loaded == 1 )) || die "the app did not finish loading"
    "${adb_cmd[@]}" shell am start -W -n \
        "$package/org.krita.android.MainActivity" \
        -a android.intent.action.VIEW -t image/png \
        -d "file://$device_files/canvas.png" >/dev/null
    sleep 8
    focus_is_app() {
        "${adb_cmd[@]}" shell dumpsys window 2>/dev/null \
            | grep "mCurrentFocus=.*$package" >/dev/null
    }
    if ! focus_is_app; then
        "${adb_cmd[@]}" shell cmd statusbar collapse >/dev/null 2>&1 || true
        "${adb_cmd[@]}" shell am start -W -n \
            "$package/org.krita.android.MainActivity" >/dev/null
        sleep 2
    fi
    focus_is_app || die "the document window does not have focus"

    local started_at temp_start
    started_at=$(date -u +%Y-%m-%dT%H:%M:%SZ)
    temp_start=$("${adb_cmd[@]}" shell dumpsys battery 2>/dev/null \
        | tr -d '\r' | awk '/temperature:/ && !seen {print $2; seen=1}')
    printf '%s\n' "${temp_start:-unknown}" > "$out/temperature-start.txt"

    "${adb_cmd[@]}" shell dumpsys SurfaceFlinger \
        > "$out/surfaceflinger-during.txt" 2>/dev/null || true
    "${adb_cmd[@]}" shell dumpsys display \
        > "$out/display-during.txt" 2>/dev/null || true
    "${adb_cmd[@]}" shell dumpsys SurfaceFlinger --list \
        > "$out/layers-during.txt" 2>/dev/null || true

    local remote_file="/data/local/tmp/andcap1-getevent-$(date -u +%Y%m%dT%H%M%SZ)-$$.txt"
    local getevent_pid
    getevent_pid=$("${adb_cmd[@]}" shell \
        "nohup getevent -lt > $remote_file 2>&1 < /dev/null & echo \$!" \
        | tr -d '\r' | tail -n 1)
    [[ "$getevent_pid" =~ ^[0-9]+$ ]] \
        || die "cannot read the getevent pid: ${getevent_pid:-empty}"
    echo "getevent: pid=$getevent_pid file=$remote_file"

    cat > "$out/start-state.txt" <<EOF
OUT=$(printf '%q' "$out")
SERIAL=$(printf '%q' "$serial")
PACKAGE=$(printf '%q' "$package")
GETEVENT_PID=$(printf '%q' "$getevent_pid")
GETEVENT_FILE=$(printf '%q' "$remote_file")
DEVICE_FILES=$(printf '%q' "$device_files")
CRITARC_PATH=$(printf '%q' "$kritarc_path")
PRESET=$(printf '%q' "$preset")
PEN_DEVICE_ID=$(printf '%q' "$pen_device_id")
DISPLAY=$(printf '%q' "$size")
APK_SHA256=$(printf '%q' "$apk_sha")
EOF
    cp "$out/start-state.txt" "$state_file"

    cat > "$out/meta.txt" <<EOF
run=1
serial=$serial
display=$size
render_frame_rate=${refresh:-unknown}
api=$api_level
started_at=$started_at
battery_temperature_start=${temp_start:-unknown}
apk_sha256=$apk_sha
pen_device_id=$pen_device_id
preset=${preset:-}
EOF

    if "${adb_cmd[@]}" shell "ps -p $getevent_pid -o pid" 2>/dev/null \
        | tr -d '\r' | grep -w "$getevent_pid" >/dev/null; then
        echo "recording: $out"
        echo "draw now; run capture_session.sh stop when finished"
    else
        rm -f "$state_file"
        die "getevent did not stay running: pid=$getevent_pid"
    fi
}

stop_session() {
    require_adb
    (( $# == 0 )) || usage
    [[ -e "$state_file" ]] || die "no active capture session"
    # shellcheck disable=SC1090
    source "$state_file"
    [[ -d "$OUT" ]] || die "the session directory is gone: $OUT"
    require_device "$SERIAL"
    local adb_cmd=("$adb" -s "$SERIAL")

    "${adb_cmd[@]}" shell "kill -INT $GETEVENT_PID" >/dev/null 2>&1 || true
    for _attempt in $(seq 1 30); do
        if ! "${adb_cmd[@]}" shell "ps -p $GETEVENT_PID -o pid" 2>/dev/null \
            | tr -d '\r' | grep -w "$GETEVENT_PID" >/dev/null; then
            break
        fi
        sleep 0.1
    done
    sleep 0.2

    if "${adb_cmd[@]}" pull "$GETEVENT_FILE" "$OUT/getevent.txt" >/dev/null 2>&1; then
        "${adb_cmd[@]}" shell rm -f "$GETEVENT_FILE" >/dev/null 2>&1 || true
    else
        : > "$OUT/getevent.txt"
        echo "warning: cannot pull $GETEVENT_FILE" >&2
    fi
    if ! "${adb_cmd[@]}" pull "$DEVICE_FILES/latency.csv" "$OUT/latency.csv" >/dev/null 2>&1; then
        : > "$OUT/latency.csv"
        echo "warning: cannot pull $DEVICE_FILES/latency.csv" >&2
    fi
    "${adb_cmd[@]}" logcat -d > "$OUT/logcat.txt" 2>/dev/null || true
    local kritarc_device="/data/user/0/$PACKAGE/$CRITARC_PATH"
    "${adb_cmd[@]}" shell "run-as $PACKAGE cat $kritarc_device" \
        > "$OUT/kritarc.txt" 2>/dev/null || : > "$OUT/kritarc.txt"

    date -u +%Y-%m-%dT%H:%M:%SZ > "$OUT/collected-at.txt"
    local temp_stop
    temp_stop=$("${adb_cmd[@]}" shell dumpsys battery 2>/dev/null \
        | tr -d '\r' | awk '/temperature:/ && !seen {print $2; seen=1}' || true)
    printf '%s\n' "${temp_stop:-unknown}" > "$OUT/temperature.txt"

    local app_state_args=("--app-state" "$OUT")
    if [[ -n "${PEN_DEVICE_ID:-}" ]]; then
        app_state_args+=(--pen-device-id "$PEN_DEVICE_ID")
    fi
    if [[ -n "${PRESET:-}" ]]; then
        app_state_args+=(--preset "$PRESET")
    fi
    python3 "$here/session_analyze.py" "${app_state_args[@]}" > "$OUT/app-state-output.txt"

    "${adb_cmd[@]}" shell am force-stop "$PACKAGE" >/dev/null 2>&1 || true
    "${adb_cmd[@]}" shell am start -n "$blank_activity" >/dev/null 2>&1 || true
    rm -f "$state_file"
    echo "collected: $OUT"
}

analyze_session() {
    local out=
    local extra=()
    while (( $# > 0 )); do
        case "$1" in
            --device|--panel|--register-from)
                [[ $# -ge 2 ]] || usage
                extra+=("$1" "$2")
                shift 2 ;;
            -*) usage ;;
            *)
                [[ -z "$out" ]] || usage
                out=$1
                shift ;;
        esac
    done
    [[ -n "$out" ]] || usage
    [[ -d "$out" ]] || die "session directory not found: $out"
    python3 "$here/session_analyze.py" "$out" \
        --json "$out/session-analysis.json" "${extra[@]}"
}

(( $# >= 1 )) || usage
command=$1
shift
case "$command" in
    start) start_session "$@" ;;
    stop) stop_session "$@" ;;
    analyze) analyze_session "$@" ;;
    -h|--help) usage ;;
    *) usage ;;
esac
