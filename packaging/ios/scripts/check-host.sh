#!/usr/bin/env bash
# Checks the settings of the host that the Nix builds for iPadOS depend on.
# Their own errors name neither the installed Xcode nor the Nix setting.
set -euo pipefail

# shellcheck disable=SC1091
source "$(dirname "${BASH_SOURCE[0]}")/../versions.env"

failures=0
fail() {
    echo "error: $1" >&2
    failures=$((failures + 1))
}

sdk_version="$(/usr/bin/xcrun --sdk iphoneos --show-sdk-version)"
[[ "$sdk_version" == "$KRITA_IOS_SDK_VERSION" ]] \
    || fail "the iPhoneOS SDK is $sdk_version; versions.env names $KRITA_IOS_SDK_VERSION"

nix_version="$(nix --version | awk '{ print $3 }')"
printf '%s\n' "$KRITA_IOS_NIX_MIN_VERSION" "$nix_version" | sort -C -V \
    || fail "Nix is $nix_version; the minimum is $KRITA_IOS_NIX_MIN_VERSION"

nix_config="$(nix config show)"
nix_setting() {
    awk -F ' = ' -v name="$1" '$1 == name { print $2; exit }' <<<"$nix_config"
}
[[ "$(nix_setting sandbox)" == "true" ]] || fail "the Nix setting sandbox is not true"
[[ "$(nix_setting sandbox-fallback)" == "false" ]] \
    || fail "the Nix setting sandbox-fallback is not false"
[[ " $(nix_setting allowed-impure-host-deps) " == *" /Applications/Xcode.app "* ]] \
    || fail "the Nix setting allowed-impure-host-deps lacks /Applications/Xcode.app"
[[ "$(nix_setting sandbox-paths)" != *"/Applications/Xcode.app"* ]] \
    || fail "the Nix setting sandbox-paths exposes Xcode to every build"

exit $((failures > 0))
