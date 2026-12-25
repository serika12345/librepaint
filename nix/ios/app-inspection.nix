{
  findutils,
  gnugrep,
  krita-ios-app,
  lib,
  python3,
  stdenvNoCC,
  toolchain,
}:

# Inspects the installed iPadOS application. The inspections run in a
# derivation of their own, so an edit to an inspection or to its manifest
# runs them again without recompiling the application. nix/ios/ipa.nix
# depends on this derivation, so the IPA build runs every inspection.
let
  inherit (krita-ios-app) appBundleName executableName version;

  # The audit reads manifests/static-dependency-resources.json relative to its
  # own path.  Other files below packaging/ios stay out of this derivation.
  staticResourceAudit = lib.fileset.toSource {
    root = ../../packaging/ios;
    fileset = lib.fileset.unions [
      ../../packaging/ios/scripts/audit-static-dependency-resources.py
      ../../packaging/ios/manifests/static-dependency-resources.json
    ];
  };

  # Paths relative to the application bundle.
  requiredPaths = [
    "1024-apps-librepaint.png"
    "Info.plist"
    "LaunchScreen.storyboard"
    executableName
    "share/color/icc/krita"
    "share/etc/fonts/fonts.conf"
    "share/krita/actions/SvgTextTool.action"
    "share/locale/ja/LC_MESSAGES/krita.mo"
    "share/krita/actions/iostouchui.action"
    "share/krita/actions/krita.action"
    "share/krita/actions/kritamenu.action"
    "share/krita/bundles/Krita_4_Default_Resources.bundle"
    "share/doc/librepaint/non-code-licenses/CC-BY-3.0.txt"
    "share/doc/librepaint/non-code-licenses/CC-BY-SA-3.0.txt"
    "share/doc/librepaint/non-code-licenses/CC-BY-SA-4.0.txt"
    "share/doc/librepaint/non-code-licenses/CC0-1.0.txt"
    "share/doc/librepaint/non-code-licenses/GPL-2.0-or-later.txt"
    "share/doc/librepaint/non-code-licenses/GPL-3.0-only.txt"
    "share/doc/librepaint/non-code-licenses/GPL-3.0-or-later.txt"
    "share/doc/librepaint/non-code-licenses/LGPL-2.0-or-later.txt"
    "share/doc/librepaint/non-code-licenses/LGPL-3.0-only.txt"
    "share/doc/librepaint/non-code-licenses/LGPL-3.0-or-later.txt"
    "share/doc/librepaint/non-code-licenses/LicenseRef-ICC-License.txt"
    "share/doc/librepaint/non-code-licenses/default-resource-bundle-licenses.json"
    "share/doc/librepaint/non-code-licenses/non-code-licenses.md"
    "share/doc/librepaint/non-code-licenses/qtbase-icc-attribution.json"
    "share/doc/librepaint/non-code-licenses/retained-functional-assets.md"
    "share/doc/librepaint/non-code-licenses/static-dependency-resources.json"
    "share/doc/librepaint/non-code-licenses/ios-image-licenses.json"
    "share/doc/librepaint/non-code-licenses/bundles/README"
    "share/doc/librepaint/non-code-licenses/profiles/elles-icc-profiles/plain-text-README-for-elles-well-behaved-icc-profiles.txt"
    "share/doc/librepaint/non-code-licenses/profiles/ycbcr-icc-profiles/LICENSE-PROFILES.txt"
  ];
