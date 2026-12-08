#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Runs the pen display reference measurement: LibrePaint and the four
# reference modes of the probe application, one after another in every round,
# with one warm-up round followed by the measured rounds. Each application
# gets its own stroke plan, as run-ipad.sh builds it from a snapshot of the
# running application. The probe hosts the reference modes so the device keeps
# three applications under the free development profile.
#
# Usage: run-reference.sh NAME OUT_DIR [MEASURED_ROUNDS]
#   IPAD_DEVELOPMENT_TEAM  team that signs the probe (required)
# The rounds alternate the applications so a drift of the device during the
# session affects every application about equally.
set -euo pipefail
[ "$#" -eq 2 ] || [ "$#" -eq 3 ] || { echo "usage: $0 NAME OUT_DIR [MEASURED_ROUNDS]" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
name=$1 out=$2 rounds=${3:-10}
sequence="$root/build/perf/ipad-pen/reference-sequence.tsv"
mkdir -p "$(dirname "$sequence")" "$out"
printf '%s\t%s\t%s\t%s\n' \
  librepaint local.librepaint.ipad.xcodedev '--nosplash --new-image RGBA,U8,2048,1536' 15 \
  metal-immediate local.librepaint.pencilprobe '-reference metal-immediate' 4 \
  metal-displaylink local.librepaint.pencilprobe '-reference metal-displaylink' 4 \
  metal-predicted local.librepaint.pencilprobe '-reference metal-predicted' 4 \
  pencilkit local.librepaint.pencilprobe '-reference pencilkit' 4 > "$sequence"
IPAD_APP_SEQUENCE="$sequence" "$here/run-ipad.sh" "$name" "$((rounds + 1))" "$out"
