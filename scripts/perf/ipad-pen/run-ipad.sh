#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Measures the pen-to-display delay of an iPad application over a USB-connected
# iPad with synthesized Apple Pencil strokes, from the Mac. Each run:
#   1. starts the measured application with its latency probe,
#   2. starts one screen capture of the iPad (ipad_capture.mm),
#   3. flashes the probe application to map the iPad clock to the Mac clock,
#   4. plays the trajectory.py strokes into the application (testPlayPlan),
#   5. flashes again, stops the capture and collects the probe file,
#   6. writes inject.csv and capture.csv for capture_analyze.py.
# The capture corrects its clock in steps of about 0.8 ms as the two clocks
# drift apart, so each sample's offset is interpolated between the flash
# before and the flash after the strokes.
#
# Usage: run-ipad.sh NAME RUNS OUT_DIR
# Environment:
#   IPAD_DEVELOPMENT_TEAM  team that signs the probe (required)
#   IPAD_DEVICE            CoreDevice identifier (default: the first available)
#   IPAD_APP_BUNDLE        measured application (default: LIBREPAINT_BUNDLE or
#                          local.librepaint.ipad.xcodedev)
#   IPAD_APP_ARGS          launch arguments of the measured application (default:
#                          --nosplash --new-image RGBA,U8,2048,1536)
#   IPAD_APP_SEQUENCE      tab-separated file "name<TAB>bundle<TAB>arguments<TAB>settle":
#                          measure these applications in this order, one run each
#                          per round, instead of one application. A blank settle
#                          uses SETTLE_SECONDS. Each application gets its own
#                          stroke plan and capture bands.
#   TRAJECTORY_JSON        trajectory.py options (default: the pen-light strokes)
#   SETTLE_SECONDS         wait after starting the application (default 15)
#   IPAD_APP_ENV           extra application environment pairs as a JSON object,
#                          added to the ones the latency probe needs
#                          (example: '{"LIBREPAINT_CANVAS_CHILD_WINDOW":"1"}')
# The first run asks for the camera permission of IPadCapture.app, and the
# iPad needs UI Automation enabled in its developer settings. When the capture
# gets no frames, reconnecting the iPad's cable switches it to screen capture.
set -euo pipefail

[ "$#" -eq 3 ] || { sed -n '17,36p' "$0" >&2; exit 2; }
name=$1 runs=$2 out=$3
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
team=${IPAD_DEVELOPMENT_TEAM:?set IPAD_DEVELOPMENT_TEAM to the team that signs the probe}
bundle=${IPAD_APP_BUNDLE:-${LIBREPAINT_BUNDLE:-local.librepaint.ipad.xcodedev}}
app_args=${IPAD_APP_ARGS:---nosplash --new-image RGBA,U8,2048,1536}
trajectory=${TRAJECTORY_JSON:-'{"strokes":6,"speed":0.5,"dwell":0.3,"rate":240.0,"margin":0.1}'}
settle=${SETTLE_SECONDS:-15}
# The applications of one sequence: name, bundle, launch arguments and wait.
apps=()
if [ -n "${IPAD_APP_SEQUENCE:-}" ]; then
  while IFS=$'\t' read -r a_name a_bundle a_args a_settle; do
    [ -n "$a_name" ] || continue
    case "$a_name" in \#*) continue ;; esac
    apps+=("$a_name"$'\t'"$a_bundle"$'\t'"$a_args"$'\t'"$a_settle")
  done < "$IPAD_APP_SEQUENCE"
  [ "${#apps[@]}" -gt 0 ] || { echo "IPAD_APP_SEQUENCE lists no application" >&2; exit 1; }
else
  apps+=("librepaint"$'\t'"$bundle"$'\t'"$app_args"$'\t'"")
