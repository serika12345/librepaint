#!/usr/bin/env bash
# Build the contract test of the iPadOS video encoder and run it. The test
# encodes MP4 files and reads them back through AVAssetReader.
set -euo pipefail

usage() {
    echo "usage: $0 [macos | simulator [device]]" >&2
    exit 2
}

if (( $# > 2 )); then
    usage
fi

platform="${1:-simulator}"
device="${2:-booted}"
scripts_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
repo_root="$(cd "$scripts_dir/../../.." && pwd -P)"
impex_dir="$repo_root/libs/impex"
build_dir="$repo_root/build-ios/video-writer-test-$platform"
mkdir -p "$build_dir"

case "$platform" in
macos) target=(--sdk macosx clang++) ;;
simulator) target=(--sdk iphonesimulator clang++ -target arm64-apple-ios17.0-simulator) ;;
*) usage ;;
esac

# A Nix shell points these variables at its own SDK.
unset SDKROOT DEVELOPER_DIR

xcrun "${target[@]}" -std=c++20 -fobjc-arc -Wall -Wextra -O1 \
    -I"$impex_dir/animation" \
    "$impex_dir/tests/KisAppleVideoWriterContractTest.mm" \
    "$impex_dir/animation/KisAppleVideoWriter.mm" \
    -framework Foundation -framework AVFoundation -framework CoreMedia \
    -framework CoreVideo -framework CoreAudio -framework AudioToolbox \
    -o "$build_dir/video-writer-test"

if [[ "$platform" == macos ]]; then
    "$build_dir/video-writer-test"
else
    xcrun simctl spawn "$device" "$build_dir/video-writer-test"
fi
