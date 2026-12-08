#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Builds PenReference.app from reference/ with automatic signing, the same way
# the measurement signs its probe, and installs it on the connected iPad.
#
# Usage: build-reference-app.sh [DEVICE_ID]
#   IPAD_DEVELOPMENT_TEAM  team that signs the application (required)
#   IPAD_DEVICE            CoreDevice identifier (default: the first available)
# The Xcode project is generated into build/perf/ipad-pen/reference, so the
# sources here stay the only copy.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
team=${IPAD_DEVELOPMENT_TEAM:?set IPAD_DEVELOPMENT_TEAM to the team that signs the reference}
work="$root/build/perf/ipad-pen"
project="$work/reference"
derived="$work/reference-derived"
dctl() {
  local attempt
  for attempt in 1 2 3; do
    if xcrun devicectl "$@"; then return 0; fi
    [ "$attempt" = 3 ] || sleep 3
  done
  return 1
}
device=${1:-${IPAD_DEVICE:-$(dctl list devices | awk '/available|connected/ && !/unavailable/ { for (i = 1; i <= NF; i++) if (length($i) == 36 && $i ~ /^[[:xdigit:]-]+$/) { print $i; exit } }')}}
[ -n "$device" ] || { echo "no available iPad" >&2; exit 1; }
udid=$(dctl device info details --device "$device" 2>/dev/null | awk '/udid:/ { print $NF; exit }')
[ -n "$udid" ] || { echo "no udid for $device" >&2; exit 1; }

rm -rf "$project"
mkdir -p "$project"
cp -R "$here/reference/App" "$project/"
python3 -I "$here/reference/genproj.py" "$project" "$team"
xcodebuild build -project "$project/PenReference.xcodeproj" -scheme PenReference \
  -configuration Release -destination "id=$udid" -derivedDataPath "$derived" \
  -allowProvisioningUpdates -quiet > "$work/reference-build.log" 2>&1 ||
  { cat "$work/reference-build.log" >&2; exit 1; }
app="$derived/Build/Products/Release-iphoneos/PenReference.app"
dctl device install app --device "$device" "$app"
echo "installed $app"