fi
# The application environment: the latency probe settings, plus the pairs from
# IPAD_APP_ENV so a run can select a canvas path. Other applications ignore
# the LibrePaint names.
app_env_json=$(python3 -c 'import json, sys
base = {"LIBREPAINT_LATENCY_LOG": "Library/Application Support/latency.csv",
        "LIBREPAINT_SKIP_AUTOSAVE_RECOVERY": "1"}
extra = json.loads(sys.argv[1]) if sys.argv[1].strip() else {}
if not isinstance(extra, dict):
    sys.exit("IPAD_APP_ENV must be a JSON object")
base.update({str(key): str(value) for key, value in extra.items()})
print(json.dumps(base, separators=(",", ":")))' "${IPAD_APP_ENV:-}")
# The CoreDevice connection drops now and then; each devicectl call is tried
# three times.
dctl() {
  local attempt
  for attempt in 1 2 3; do
    if xcrun devicectl "$@"; then return 0; fi
    [ "$attempt" = 3 ] || sleep 3
  done
  return 1
}
device=${IPAD_DEVICE:-$(dctl list devices | awk '/available|connected/ && !/unavailable/ { for (i = 1; i <= NF; i++) if (length($i) == 36 && $i ~ /^[[:xdigit:]-]+$/) { print $i; exit } }')}
[ -n "$device" ] || { echo "no available iPad" >&2; exit 1; }
udid=$(dctl device info details --device "$device" 2>/dev/null | awk '/udid:/ { print $NF; exit }')
work="$root/build/perf/ipad-pen"
capture_app="$work/IPadCapture.app"
probe="$work/probe"
derived="$work/derived"
measure=(python3 -I "$here/ipad_measure.py")
probe_bundle=local.librepaint.pencilprobe
runner_bundle=local.librepaint.pencilprobe.uitests.xctrunner
mkdir -p "$work" "$out"

host_ns() { python3 -c 'import time; print(time.clock_gettime_ns(time.CLOCK_UPTIME_RAW))'; }
xctest() {
  (cd "$probe" && xcodebuild test-without-building -scheme PencilProbe -destination "id=$udid" \
     -derivedDataPath "$derived" -only-testing:"PencilProbeUITests/PencilProbeTests/$1") > "$2" 2>&1
}
# Flashes the probe application and copies its log of target times to $1.
flash() {
  dctl device process launch --device "$device" --terminate-existing "$probe_bundle" -- -flash > /dev/null
  sleep 11
  local file
  file=$(dctl device info files --device "$device" --domain-type appDataContainer \
           --domain-identifier "$probe_bundle" --subdirectory Documents | grep -oE 'flash-[0-9]+\.csv' | sort | tail -1)
  dctl device copy from --device "$device" --domain-type appDataContainer \
    --domain-identifier "$probe_bundle" --source "Documents/$file" --destination "$1" > /dev/null
}
launch_app() { # bundle arguments wait_seconds
  # The arguments are split on spaces, as the shell does for a command line.
  dctl device process launch --device "$device" --terminate-existing \
    --environment-variables "$app_env_json" "$1" $2 > /dev/null
  sleep "$3"
}

# Probe project, capture application and the native-to-window calibration.
rm -rf "$probe"
mkdir -p "$probe"
cp -R "$here/probe/App" "$here/probe/UITests" "$probe/"
# The reference canvas is compiled into the probe application, so the device
# keeps the three applications the free development profile allows.
cp "$here/reference/PenReference.swift" "$probe/App/PenReference.swift"
python3 -I "$here/probe/genproj.py" "$probe" "$team"
(cd "$probe" && xcodebuild build-for-testing -scheme PencilProbe -destination "id=$udid" \
   -derivedDataPath "$derived" -allowProvisioningUpdates -quiet) > "$work/probe-build.log" 2>&1 ||
  { cat "$work/probe-build.log" >&2; exit 1; }
"$here/build-capture-app.sh" "$work" > /dev/null
# testCalibrate now and then logs every CAL point as "-> ready" and ends
# without a "-> done" line, which gives no calibration. Wait and run the test
# again; stop after three retries.
cal_reason=""
calibrated() {
  if ! xctest testCalibrate "$work/calibrate.log"; then
    cal_reason="testCalibrate failed"
    return 1
  fi
  if grep -qE 'PencilProbe CAL point .* -> done ' "$work/calibrate.log"; then
    return 0
  fi
  cal_reason="CAL points without -> done"
  return 1
}
retries=0
while ! calibrated; do
  if [ "$retries" -ge 3 ]; then
    tail -20 "$work/calibrate.log" >&2
    echo "ANOMALY calibration did not finish after 3 retries ($cal_reason)" >&2
    exit 1
  fi
  retries=$((retries + 1))
  echo "run-ipad: calibration retry $retries after $cal_reason" >&2
  sleep 90
done
"${measure[@]}" calibration "$work/calibrate.log" > "$work/calibration.json"

# The window of every application stays in the same place from one launch to
# the next, so one snapshot per application gives its stroke plan and the
# capture bands of its runs. LibrePaint draws inside its canvas; the reference
# application fills the window with white.
for entry in "${apps[@]}"; do
  IFS=$'\t' read -r a_name a_bundle a_args a_settle <<< "$entry"
  [ -n "$a_settle" ] || a_settle=$settle
  dir="$work/apps/$a_name"
  rm -rf "$dir"
  mkdir -p "$dir"
  launch_app "$a_bundle" "$a_args" "$a_settle"
  open -W "$capture_app" --args "$dir/snapshot" 2
  "${measure[@]}" canvas "$dir/snapshot/first-frame.pgm" > "$dir/canvas.json"
  width=$(head -c 64 "$dir/snapshot/first-frame.pgm" | awk 'NR == 2 { print $1 }')
  "${measure[@]}" plan --calibration "$work/calibration.json" --canvas "$dir/canvas.json" \
    --capture-width "$width" --bundle "$a_bundle" --options "$trajectory" \
    --plan-out "$dir/plan.json" --bands-out "$dir/bands.txt"
done

stamp=$(date +%Y%m%d-%H%M%S)
for n in $(seq 1 "$runs"); do
  for entry in "${apps[@]}"; do
    IFS=$'\t' read -r a_name a_bundle a_args a_settle <<< "$entry"
    [ -n "$a_settle" ] || a_settle=$settle
    dir="$work/apps/$a_name"
    if [ "${#apps[@]}" -eq 1 ] && [ -z "${IPAD_APP_SEQUENCE:-}" ]; then
      run="$out/$name-$stamp-$n"
    else
      run="$out/$name-$stamp-$n-$a_name"
    fi
    mkdir -p "$run"
    dctl device copy to --device "$device" --domain-type appDataContainer \
      --domain-identifier "$runner_bundle" --source "$dir/plan.json" --destination tmp/plan.json > /dev/null
    # The probe application is also the measured application in the reference
    # modes. Flashing launches the probe, which terminates a measured probe,
    # so the first flash comes before the launch and the probe file is copied
    # before the second flash. LibrePaint keeps the original order.
    same_bundle=0
    if [ "$a_bundle" = "$probe_bundle" ]; then same_bundle=1; fi
    if [ "$same_bundle" = 0 ]; then
      launch_app "$a_bundle" "$a_args" "$a_settle"
    fi
    # The limit is only a backstop: the capture stops at the stop file. A test
    # session that starts slowly must not push the second flash out of it.
    open "$capture_app" --args "$run/capture" 1200 "$dir/bands.txt"
    for _ in $(seq 100); do [ -f "$run/capture/ready" ] && break; sleep 0.3; done
    [ -f "$run/capture/ready" ] || { echo "ANOMALY capture got no frames; reconnect the iPad" >&2; exit 1; }
    before_from=$(host_ns); flash "$run/flash-before.csv"; before_to=$(host_ns)
    if [ "$same_bundle" = 1 ]; then
      launch_app "$a_bundle" "$a_args" "$a_settle"
    fi
    xctest testPlayPlan "$run/play.log"
    if [ "$same_bundle" = 1 ]; then
      # Let the probe's 500 ms flush take the last samples, then copy before
      # the second flash terminates the application.
      sleep 1
      dctl device copy from --device "$device" --domain-type appDataContainer --domain-identifier "$a_bundle" \
        --source "Library/Application Support/latency.csv" --destination "$run/probe.csv" > /dev/null
    fi
    after_from=$(host_ns); flash "$run/flash-after.csv"; after_to=$(host_ns)
    touch "$run/capture/stop"
    while [ ! -f "$run/capture/done" ]; do sleep 0.5; done
    if [ "$same_bundle" = 0 ]; then
      dctl device copy from --device "$device" --domain-type appDataContainer --domain-identifier "$a_bundle" \
        --source "Library/Application Support/latency.csv" --destination "$run/probe.csv" > /dev/null
    fi
    status=0
    # set -e does not apply inside a || list, so the steps are chained with &&.
    "${measure[@]}" offset "$run/capture/frames.csv" "$run/flash-before.csv" --from-ns "$before_from" --to-ns "$before_to" > "$run/clock-before.json" &&
      "${measure[@]}" offset "$run/capture/frames.csv" "$run/flash-after.csv" --from-ns "$after_from" --to-ns "$after_to" > "$run/clock-after.json" &&
      "${measure[@]}" inject --probe "$run/probe.csv" --plan "$dir/plan.json" \
        --calibration "$run/clock-before.json" --calibration "$run/clock-after.json" --out "$run/inject.csv" &&
      cp "$run/capture/capture.csv" "$run/capture.csv" || status=$?
    echo "run $n $a_name: $run (status $status)"
  done
done
