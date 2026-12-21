#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the UI check on a Windows host over ssh and collects the states. The
# check itself runs in the logged-on interactive desktop session through the
# scheduled task that setup-surface.ps1 registers, the same route as
# run-remote.sh. Pen strokes come from PenInject.cs (CheckStroke) and images
# hold only the LibrePaint window's client area.
#
# Usage: run-ui-check-windows.sh HOST APP MODE OUT_DIR [STATES]
#   HOST     ssh name of the Windows device
#   APP      Windows path of the LibrePaint.exe to check
#   MODE     default (LIBREPAINT_CANVAS_CHILD_WINDOW unset), off (=0) or
#            child (=1)
#   OUT_DIR  local directory that receives states.jsonl, <state>.png,
#            pen.csv, app.log and meta.txt
#   STATES   optional comma-separated names of the states to run after the
#            start state, for a short sequence that starts a fresh
#            application. Empty runs the full sequence
#
# The caller holds the Surface lock (rules-mac.md "Surfaceの排他") for the whole
# run. The check reports progress through status.txt and ends with "done" or
# "failed: <reason>".
set -euo pipefail

if [ "$#" -lt 4 ]; then
  sed -n '4,20p' "$0" >&2
  exit 2
fi
host=$1 app=$2 mode=$3 out=$4 steps=${5:-}
case "$mode" in
  default) child= ;;
  off) child=0 ;;
  child) child=1 ;;
  *) echo "MODE is default, off or child" >&2; exit 2 ;;
esac
here=$(cd "$(dirname "$0")" && pwd)
pen=$(cd "$here/../pen-latency" && pwd)
remote=pen-latency/l0
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
python3 -I "$pen/canvas.py" "$work/canvas.png"

# The request and the canvas are read by ui-check-windows.ps1 in l0.
label=$mode
if [ -n "$steps" ]; then
  label="$mode-$(printf '%s' "$steps" | tr ',' '-')"
fi
python3 -I - "$work/request.json" "$app" "$label" "$child" "$steps" <<'PY'
import json, sys
path, app, name, child, steps = sys.argv[1:]
with open(path, "w") as handle:
    json.dump({"app": app, "name": name, "child": child, "states": steps}, handle)
PY

echo "status: cleaning $remote"
ssh "$host" "New-Item -ItemType Directory -Force $remote | Out-Null; Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $remote/waylandcheck, $remote/ui-check-request.json; Remove-Item -Force -ErrorAction SilentlyContinue $remote/status.txt; Get-Process LibrePaint -ErrorAction SilentlyContinue | Where-Object { \$_.Path -like '*\pen-latency\*' } | Stop-Process -Force -ErrorAction SilentlyContinue; exit 0"
scp -q "$pen/run-surface.ps1" "$here/ui-check-windows.ps1" "$here/WindowCapture.cs" "$pen/PenInject.cs" \
  "$pen/ScreenInput.cs" "$here/kritapykrita_waylandcheck.desktop" "$host:$remote/"
scp -q -r "$here/waylandcheck" "$host:$remote/"
scp -q "$work/canvas.png" "$host:$remote/ui-check-canvas.png"
scp -q "$work/request.json" "$host:$remote/ui-check-request.json"
ssh "$host" "schtasks /run /tn LibrePaintPenLatency | Out-Null"

state=""
seen=0
for _ in $(seq 1 200); do
  sleep 5
  lines=$(ssh "$host" "if (Test-Path $remote/status.txt) { Get-Content $remote/status.txt }" | tr -d '\r')
  if [ -n "$lines" ]; then
    total=$(printf '%s\n' "$lines" | wc -l | tr -d ' ')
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
rm -rf "${out:?}/states.jsonl" "$out"/*.png "$out/pen.csv" "$out/app.log" "$out/app.err" "$out/meta.txt"
scp -q -r "$host:$remote/runs/ui-check-$label/." "$out/"
ssh "$host" "Remove-Item -Force -ErrorAction SilentlyContinue $remote/ui-check-request.json; exit 0"
[ "$state" = done ] || exit 1
