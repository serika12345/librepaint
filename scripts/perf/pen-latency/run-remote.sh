#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs a pen-latency measurement on a Windows host over ssh and collects the
# results. The host needs PresentMon.exe in ~/pen-latency and the task
# registered by setup-surface.ps1.
#
# Usage: run-remote.sh HOST TARGET RUNS APP OUT_DIR [INJECT_JSON]
#   TARGET       LibrePaint | Krita | PenProbe
#   APP          Windows path of the executable (ignored for PenProbe)
#   OUT_DIR      local directory that receives one subdirectory per run
#   INJECT_JSON  optional PenInject.Options overrides, e.g. '{"HoverSeconds":15}'
#
# Capture mode: set CAPTURE_TOOL to a built windows_capture.exe. The script
# writes plan.csv with trajectory.py (overrides in TRAJECTORY_JSON) and the
# run records the screen; analyze the runs with capture_analyze.py.
# RUN_NAME names the run directories (default: TARGET), so that two
# versions of one application can be told apart.
# PRESENTMON=off skips PresentMon for one measurement; the default is on.
# SURFACE_STATE is off unless the caller sets it; run.py passes the target's
# "surface_state" (the default for a target is light): whether run-surface.ps1
# records the device state around the run.
# SURFACE_STATE_WAIT is on (the default) or off: whether run-surface.ps1 holds
# each run until the device's % Processor Performance has recovered (two
# samples of at least 75 %, at most 120 s). run.py fills it from the target's
# "surface_state_wait" in hosts.json.
# THREAD_CPU is off (the default) or on: whether thread_cpu.ps1 samples the
# process and thread CPU counters during the run. run.py fills it from the
# target's "thread_cpu" in hosts.json.
# POWER is off (the default) or on: whether power.ps1 samples the battery once
# a second during the run. run.py fills it from the target's "power" in
# hosts.json; runs on AC power are left out of the power aggregation.
# TARGET_ENV is a JSON object of environment variables for the measured
# application; run.py fills it from the target's "env" in hosts.json.
# TARGET_KRITARC is a JSON object of root kritarc keys (for example the hidden
# useMaximumFrameLatencyOne switch); run-surface.ps1 changes them for the run
# and restores the file afterwards.
# PREDICTION=on|off adds the hidden useStrokePrediction root kritarc key to the
# run's other root keys; unset leaves the kritarc as it is otherwise.
# TARGET_DISPLAY_CHECK is a JSON object such as {"image": "C:\\...\\x.png"}.
# It opens that image and captures the whole screen at 100 % and 400 % zoom
# instead of injecting a trajectory.
# CHECK_JSON is a JSON object that switches run-surface.ps1 to the Q4
# automatic check (clipboard, tab titles, Japanese layout, resize/dialog
# flicker and synthetic-pen checks). It writes evidence files; scripts/perf/
# check.py judges them. The capture tool is still copied for the screen
# snapshots, but no trajectory plan is generated.
# HOLD_SECONDS keeps the application alive after its input window, and
# STALL_CHECK=on samples the process, copies the probe's last ten lines and
# sends one hover when the presentation stops during that hold (STALL_SECONDS,
# the seconds without a new present or probe line, defaults to 6).
# While the target runs, this script prints each new line of status.txt as
# "status: <line>" and leaves the last line in "remote status:"; check.py
# records the step lines in the event log.
set -euo pipefail

if [ "$#" -lt 5 ]; then
  sed -n '4,33p' "$0" >&2
  exit 2
fi
host=$1 target=$2 runs=$3 app=$4 out=$5 inject=${6:-'{}'}
here=$(cd "$(dirname "$0")" && pwd)
ui=$(cd "$here/../ui-check" && pwd)
remote=pen-latency/l0
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

capture=false
target_env=${TARGET_ENV:-'{}'}
target_kritarc=${TARGET_KRITARC:-'{}'}
prediction=${PREDICTION:-}
if [ -n "$prediction" ]; then
  case "$prediction" in
    on|off) ;;
    *) echo "PREDICTION must be on or off: $prediction" >&2; exit 2 ;;
  esac
  # Merge the key here so that a caller stating the prediction keeps any other
  # root keys it passed, and a caller that states nothing writes the same
  # kritarc as before this option existed (2026-12-13, winstall4).
  target_kritarc=$(python3 -I - "$target_kritarc" "$prediction" <<'PY'
import json
import sys

keys = json.loads(sys.argv[1] or "{}")
keys["useStrokePrediction"] = "true" if sys.argv[2] == "on" else "false"
print(json.dumps(keys))
PY
)
fi
target_display_check=${TARGET_DISPLAY_CHECK:-'{}'}
check_json=${CHECK_JSON:-'{}'}
surface_state=${SURFACE_STATE:-off}
surface_state_wait=${SURFACE_STATE_WAIT:-on}
thread_cpu=${THREAD_CPU:-off}
power=${POWER:-off}
extra=()
if [ -n "${CAPTURE_TOOL:-}" ]; then
  capture=true
  if [ "$check_json" = "{}" ]; then
    trajectory_json=${TRAJECTORY_JSON:-}
    python3 -I "$here/trajectory.py" --options "${trajectory_json:-"{}"}" --out "$work/plan.csv"
    extra=("$CAPTURE_TOOL" "$work/plan.csv")
  else
    extra=("$CAPTURE_TOOL")
  fi
