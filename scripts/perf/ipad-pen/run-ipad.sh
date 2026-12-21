#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Measures the pen-to-display delay of an application on a USB-connected iPad
# with synthesized Apple Pencil strokes, from the Mac. Each run:
#   1. starts the measured application; LibrePaint by default, with a new
#      2048x1536 image and its latency probe,
#   2. starts one screen capture of the iPad (ipad_capture.mm),
#   3. flashes the probe application to map the iPad clock to the Mac clock,
#   4. plays the trajectory.py strokes into the application (testPlayPlan),
#   5. flashes again and stops the capture,
#   6. writes inject.csv and capture.csv for capture_analyze.py after the
#      probe and flash files of every run are collected.
# The probe project, the capture application, the clock calibration, the
# canvas snapshot and the stroke plan are prepared once per invocation, so
# several runs with different application environments share them.
# The flash runs as a UI test whose log carries the probe file name. The probe
# and flash files of all runs are copied once after the last capture, so the
# post-capture wait is paid once instead of once per run.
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
#   TRAJECTORY_JSON        trajectory.py options (default: the pen-light strokes)
#   SETTLE_SECONDS         wait after starting the application (default 15)
#   IPAD_APP_ENV           extra application environment pairs as a JSON object,
#                          added to the ones the latency probe needs
#                          (example: '{"LIBREPAINT_CANVAS_CHILD_WINDOW":"1"}')
#   IPAD_APP_ENV_ROUNDS    per-run extra pairs as a JSON array of objects. The
#                          run count is the array length, RUNS must match it, and
#                          each round replaces the pairs of IPAD_APP_ENV.
# The first run asks for the camera permission of IPadCapture.app, and the
# iPad needs UI Automation enabled in its developer settings. When the capture
# gets no frames, reconnecting the iPad's cable switches it to screen capture.
# The screen capture device disappears for a few seconds after the setup
# capture stops, so each run starts its own capture again until the capture
# application sees the device, for at most 30 s.
set -euo pipefail

