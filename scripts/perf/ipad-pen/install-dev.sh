#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Signs a LibrePaint IPA with an Xcode development provisioning profile and
# installs it on a connected iPad with devicectl, for measurements on a device
# that has no AltStore. The profile is the newest unexpired one in Xcode's
# profile directory whose application identifier ends with the bundle
# identifier (IPAD_DEV_BUNDLE_ID, default local.librepaint.ipad.xcodedev); the
# IPA's bundle identifier is replaced by it, so an installed copy under that
# identifier keeps its data. Xcode creates such a profile when an app with
# that identifier is built for the device with automatic signing.
#
# Each application extension needs a profile of its own, whose identifier is
# the bundle identifier followed by the last component of the extension's
# identifier (local.librepaint.ipad.xcodedev.thumbnail). An extension without
# a profile is left out, because iPadOS refuses the whole application
# otherwise; the script names it.
#
# Usage: install-dev.sh IPA DEVICE_ID
#   IPA comes from KRITA_IOS_IPA_ONLY=1 build-incremental ios deploy.
set -euo pipefail
[ "$#" -eq 2 ] || { echo "usage: $0 IPA DEVICE_ID" >&2; exit 2; }
ipa=$(cd "$(dirname "$1")" && pwd)/$(basename "$1") device=$2
bundle_id=${IPAD_DEV_BUNDLE_ID:-local.librepaint.ipad.xcodedev}
profiles="$HOME/Library/Developer/Xcode/UserData/Provisioning Profiles"
work=$(mktemp -d "${TMPDIR:-/tmp}/librepaint-dev-install.XXXXXX")
trap 'rm -rf "$work"' EXIT

# Sets profile and newest to the newest unexpired profile of an identifier.
find_profile() {
    local candidate app_id expires
    profile=""
    newest=""
    for candidate in "$profiles"/*.mobileprovision; do
        [ -f "$candidate" ] || continue
        security cms -D -i "$candidate" > "$work/profile.plist" 2> /dev/null || continue
        app_id=$(plutil -extract Entitlements.application-identifier raw -o - "$work/profile.plist" 2> /dev/null || true)
        expires=$(plutil -extract ExpirationDate raw -o - "$work/profile.plist" 2> /dev/null || true)
        [[ "$app_id" == *".$1" ]] || continue
        [[ "$expires" > "$(date -u +%Y-%m-%dT%H:%M:%SZ)" ]] || continue
        if [[ -z "$newest" || "$expires" > "$newest" ]]; then profile=$candidate newest=$expires; fi
    done
    [ -n "$profile" ]
}

# Prints the SHA-1 of a signing identity in the keychain whose certificate the
# decoded profile lists; a Mac with identities of several teams or people has
# to sign with one that the profile accepts. IPAD_DEV_SIGN_IDENTITY overrides
# the choice.
profile_identity() {
    local index=0 sha identities
    if [ -n "${IPAD_DEV_SIGN_IDENTITY:-}" ]; then echo "$IPAD_DEV_SIGN_IDENTITY"; return 0; fi
    identities=$(security find-identity -v -p codesigning)
    while plutil -extract "DeveloperCertificates.$index" raw -o - "$1" > "$work/certificate.b64" 2> /dev/null; do
        sha=$(base64 -D -i "$work/certificate.b64" | shasum -a 1 | awk '{ print toupper($1) }')
        if grep -q "$sha" <<< "$identities"; then echo "$sha"; return 0; fi
        index=$((index + 1))
    done
    return 1
}

find_profile "$bundle_id" || { echo "error: no unexpired provisioning profile for $bundle_id" >&2; exit 1; }
security cms -D -i "$profile" > "$work/profile.plist"
plutil -extract Entitlements xml1 -o "$work/entitlements.plist" "$work/profile.plist"
identity=$(profile_identity "$work/profile.plist") ||
    { echo "error: no signing identity in the keychain matches a certificate of $profile" >&2; exit 1; }
echo "profile expires $newest"

(cd "$work" && unzip -q "$ipa")
app="$work/Payload/LibrePaint.app"
chmod -R u+w "$app"
plutil -replace CFBundleIdentifier -string "$bundle_id" "$app/Info.plist"
cp "$profile" "$app/embedded.mobileprovision"
# Nested code first, then the application with the profile's entitlements.
find "$app" -depth \( -name '*.dylib' -o -name '*.framework' \) -print0 |
    while IFS= read -r -d '' nested; do codesign --force --sign "$identity" "$nested"; done
for extension in "$app"/PlugIns/*.appex; do
    [ -d "$extension" ] || continue
    extension_id=$(plutil -extract CFBundleIdentifier raw -o - "$extension/Info.plist")
    extension_id=$bundle_id.${extension_id##*.}
    if ! find_profile "$extension_id"; then
        echo "warning: installing without $(basename "$extension"): no unexpired provisioning profile for $extension_id" >&2
        rm -rf "$extension"
        continue
    fi
    security cms -D -i "$profile" > "$work/extension-profile.plist"
    plutil -extract Entitlements xml1 -o "$work/extension-entitlements.plist" "$work/extension-profile.plist"
    extension_identity=$(profile_identity "$work/extension-profile.plist") || extension_identity=$identity
    plutil -replace CFBundleIdentifier -string "$extension_id" "$extension/Info.plist"
    cp "$profile" "$extension/embedded.mobileprovision"
    codesign --force --sign "$extension_identity" --entitlements "$work/extension-entitlements.plist" "$extension"
    echo "signed $(basename "$extension"), profile expires $newest"
done
codesign --force --sign "$identity" --entitlements "$work/entitlements.plist" "$app"
xcrun devicectl device install app --device "$device" "$app"