fi

python3 -I "$here/run_request.py" "$target" "$runs" "$app" "$inject" "$capture" \
    "${RUN_NAME:-$target}" "${PRESENTMON:-on}" \
    "$(python3 -I "$here/presentmon_command.py")" "$target_env" "$target_kritarc" \
    "$target_display_check" "$surface_state" "$surface_state_wait" "$thread_cpu" "$power" \
    "$check_json" > "$work/request.json"
selection=${SELECTION:-off}
if [ "$selection" != off ]; then
  # Name how a run makes its selection. "pen" presses the rectangular
  # selection tool, drags a pen rectangle in the page corner and returns to
  # the brush, without the plugin. "window" and "change" accept the panel as
  # its own window or a changed image inside the application window, and
  # "plugin" loads and runs the plugin without a trigger, so it never calls
  # document.setSelection.
  python3 -I - "$work/request.json" "$selection" <<'PY'
import json, sys
path = sys.argv[1]
with open(path) as stream:
    request = json.load(stream)
request["selection"] = sys.argv[2]
with open(path, "w") as stream:
    json.dump(request, stream)
PY
fi
hold_seconds=${HOLD_SECONDS:-0}
stall_check=${STALL_CHECK:-off}
no_pen=${NO_PEN:-off}
if [ "$hold_seconds" != 0 ] || [ "$stall_check" != off ] || [ "$no_pen" != off ]; then
  # Keep the application alive after its input and, on a stop, sample the
  # process, copy the probe's last lines and send one hover. winstall1 needs
  # the stop's own state before the runner ends the run, and a run without the
  # pen that sends no pointer event at all.
  python3 -I - "$work/request.json" "$hold_seconds" "$stall_check" "${STALL_SECONDS:-6}" "$no_pen" <<'PY'
import json, sys
path = sys.argv[1]
with open(path) as stream:
    request = json.load(stream)
request["holdSeconds"] = float(sys.argv[2])
request["stallCheck"] = sys.argv[3] != "off"
request["stallSeconds"] = float(sys.argv[4])
request["noPen"] = sys.argv[5] != "off"
with open(path, "w") as stream:
    json.dump(request, stream)
PY
fi

ssh "$host" "New-Item -ItemType Directory -Force $remote | Out-Null; Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $remote/runs, $remote/status.txt, $remote/perfselection, $remote/kritapykrita_perfselection.desktop; Get-Process LibrePaint -ErrorAction SilentlyContinue | Where-Object { \$_.Path -like '*\pen-latency\*' } | Stop-Process -Force -ErrorAction SilentlyContinue; exit 0"
scp -q "$here/run-surface.ps1" "$here/setup-surface.ps1" "$here/surface_state.ps1" "$here/thread_cpu.ps1" "$here/power.ps1" "$here/PenInject.cs" "$here/ScreenInput.cs" "$here/PenProbe.cs" "$here/Q4Check.cs" "$work/request.json" ${extra[@]+"${extra[@]}"} "$host:$remote/"
scp -q -r "$ui/perfselection" "$ui/kritapykrita_perfselection.desktop" "$host:$remote/"
ssh "$host" "schtasks /run /tn LibrePaintPenLatency | Out-Null"

state=""
seen=0
for _ in $(seq 1 720); do
  sleep 5
  lines=$(ssh "$host" "if (Test-Path $remote/status.txt) { Get-Content $remote/status.txt }" | tr -d '\r')
  if [ -n "$lines" ]; then
    total=$(printf '%s\n' "$lines" | wc -l)
    # Print the lines this loop has not seen yet, prefixed so check.py can
    # pick out the step lines. The auditor follows the steps as events while
    # the target still runs.
    if [ "$total" -gt "$seen" ]; then
      printf '%s\n' "$lines" | tail -n "+$((seen + 1))" | sed 's/^/status: /'
      seen=$total
    fi
    state=$(printf '%s\n' "$lines" | tail -n 1)
  fi
  case "$state" in
    done|failed:*) break ;;
  esac
done
echo "remote status: $state"

mkdir -p "$out"
scp -q -r "$host:$remote/runs/*" "$out/"
scp -q "$host:$remote/status.txt" "$out/status-$target.txt"
[ "$state" = done ] || exit 1
