#!/usr/bin/env bash
# Checks an installed LibrePaint.app for the files that it opens by a fixed name
# and for the notices of its non-code assets. nix/ios/ipa.nix and
# deploy-altstore.sh run it, so both producers share these lists.
set -euo pipefail

app_path="$1"
license_dir=share/doc/librepaint/non-code-licenses
default_bundle=share/krita/bundles/Krita_4_Default_Resources.bundle

# The build succeeds without any of these files, and the feature named beside
# each one is then absent from the application.
required=(
    1024-apps-librepaint.png                                # home screen icon
    LaunchScreen.storyboard                                 # launch screen
    PlugIns/LibrePaintThumbnail.appex/Info.plist            # .kra thumbnails in Files
    PlugIns/LibrePaintThumbnail.appex/LibrePaintThumbnail
    share/etc/fonts/fonts.conf                              # font enumeration
    share/krita/actions/krita.action                        # menu and shortcut actions
    share/krita/actions/kritamenu.action
    share/krita/actions/iostouchui.action                   # touch UI actions
    share/krita/actions/SvgTextTool.action                  # text tool actions
    "$default_bundle"                                       # default brush presets
    share/locale/ja/LC_MESSAGES/krita.mo                    # Japanese interface
    share/mlt-7/core/loader.ini                             # audio playback of animations
)

# License texts and attributions that the bundled non-code assets require.
notices=(
    Apache-2.0.txt
    CC-PDDC.txt
    CC-BY-3.0.txt
    CC-BY-SA-3.0.txt
    CC-BY-SA-4.0.txt
    CC0-1.0.txt
    GPL-2.0-or-later.txt
    GPL-3.0-only.txt
    GPL-3.0-or-later.txt
    LGPL-2.0-or-later.txt
    LGPL-3.0-only.txt
    LGPL-3.0-or-later.txt
    LicenseRef-HP-sRGB.txt
    LicenseRef-ICC-License.txt
    default-resource-bundle-licenses.json
    installed-asset-licenses.json
    installed-drawing-assets.md
    librepaint-brand-assets.md
    non-code-licenses.md
    qtbase-icc-attribution.json
    retained-functional-assets.md
    static-dependency-resources.json
    ios-image-licenses.json
    bundles/README
    patterns/dith_license.txt
    profiles/elles-icc-profiles/plain-text-README-for-elles-well-behaved-icc-profiles.txt
    profiles/ycbcr-icc-profiles/LICENSE-PROFILES.txt
)

for path in "${required[@]}" "${notices[@]/#/$license_dir/}"; do
    if [[ ! -s "$app_path/$path" ]]; then
        echo "error: the application lacks $path" >&2
        exit 1
    fi
done

# The build generates the default bundle; one without presets leaves the brush
# list of a new installation empty.
if ! unzip -Z1 "$app_path/$default_bundle" | grep '^paintoppresets/' >/dev/null; then
    echo "error: $default_bundle contains no brush presets" >&2
    exit 1
fi
