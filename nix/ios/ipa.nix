{
  cctools,
  desktopKImageFormats,
  desktopKrita,
  kimageformats-ios,
  krita-ios-app,
  lib,
  python3,
  qt6Packages,
  qtbase-ios,
  qtdeclarative-ios,
  qtimageformats-ios,
  qtsvg-ios,
  rcodesign,
  stdenvNoCC,
  unzip,
  zip,
}:

let
  inherit (krita-ios-app) appBundleName executableName;
  appArchiveRoot = "Payload/${appBundleName}";

  # Editing the check or its exclusions rebuilds the IPA and not Krita.
  packageContentsCheck = lib.fileset.toSource {
    root = ../..;
    fileset = import ../package-contents-check.nix { inherit lib; } "ipados";
  };
in
stdenvNoCC.mkDerivation {
  pname = "krita-ios-unsigned-ipa";
  inherit (krita-ios-app) version;

  dontUnpack = true;
  strictDeps = true;
  nativeBuildInputs = [
    cctools
    python3
    rcodesign
    unzip
    zip
  ];

  installPhase = ''
    runHook preInstall

    stage="$NIX_BUILD_TOP/ipa-stage"
    mkdir -p "$stage/Payload" "$out"
    cp -R ${krita-ios-app}/${appBundleName} "$stage/${appArchiveRoot}"

    # The store modes 0555 and 0444 must not reach the IPA.
    # packaging/ios/scripts/deploy-altstore.sh stages its bundle the same way.
    python3 ${./ipa-permissions.py} normalize-app "$stage/${appArchiveRoot}"
    # Ad-hoc sign the main executable with the entitlements that TrollStore
    # keeps; other installers replace the signature.
    bundle_id="$(python3 ${./ipa-entitlements.py} write \
      "$stage/${appArchiveRoot}" "$NIX_BUILD_TOP/entitlements.plist")"
    rcodesign sign \
      --entitlements-xml-file "$NIX_BUILD_TOP/entitlements.plist" \
      --binary-identifier "$bundle_id" \
      "$stage/${appArchiveRoot}/${executableName}"
    find "$stage" -exec touch -h -t 198001010000 {} +

    entry_list="$NIX_BUILD_TOP/ipa-entries"
    (
      cd "$stage"
      {
        find Payload -type d -exec printf '%s/\n' {} \;
        find Payload -type f -print
      } | LC_ALL=C sort > "$entry_list"
      ZIPOPT= ZIP= zip -nw -X -9 -q \
        "$out/LibrePaint-iOS-unsigned.ipa" -@ < "$entry_list"
    )

    runHook postInstall
  '';

  doInstallCheck = true;
  installCheckPhase = ''
    runHook preInstallCheck

    app="$NIX_BUILD_TOP/ipa-stage/${appArchiveRoot}"
    ipa="$out/LibrePaint-iOS-unsigned.ipa"

    bash ${../../packaging/ios/scripts/inspect-runtime-data.sh} "$app"

    nm -U "$app/${executableName}" > "$NIX_BUILD_TOP/symbols"
    # A static plugin that the executable does not register links without
    # an error, and its feature is then absent from the application.
    python3 ${packageContentsCheck}/scripts/platform/check-package-contents.py package \
      --platform ipados \
      --package "$app" \
      --executable ${executableName} \
      --exclusions ${packageContentsCheck}/packaging/ios/package-exclusions.json \
      --install-prefix ${desktopKrita} \
      ${
        lib.concatMapStringsSep " " (module: "--qt-plugins ${module}/plugins") [
          qtbase-ios
          qtdeclarative-ios
          qtimageformats-ios
          qtsvg-ios
        ]
      } \
      --qt-plugins ${kimageformats-ios}/lib/plugins \
      --qmlimportscanner ${qt6Packages.qtdeclarative}/libexec/qmlimportscanner \
      --qml-import-path ${desktopKrita}/lib/qt-6/qml \
      --qml-import-path ${qtdeclarative-ios}/qml
    python3 ${packageContentsCheck}/scripts/platform/check-package-contents.py qt-plugins \
      --platform ipados \
      --exclusions ${packageContentsCheck}/packaging/ios/package-exclusions.json \
      ${
        lib.concatMapStringsSep " " (module: "--qt-plugins ${module}/plugins") [
          qtbase-ios
          qtdeclarative-ios
          qtimageformats-ios
          qtsvg-ios
        ]
      } \
      --qt-plugins ${kimageformats-ios}/lib/plugins \
      ${lib.concatMapStringsSep " " (module: "--desktop-qt-plugins ${module}/lib/qt-6/plugins") [
        qt6Packages.qtbase
        qt6Packages.qtdeclarative
        qt6Packages.qtimageformats
        qt6Packages.qtsvg
        desktopKImageFormats
      ]}
    # A dependency built as a dynamic library links as well, and the
    # application then fails to start on the device.
    if otool -L "$app/${executableName}" | tail -n +2 | grep -Ev '^[[:space:]]+(/usr/lib|/System)/'; then
      echo "error: ${executableName} loads the libraries above from outside iPadOS" >&2
      exit 1
    fi
    # The Unicode data of KCharSelect has no license record, and the patch of
    # nix/ios/dependencies.nix leaves it out of KWidgetsAddons.
    if grep -q 'Resources_kcharselect_datav$' "$NIX_BUILD_TOP/symbols"; then
      echo "error: ${executableName} carries the KCharSelect data" >&2
      exit 1
    fi

    python3 ${./ipa-permissions.py} check-ipa "$app" "$ipa"
    # An application-identifier that does not match the bundle ID leaves the
    # Files picker of a TrollStore installation without a file to hand over.
    python3 ${./ipa-entitlements.py} check-ipa "$ipa"
    python3 ${../../packaging/ios/scripts/check-ipa-assets.py} \
      "$ipa" --source ${krita-ios-app.src}

    runHook postInstallCheck
  '';

  meta = {
    description = "Deterministic unsigned LibrePaint IPA for arm64 iOS and iPadOS";
    license = lib.licenses.gpl3Plus;
    platforms = [ "aarch64-darwin" ];
  };
}
