#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs capture-based latency measurements on this Mac (macos_capture.mm).
# Every run starts the application with a fresh home directory under WORK
# (CFFIXED_USER_HOME, so the user's preferences stay untouched), a kritarc
# with the measurement settings, and a white canvas; measures; and stops
# the application. The pointer is moved by the tool during the run, and only
# the application's window is recorded (never the whole display).
#
# Usage: run-macos.sh NAME RUNS WORK OUT_DIR -- COMMAND [ARGS...]
#   COMMAND receives the canvas path as its last argument.
# Environment: MACOS_CAPTURE (built macos_capture, required), KRITARC (default settings in the empty group),
#   SETTLE_SECONDS (default 5), TRAJECTORY_JSON, LATENCY_PROBE (1 = the application
#   writes <run>/probe.csv through LIBREPAINT_LATENCY_LOG), CAPTURE_DENSE (dark pixels per
#   column that count as ink; the capture tool default is 6, which also counts the brush
#   outline ring, so a solid brush needs about 18). The application receives
#   REFERENCE_LOG=<run>/reference.log (used by the reference applications).
#   MACOS_CAPTURE_POST_MODE (hid, pid or pid-window; the capture tool default is
#   hid) selects how the capture tool delivers the input.
#   MACOS_CAPTURE_POST_FLAGS (comma-separated source, click, topwindow, tablet;
#   pid and pid-window only) passes --post-flags to the capture tool.
#   MACOS_CAPTURE_ACTIVATE=1 passes --activate, which brings the measured
#   application to the front and puts the previous one back afterwards.
#   LibrePaint reads KisConfig and KisImageConfig from the empty group (the
#   keys before the first [Group] line), not from [General].
set -euo pipefail

if [ "$#" -lt 6 ] || [ "$5" != "--" ]; then
  sed -n '4,26p' "$0" >&2
  exit 2
fi
name=$1 runs=$2 work=$3 out=$4
shift 5
here=$(cd "$(dirname "$0")" && pwd)
capture=${MACOS_CAPTURE:?set MACOS_CAPTURE to the built macos_capture}
post_mode=${MACOS_CAPTURE_POST_MODE:-}
post_flags=${MACOS_CAPTURE_POST_FLAGS:-}
activate_flag=
if [ "${MACOS_CAPTURE_ACTIVATE:-}" = 1 ]; then activate_flag=--activate; fi
# ScreenCaptureKit delivers no frame while the session is locked, and the
# capture then fails with "no frame captured", which reads like a missing
# screen recording permission.
session=$(ioreg -n Root -d1)
if [[ $session == *'"CGSSessionScreenIsLocked"=Yes'* ]]; then
  echo "the screen is locked; unlock it at the machine" >&2
  exit 1
fi
settle=${SETTLE_SECONDS:-5}
trajectory=${TRAJECTORY_JSON:-}
[ -n "$trajectory" ] || trajectory='{}'
kritarc=${KRITARC:-$'newCursorStyle=0\nnewOutlineStyle=2\nfpsLimit=100\n'}
mkdir -p "$work" "$out"
# The measured application gets the plain user environment: variables of a
# development shell (Python and Qt search paths) would make it load foreign
# libraries, such as another Qt through PyQt.
clean_env=(env -u PYTHONPATH -u PYTHONHOME -u PYTHONNOUSERSITE -u PYTHONHASHSEED -u QT_PLUGIN_PATH
           -u QML2_IMPORT_PATH -u QML_IMPORT_PATH -u QT_ADDITIONAL_PACKAGES_PREFIX_PATH
           -u DYLD_LIBRARY_PATH -u DYLD_FRAMEWORK_PATH -u DYLD_FALLBACK_LIBRARY_PATH)
python3 -I "$here/trajectory.py" --options "$trajectory" --out "$work/plan.csv"
python3 -I "$here/canvas.py" "$work/canvas.png"

stamp=$(date +%Y%m%d-%H%M%S)
for n in $(seq 1 "$runs"); do
  run="$out/$name-$stamp-$n"
  home="$work/home"
  rm -rf "$home"
  mkdir -p "$home/Library/Preferences" "$run"
  printf '%s' "$kritarc" > "$home/Library/Preferences/kritarc"
  if [ "${LATENCY_PROBE:-}" = 1 ]; then export LIBREPAINT_LATENCY_LOG="$run/probe.csv"; else unset LIBREPAINT_LATENCY_LOG; fi
  "${clean_env[@]}" CFFIXED_USER_HOME=$home HOME=$home REFERENCE_LOG=$run/reference.log \
    "$@" "$work/canvas.png" > "$run/app.log" 2>&1 < /dev/null &
  app=$!
  sleep "$settle"
  status=0
  "$capture" --window-pid "$app" --out "$run" --plan "$work/plan.csv" ${CAPTURE_DENSE:+--dense "$CAPTURE_DENSE"} ${post_mode:+--post-mode "$post_mode"} ${post_flags:+--post-flags "$post_flags"} $activate_flag > "$run/capture.log" 2>&1 || status=$?
  kill -TERM "$app" 2> /dev/null || true
  sleep 2
  kill -KILL "$app" 2> /dev/null || true
  wait "$app" 2> /dev/null || true
  [ "$status" -eq 0 ] || { echo "run $n: capture failed: $(cat "$run/capture.log")" >&2; exit 1; }
  if grep -qF "Icon SVG support missing" "$run/app.log"; then
    echo "run $n: Icon SVG support missing; the application cannot render SVG icons" >&2
    exit 1
  fi
  echo "run $n: $run"
done
