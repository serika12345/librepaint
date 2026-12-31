#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Drives an application on a USB-connected iPad from the Mac through the
# testDrive UI test of the probe project, for checks on the device such as
# opening and saving files.
#
# Usage:
#   drive.sh start        build the probe and start testDrive in the background
#   drive.sh send JSON    perform one command and print its result
#   drive.sh stop         end testDrive
# Commands (coordinates are screen points, as in the screenshots):
#   {"op":"launch","bundle":"local.librepaint.ipad.xcodedev"}  also "args":[...]
#   {"op":"activate","bundle":"..."}   {"op":"terminate"}
#   {"op":"tap","x":148,"y":269}       {"op":"press","x":..,"y":..,"seconds":1}
#   {"op":"drag","x":..,"y":..,"x2":..,"y2":..}
#   {"op":"type","text":"name\b"}      \b deletes one character
#   {"op":"shot"}                      prints the path of the screenshot
# Environment:
#   IPAD_DEVELOPMENT_TEAM  team that signs the probe (required by start)
#   IPAD_DEVICE            CoreDevice identifier (default: the first available)
# The iPad needs UI Automation enabled in its developer settings.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
work="$root/build/perf/ipad-drive"
probe="$work/probe"
runner_bundle=local.librepaint.pencilprobe.uitests.xctrunner
mkdir -p "$work"

device=${IPAD_DEVICE:-$(xcrun devicectl list devices | awk '/available|connected/ && !/unavailable/ { for (i = 1; i <= NF; i++) if (length($i) == 36 && $i ~ /^[[:xdigit:]-]+$/) { print $i; exit } }')}
[ -n "$device" ] || { echo "no available iPad" >&2; exit 1; }

# Copies $2 to $3 in the runner's container in the direction $1 (to or from).
copy() {
  xcrun devicectl device copy "$1" --device "$device" --domain-type appDataContainer \
    --domain-identifier "$runner_bundle" --source "$2" --destination "$3" > /dev/null 2>&1
}

case "${1:-}" in
start)
  team=${IPAD_DEVELOPMENT_TEAM:?set IPAD_DEVELOPMENT_TEAM to the team that signs the probe}
  udid=$(xcrun devicectl device info details --device "$device" 2>/dev/null | awk '/udid:/ { print $NF; exit }')
  rm -rf "$probe"
  mkdir -p "$probe"
  cp -R "$here/probe/App" "$here/probe/UITests" "$probe/"
  cp "$here/reference/PenReference.swift" "$probe/App/PenReference.swift"
  python3 -I "$here/probe/genproj.py" "$probe" "$team"
  (cd "$probe" && xcodebuild build-for-testing -scheme PencilProbe -destination "id=$udid" \
     -derivedDataPath "$work/derived" -allowProvisioningUpdates -quiet) > "$work/build.log" 2>&1 ||
    { cat "$work/build.log" >&2; exit 1; }
  echo 0 > "$work/seq"
  # The test outlives this script. Without its own standard streams it would
  # keep a pipe that reads this script's output open until the test ends.
  (cd "$probe" && nohup xcodebuild test-without-building -scheme PencilProbe -destination "id=$udid" \
     -derivedDataPath "$work/derived" -only-testing:PencilProbeUITests/PencilProbeTests/testDrive \
     < /dev/null > "$work/test.log" 2>&1 &) < /dev/null > /dev/null 2>&1
  for _ in $(seq 1 90); do
    grep -qF "testDrive]' started" "$work/test.log" && { echo "testDrive started; log: $work/test.log"; exit 0; }
    sleep 2
  done
  echo "testDrive did not start; see $work/test.log" >&2
  exit 1
  ;;
send | stop)
  json=${2:-}
  [ "$1" = stop ] && json='{"op":"quit"}'
  [ -n "$json" ] || { sed -n '8,22p' "$0" >&2; exit 2; }
  n=$(( $(head -n 1 "$work/seq") + 1 ))
  echo "$n" > "$work/seq"
  printf '%s' "$json" > "$work/cmd.json"
  copy to "$work/cmd.json" "tmp/drive/cmd-$n.json" || { echo "cannot reach the iPad" >&2; exit 1; }
  rm -f "$work/done"
  for _ in $(seq 1 120); do copy from "tmp/drive/done-$n" "$work/done" && break; sleep 1; done
  [ -f "$work/done" ] || { echo "no answer to command $n; see $work/test.log" >&2; exit 1; }
  result=$(head -n 1 "$work/done")
  echo "$result"
  case "$json" in
  *'"shot"'*)
    # The answer gives the longer screen side in points; scaling the image to
    # it makes its pixels the coordinates that tap and drag take.
    # The second number is the clockwise turn that shows the screen upright.
    read -r _ side degrees <<< "$result"
    copy from "tmp/drive/shot-$n.png" "$work/shot-$n.png"
    [ "${degrees:-0}" = 0 ] || sips -r "$degrees" "$work/shot-$n.png" > /dev/null
    sips -Z "$side" "$work/shot-$n.png" > /dev/null
    echo "$work/shot-$n.png"
    result=ok
    ;;
  esac
  [ "$result" = ok ]
  ;;
*)
  sed -n '8,22p' "$0" >&2
  exit 2
  ;;
esac