[ "$#" -eq 3 ] || { sed -n '24,39p' "$0" >&2; exit 2; }
name=$1 runs=$2 out=$3
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
team=${IPAD_DEVELOPMENT_TEAM:?set IPAD_DEVELOPMENT_TEAM to the team that signs the probe}
bundle=${IPAD_APP_BUNDLE:-${LIBREPAINT_BUNDLE:-local.librepaint.ipad.xcodedev}}
app_args=${IPAD_APP_ARGS:---nosplash --new-image RGBA,U8,2048,1536}
trajectory=${TRAJECTORY_JSON:-'{"strokes":6,"speed":0.5,"dwell":0.3,"rate":240.0,"margin":0.1}'}
settle=${SETTLE_SECONDS:-15}
# LibrePaint's environment: the latency probe settings, plus the pairs from
# IPAD_APP_ENV (or from each entry of IPAD_APP_ENV_ROUNDS) so a run can select
# a canvas path.
app_env_json=$(python3 -c 'import json, sys
base = {"LIBREPAINT_SKIP_AUTOSAVE_RECOVERY": "1"}
extra = json.loads(sys.argv[1]) if sys.argv[1].strip() else {}
rounds = json.loads(sys.argv[2]) if sys.argv[2].strip() else None
if not isinstance(extra, dict):
    sys.exit("IPAD_APP_ENV must be a JSON object")
if rounds is not None and not isinstance(rounds, list):
    sys.exit("IPAD_APP_ENV_ROUNDS must be a JSON array")
for entry in (rounds if rounds is not None else [extra]):
    if not isinstance(entry, dict):
        sys.exit("IPAD_APP_ENV_ROUNDS entries must be JSON objects")
    env = dict(base)
    env.update({str(key): str(value) for key, value in extra.items()})
    env.update({str(key): str(value) for key, value in entry.items()})
    print(json.dumps(env, separators=(",", ":")))' "${IPAD_APP_ENV:-}" "${IPAD_APP_ENV_ROUNDS:-}")
run_envs=()
while IFS= read -r line; do run_envs+=("$line"); done <<< "$app_env_json"
if [ -n "${IPAD_APP_ENV_ROUNDS:-}" ]; then
  [ "$runs" -eq "${#run_envs[@]}" ] ||
    { echo "IPAD_APP_ENV_ROUNDS has ${#run_envs[@]} entries but RUNS is $runs" >&2; exit 2; }
else
  # Without per-run pairs every run uses the same environment.
  while [ "${#run_envs[@]}" -lt "$runs" ]; do run_envs+=("${run_envs[0]}"); done
fi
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
app_pid=""
# The capture application is started through open, which runs it with a
# working directory of /, so every path it receives must be absolute.
out=$(cd "$out" && pwd)
stamp=$(date +%Y%m%d-%H%M%S)
stage_log="$out/$name-$stamp-stages.log"
flash_index="$out/$name-$stamp-flash.txt"
# A capture that is left running holds the iPad camera and makes the next
# capture receive no frames, so an exit stops the capture through its stop file.
capture_dir=""
cleanup() { [ -z "$capture_dir" ] || printf '' > "$capture_dir/stop"; }
trap cleanup EXIT

host_ns() { python3 -c 'import time; print(time.clock_gettime_ns(time.CLOCK_UPTIME_RAW))'; }
# Records the start or end of a stage as "uptime_ns wall_clock label", so the
# per-stage durations and the reasons for a slow stage can be read afterwards.
stage() {
  printf '%s %s %s\n' "$(host_ns)" "$(date '+%Y-%m-%d %H:%M:%S')" "$*" | tee -a "$stage_log" >&2
}
xctest() {
  (cd "$probe" && xcodebuild test-without-building -scheme PencilProbe -destination "id=$udid" \
     -derivedDataPath "$derived" -only-testing:"PencilProbeUITests/PencilProbeTests/$1") > "$2" 2>&1
}
# Flashes the probe application for the samples that go to $1 and records the
# probe file name in the flash index. A devicectl launch waits minutes while
# the screen capture is active, so the UI test starts the probe and logs the
# file name; the file itself is copied after the last capture. $2 is the test
# log and $3 the stage prefix.
flash() {
  stage "$3"
  xctest testFlash "$2"
  local id
  # xcodebuild writes the test log with CRLF, and a trailing CR in the name
  # makes the copy ask for a file that does not exist.
  id=$(sed -n 's/.*PencilProbe FLASHID //p' "$2" | tail -1 | tr -d '\r')
  [ -n "$id" ] ||
    { tail -20 "$2" >&2; echo "ANOMALY flash test logged no identifier" >&2; exit 1; }
  printf '%s %s\n' "$id" "$1" >> "$flash_index"
  stage "$3 done"
}
launch_app() { # environment_json
  # The process identifier is recorded so the collection can terminate the
  # measured application before it copies the files.
  local launch_json="$work/launch-$stamp.json"
  # The arguments are split on spaces, as the shell does for a command line.
  dctl device process launch --device "$device" --terminate-existing \
    --environment-variables "$1" --json-output "$launch_json" \
    "$bundle" $app_args > /dev/null
  app_pid=$(python3 -c 'import json, sys
print(json.load(open(sys.argv[1]))["result"]["process"]["processIdentifier"])' "$launch_json" 2>/dev/null || true)
  sleep "$settle"
}
# The setup capture releases the screen capture device, and a capture started
# while the device is gone exits with "no iPad screen device". A failed start
# has no frames and leaves the device alone, so the capture is started again
# every second until the device appears, for at most 30 s. The wait is
# recorded, and a missing device after 30 s fails the run.
start_capture() { # dir bands seconds
  local dir=$1 bands=$2 seconds=$3 start_ns waited
  start_ns=$(host_ns)
  while :; do
    rm -rf "$dir"
    pkill -f "$capture_app/Contents/MacOS/ipad_capture" 2>/dev/null || true
    open "$capture_app" --args "$dir" "$seconds" "$bands"
    while :; do
      if [ -f "$dir/ready" ]; then
        waited=$(( ($(host_ns) - start_ns) / 1000000000 ))
        stage "capture wait ${waited}s: visible"
        return 0
      fi
      waited=$(( ($(host_ns) - start_ns) / 1000000000 ))
      [ "$waited" -lt 30 ] || break
      grep -q "no iPad screen device\|camera access denied" "$dir/capture.log" 2>/dev/null && break
      sleep 0.3
    done
    if [ "$waited" -lt 30 ] &&
      grep -q "no iPad screen device" "$dir/capture.log" 2>/dev/null; then
      sleep 1
      continue
    fi
    break
  done
  stage "capture wait ${waited}s: no device"
  if grep -q "no iPad screen device" "$dir/capture.log" 2>/dev/null; then
    echo "ANOMALY no iPad screen device after ${waited}s; the round fails" >&2
  else
    echo "ANOMALY capture got no frames; reconnect the iPad" >&2
  fi
  return 1
}

# Probe project, capture application and the native-to-window calibration.
stage setup probe-copy
rm -rf "$probe"
mkdir -p "$probe"
cp -R "$here/probe/App" "$here/probe/UITests" "$probe/"
# The reference canvas is compiled into the probe application, so the device
# keeps the three applications the free development profile allows.
cp "$here/reference/PenReference.swift" "$probe/App/PenReference.swift"
python3 -I "$here/probe/genproj.py" "$probe" "$team"
stage setup probe-build
(cd "$probe" && xcodebuild build-for-testing -scheme PencilProbe -destination "id=$udid" \
   -derivedDataPath "$derived" -allowProvisioningUpdates -quiet) > "$work/probe-build.log" 2>&1 ||
  { cat "$work/probe-build.log" >&2; exit 1; }
stage setup capture-build
"$here/build-capture-app.sh" "$work" > /dev/null
# testCalibrate now and then logs every CAL point as "-> ready" and ends
# without a "-> done" line, which gives no calibration. Wait and run the test
# again; stop after three retries.
stage setup calibrate
cal_reason=""
calibrated() {
  if ! xctest testCalibrate "$work/calibrate.log"; then
    cal_reason="testCalibrate failed"
    return 1
  fi
  if ! "${measure[@]}" calibration "$work/calibrate.log" > "$work/calibration.json" 2> "$work/calibration.err"; then
    cal_reason=$(tail -1 "$work/calibration.err")
    return 1
  fi
  return 0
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

# The canvas stays in the same place from one launch to the next, so one
# snapshot gives the stroke plan and the capture bands of every run.
stage setup snapshot-launch
launch_app "${run_envs[0]}"
rm -rf "$work/snapshot"
stage setup snapshot-capture
capture_dir="$work/snapshot"
pkill -f "$capture_app/Contents/MacOS/ipad_capture" 2>/dev/null || true
open -W "$capture_app" --args "$work/snapshot" 2
capture_dir=""
"${measure[@]}" canvas "$work/snapshot/first-frame.pgm" > "$work/canvas.json"
width=$(head -c 64 "$work/snapshot/first-frame.pgm" | awk 'NR == 2 { print $1 }')
stage setup plan
"${measure[@]}" plan --calibration "$work/calibration.json" --canvas "$work/canvas.json" \
  --capture-width "$width" --bundle "$bundle" --options "$trajectory" \
  --plan-out "$work/plan.json" --bands-out "$work/bands.txt"
# A devicectl copy to the device takes minutes, so it runs while the first run
# starts and the play waits for it below.
stage setup plan-copy
plan_copy_log="$work/plan-copy.log"
dctl device copy to --device "$device" --domain-type appDataContainer \
  --domain-identifier "$runner_bundle" --source "$work/plan.json" --destination tmp/plan.json > "$plan_copy_log" 2>&1 &
plan_copy_pid=$!
plan_copied=0
stage setup done

# The probe application is also a measured application in its reference
# modes; flashing launches the probe, which terminates a measured probe. Those
# runs flash before the launch and copy the probe file before the second flash.
same_bundle=0
if [ "$bundle" = "$probe_bundle" ]; then same_bundle=1; fi

# The setup launch leaves the probe running. Xcode cannot connect to the
# destination while that application is the one the active capture shows, so
# stop it before the first flash; each run launches it again after the flash.
if [ "$same_bundle" = 1 ] && [ -n "$app_pid" ]; then
  stage "setup probe-terminate $app_pid"
  dctl device process terminate --device "$device" --pid "$app_pid" > /dev/null ||
    stage "setup probe-terminate $app_pid failed"
  app_pid=""
fi

for n in $(seq 1 "$runs"); do
  run="$out/$name-$stamp-$n"
  mkdir -p "$run"
  run_env=$(python3 -c 'import json, sys
env = json.loads(sys.argv[1])
env["LIBREPAINT_LATENCY_LOG"] = "Library/Application Support/latency-%s.csv" % sys.argv[2]
print(json.dumps(env, separators=(",", ":")))' "${run_envs[$((n - 1))]}" "$n")
  printf '%s\n' "$run_env" > "$run/app-env.json"
  stage "run $n launch"
  if [ "$same_bundle" = 0 ]; then launch_app "$run_env"; fi
  stage "run $n capture-start"
  capture_dir="$run/capture"
  start_capture "$run/capture" "$work/bands.txt" 600 || exit 1
  before_from=$(host_ns); flash "$run/flash-before.csv" "$run/flash-before.log" "run $n flash-before"; before_to=$(host_ns)
  if [ "$same_bundle" = 1 ]; then stage "run $n probe-launch"; launch_app "$run_env"; fi
  if [ "$plan_copied" = 0 ]; then
    stage "run $n plan-copy-wait"
    wait "$plan_copy_pid" || { tail -20 "$plan_copy_log" >&2; echo "ANOMALY plan copy failed" >&2; exit 1; }
    plan_copied=1
  fi
  stage "run $n play"
  xctest testPlayPlan "$run/play.log"
  if [ "$same_bundle" = 1 ]; then
    # Let the probe's 500 ms flush take the last samples, then copy before the
    # second flash terminates the application.
    sleep 1
    dctl device copy from --device "$device" --domain-type appDataContainer --domain-identifier "$bundle" \
      --source "Library/Application Support/latency-$n.csv" --destination "$run/probe.csv" > /dev/null
  fi
  # A test runner that has just finished can keep the destination busy for the
  # next test; stop it and let the connection settle before the second flash.
  runner_pid=$(dctl device info processes --device "$device" 2>/dev/null |
    awk '/xctrunner/ { print $1; exit }')
  if [ -n "$runner_pid" ]; then
    dctl device process terminate --device "$device" --pid "$runner_pid" > /dev/null ||
      stage "run $n runner-terminate $runner_pid failed"
  fi
  sleep 5
  after_from=$(host_ns); flash "$run/flash-after.csv" "$run/flash-after.log" "run $n flash-after"; after_to=$(host_ns)
  stage "run $n capture-stop"
  printf '%s %s %s %s\n' "$before_from" "$before_to" "$after_from" "$after_to" > "$run/clock-window.txt"
  touch "$run/capture/stop"
  while [ ! -f "$run/capture/done" ]; do sleep 0.5; done
  capture_dir=""
  stage "run $n done"
  echo "run $n: $run"
done

# The measured application is terminated before the copies. The second flash
# terminates the reference application in the probe bundle, so only the
# default application is still running here.
if [ "$same_bundle" = 0 ] && [ -n "$app_pid" ]; then
  stage "collect terminate $app_pid"
  dctl device process terminate --device "$device" --pid "$app_pid" > /dev/null ||
    stage "collect terminate $app_pid failed"
fi

# A process that is still connected to the device keeps every file copy failing,
# so the list of such processes is written to the stage log right before the
# copies, and a capture or a test runner that names this device is stopped.
device_processes() {
  pgrep -fl '[d]evicectl|[x]codebuild|[i]pad_capture|[t]estmanagerd|[s]ysdiagnose|[l]og collect' || true
}
stop_device_processes() {
  local stopped=0 waited=0
  if pgrep -f '[i]pad_capture' > /dev/null; then
    pkill -f '[i]pad_capture' || true
    stage "collect stop leftover capture"
    stopped=1
  fi
  while pgrep -f "[x]codebuild.*$udid" > /dev/null; do
    if [ "$waited" -ge 30 ]; then
      pkill -f "[x]codebuild.*$udid" || true
      stage "collect stop leftover xcodebuild"
      stopped=1
      break
    fi
    waited=$((waited + 2))
    sleep 2
  done
  [ "$stopped" = 0 ] || sleep 2
}

# The first devicectl file operation after a capture can fail with
# CoreDeviceError 7000 while the connection recovers. Retry the same copy after
# 30 s, at most 12 times and 6 minutes in total, and record each retry and the
# time waited in the stage log.
collect_copy() { # bundle source destination
  local bundle=$1 source=$2 destination=$3 retry=0 waited=0
  while ! dctl device copy from --device "$device" --domain-type appDataContainer \
      --domain-identifier "$bundle" --source "$source" --destination "$destination" > /dev/null; do
    if [ "$retry" -ge 12 ]; then
      echo "ANOMALY collect $source failed after 12 retries (waited ${waited}s)" >&2
      return 1
    fi
    retry=$((retry + 1))
    waited=$((waited + 30))
    stage "collect retry $retry/12 after 30s (waited ${waited}s): $source"
    sleep 30
  done
}

# Every probe file is copied once the last capture has stopped. The first
# devicectl file operation after a capture waits minutes, and repeating it per
# run cost about four minutes per run; the later copies of this loop are fast.
stage collect
device_processes | while IFS= read -r line; do stage "collect process $line"; done
stop_device_processes
while read -r id dest; do
  stage "collect flash $id"
  collect_copy "$probe_bundle" "Documents/flash-$id.csv" "$dest" || exit 1
done < "$flash_index"
for n in $(seq 1 "$runs"); do
  run="$out/$name-$stamp-$n"
  [ -f "$run/probe.csv" ] && continue
  stage "collect probe $n"
  collect_copy "$bundle" "Library/Application Support/latency-$n.csv" "$run/probe.csv" || exit 1
done
stage inject
for n in $(seq 1 "$runs"); do
  run="$out/$name-$stamp-$n"
  stage "analyze $n"
  read -r before_from before_to after_from after_to < "$run/clock-window.txt"
  status=0
  "${measure[@]}" offset "$run/capture/frames.csv" "$run/flash-before.csv" --from-ns "$before_from" --to-ns "$before_to" > "$run/clock-before.json" &&
    "${measure[@]}" offset "$run/capture/frames.csv" "$run/flash-after.csv" --from-ns "$after_from" --to-ns "$after_to" > "$run/clock-after.json" &&
    "${measure[@]}" inject --probe "$run/probe.csv" --plan "$work/plan.json" \
      --calibration "$run/clock-before.json" --calibration "$run/clock-after.json" --out "$run/inject.csv" &&
    cp "$run/capture/capture.csv" "$run/capture.csv" || status=$?
  echo "run $n: $run (status $status)"
done
stage done