in
stdenvNoCC.mkDerivation {
  pname = "krita-ios-app-inspection";
  inherit version;

  dontUnpack = true;
  strictDeps = true;
  nativeBuildInputs = [
    findutils
    gnugrep
    python3
  ];

  DEVELOPER_DIR = toolchain.developerDir;
  SDKROOT = toolchain.sdkRoot;
  # The inspections read the application with the tools of the pinned Xcode,
  # the only non-store input. The daemon validates this declaration against
  # its allowlist and exposes Xcode only to this sandbox.
  __impureHostDeps = toolchain.impureHostDeps;

  buildPhase = ''
        runHook preBuild

        ${toolchain.identityCheck}

        app="${krita-ios-app}/${appBundleName}"
        binary="$app/${executableName}"

        for relative_path in ${lib.escapeShellArgs requiredPaths}; do
          if ! test -e "$app/$relative_path"; then
            echo "error: required output is missing: $relative_path" >&2
            exit 1
          fi
        done

        ${python3}/bin/python3 \
          "${staticResourceAudit}/scripts/audit-static-dependency-resources.py" \
          --binary "$binary" \
          --nm "${toolchain.nm}"

        architectures="$(${toolchain.lipo} -archs "$binary")"
        if test "$architectures" != "${toolchain.architecture}"; then
          echo "error: Krita contains '$architectures'; expected ${toolchain.architecture}" >&2
          exit 1
        fi
        build_metadata="$(${toolchain.vtool} -show-build "$binary")"
        grep -Eq 'platform[[:space:]]+IOS([[:space:]]|$)' <<<"$build_metadata"
        grep -Eq 'minos[[:space:]]+${toolchain.deploymentTarget}([[:space:]]|$)' <<<"$build_metadata"
        grep -Eq 'sdk[[:space:]]+${toolchain.sdkVersion}([[:space:]]|$)' <<<"$build_metadata"

        binary_symbols="$(${toolchain.nm} "$binary")"
        for qt_svg_plugin in QSvgIconPlugin QSvgPlugin; do
          if ! grep -Fq "qt_static_plugin_$qt_svg_plugin" <<<"$binary_symbols"; then
            echo "error: Krita omits the static Qt SVG plugin $qt_svg_plugin" >&2
            exit 1
          fi
        done
        # The text tool resolves these QML modules from plugins that the import
        # scan links into the executable.
        for qml_plugin in QtQuick2Plugin QtQuickControls2Plugin QtQuickControls2FusionStylePlugin \
          QtQuickLayoutsPlugin QmlShapesPlugin QtQuick_WindowPlugin \
          org_krita_componentsPlugin; do
          if ! grep -Fq "qt_static_plugin_$qml_plugin" <<<"$binary_symbols"; then
            echo "error: LibrePaint omits the static QML plugin $qml_plugin" >&2
            exit 1
          fi
        done
        for numeric_symbol in _gsl_multimin_fminimizer_alloc _fftw_execute \
          _mlt_factory_init _mlt_register_core _mlt_register_avformat \
          _mlt_register_plus _mlt_register_sdl2 _avformat_open_input _SDL_OpenAudioDevice; do
          if ! grep -Eq "[[:space:]][Tt][[:space:]]+$numeric_symbol$" <<<"$binary_symbols"; then
            echo "error: LibrePaint does not link $numeric_symbol from its static dependency archives" >&2
            exit 1
          fi
        done
        for static_plugin in kritabuginfo kritastoryboarddocker kritatextproperties krita_tool_svgtext; do
          if ! grep -Fq "qt_static_plugin_''${static_plugin}_factory" <<<"$binary_symbols"; then
            echo "error: LibrePaint omits the static plugin $static_plugin" >&2
            exit 1
          fi
        done
        if ! grep -Fq "qt_static_plugin_kritaiostouchui_factory" <<<"$binary_symbols"; then
          echo "error: Krita omits the static iPadOS touch UI plugin" >&2
          exit 1
        fi

        ${python3}/bin/python3 - "$app/Info.plist" <<'PY'
    import plistlib
    import sys

    with open(sys.argv[1], "rb") as handle:
        info = plistlib.load(handle)

    expected = {
        "CFBundleExecutable": "${executableName}",
        "CFBundleIdentifier": "local.librepaint.ipad",
        "CFBundleDisplayName": "LibrePaint",
        "CFBundleShortVersionString": "${version}",
        "CFBundleVersion": "${version}",
        "LSRequiresIPhoneOS": True,
        "LSSupportsOpeningDocumentsInPlace": True,
        "MinimumOSVersion": "${toolchain.deploymentTarget}",
        "UIDeviceFamily": [1, 2],
        "UIFileSharingEnabled": True,
        "UISupportedInterfaceOrientations~iphone": [
            "UIInterfaceOrientationPortrait",
            "UIInterfaceOrientationPortraitUpsideDown",
            "UIInterfaceOrientationLandscapeLeft",
            "UIInterfaceOrientationLandscapeRight",
        ],
    }
    for key, value in expected.items():
        if info.get(key) != value:
            raise SystemExit(f"{key} is {info.get(key)!r}; expected {value!r}")
    PY

        if test -e "$app/_CodeSignature" || test -e "$app/embedded.mobileprovision"; then
          echo "error: immutable Krita app output must remain unsigned" >&2
          exit 1
        fi
        if find "$app" -type l -print -quit | grep -q .; then
          echo "error: Krita app contains a symlink" >&2
          exit 1
        fi
        if test -e "$app/share/applications" || test -L "$app/share/applications"; then
          echo "error: desktop application metadata was packaged for iPadOS" >&2
          exit 1
        fi

        test -s "$app/share/mlt-7/profiles/dv_pal"
        test -s "$app/share/mlt-7/core/loader.ini"
        test -s "$app/share/krita/bundles/RGBA_brushes.bundle"
        test -s "$app/share/krita/patterns/01_canvas.png"
        test -s "$app/share/krita/templates/comics/.directory"
        for notice in \
          Apache-2.0.txt \
          CC-PDDC.txt \
          LicenseRef-HP-sRGB.txt \
          installed-asset-licenses.json \
          installed-drawing-assets.md \
          patterns/dith_license.txt; do
          test -s "$app/share/doc/librepaint/non-code-licenses/$notice"
        done

        runHook postBuild
  '';

  installPhase = ''
    runHook preInstall

    mkdir -p "$out"
    printf '%s\n' "${krita-ios-app}" > "$out/inspected-application"

    runHook postInstall
  '';

  meta = {
    description = "Inspections of the unsigned LibrePaint application bundle for arm64 iOS and iPadOS";
    license = lib.licenses.gpl3Plus;
    platforms = [ "aarch64-darwin" ];
  };
}
