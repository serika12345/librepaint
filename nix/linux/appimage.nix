{
  appImageAppRun,
  appImageExtraFiles,
  appImageRuntime,
  auditLinuxAppImage,
  librepaint,
  pkgs,
}:

let
  inherit (librepaint) librepaintUnwrapped;
  qt = pkgs.qt6;
  # Editing the check or its exclusions rebuilds the image and not Krita.
  packageContentsCheck = pkgs.lib.fileset.toSource {
    root = ../..;
    fileset = import ../package-contents-check.nix { inherit (pkgs) lib; } "linux";
  };
  name = "LibrePaint-${librepaint.version}-x86_64.AppImage";
  # AppImageUpdate reads this from the image, finds the newest GitHub release
  # and downloads only the changed blocks through its .zsync file.
  updateInformation = "gh-releases-zsync|serika12345|librepaint|latest|LibrePaint-*-x86_64.AppImage.zsync";
  # The welcome page starts this tool to check for and download a new image.
  entrypoint = pkgs.writeShellScript "librepaint-appimage-entrypoint" ''
    export LIBREPAINT_APPIMAGE_UPDATER=${pkgs.appimageupdate}/bin/appimageupdatetool
    exec ${librepaint}/bin/LibrePaint "$@"
  '';
  runtimeClosure = pkgs.closureInfo {
    rootPaths = [
      librepaint
      entrypoint
    ];
  };
  # Development outputs and tools are left out of the image to reduce its
  # size.
  exclusions = pkgs.writeText "librepaint-appimage-exclusions" (
    pkgs.lib.concatStringsSep "\n" [
      "nix/store/*/include"
      "nix/store/*/include/*"
      "nix/store/*/lib/cmake"
      "nix/store/*/lib/cmake/*"
      "nix/store/*/lib/kexec-tools"
      "nix/store/*/lib/kexec-tools/*"
      "nix/store/*/lib/*.pri"
      "nix/store/*/lib/*.prl"
      "nix/store/*/lib/pkgconfig"
      "nix/store/*/lib/pkgconfig/*"
      "nix/store/*/mkspecs"
      "nix/store/*/mkspecs/*"
      "nix/store/*/share/aclocal"
      "nix/store/*/share/aclocal/*"
      "nix/store/*/share/cmake"
      "nix/store/*/share/cmake/*"
      "nix/store/*/share/doc"
      "nix/store/*/share/doc/*"
      "nix/store/*/share/gdb"
      "nix/store/*/share/gdb/*"
      "nix/store/*/share/gir-*"
      "nix/store/*/share/gir-*/*"
      "nix/store/*/share/info"
      "nix/store/*/share/info/*"
      "nix/store/*/share/man"
      "nix/store/*/share/man/*"
      "nix/store/*/share/pkgconfig"
      "nix/store/*/share/pkgconfig/*"
      "nix/store/*/share/systemtap"
      "nix/store/*/share/systemtap/*"
      "nix/store/*/share/vala"
      "nix/store/*/share/vala/*"
      "nix/store/*/nix-support"
      "nix/store/*/nix-support/*"
      "nix/store/*-dev"
      "nix/store/*-static"
      "nix/store/*-pkg-config-*"
      "nix/store/*-xorgproto-*"
      "nix/store/*-expand-response-params"
      "nix/store/*-find-xml-catalogs-hook"
      "nix/store/*-strip.sh"
      "nix/store/*-libdrm-*-bin"
      "nix/store/*-freeglut-*"
      "nix/store/*-glew-*"
      "nix/store/*-glu-*"
      "nix/store/*-libxxf86vm-*"
      "${pkgs.lib.removePrefix "/" (toString pkgs.dbus)}"
      "nix/store/*/lib/*.a"
      "nix/store/*/lib/*.la"
      "nix/store/*/lib/*/include"
      "nix/store/*/share/*/cmake"
      "nix/store/*/share/*/gdb"
      "*.a"
      "*.cmake"
      "*.gir"
      "*.la"
      "*.pc"
      "*.pri"
      "*.prl"
      "*.vapi"
      "assistant"
      "designer"
      "lconvert"
      "linguist"
      "lrelease"
      "lupdate"
      "ocio*"
      "protoc*"
      "qmlcachegen"
      "qmldom"
      "qmllint"
      "qmlplugindump"
      "qmlprofiler"
      "qmlscene"
      "qmltestrunner"
      "qtdiag"
    ]
  );
  image =
    pkgs.runCommand name
      {
        nativeBuildInputs = [
          pkgs.binutils
          pkgs.patchelf
          pkgs.python3
          pkgs.rsync
          pkgs.squashfsTools
        ];
        passthru = { inherit zsync; };
      }
      ''
        mkdir root
        rsync -a -r --chmod=Du+w --files-from=${runtimeClosure}/store-paths \
          --exclude-from=${exclusions} / root/
        ln -s ${entrypoint} root/entrypoint
        rsync -a --chmod=Du+w ${appImageAppRun}/ root/
        ${appImageExtraFiles} ${librepaint}/bin/LibrePaint
        cp -a extras/. root/

        # Issue #80: the install RPATH of OpenColorIO, and of the AppImage
        # updater and its zsync library, prefixes an absolute libdir with
        # $ORIGIN/..; rewrite the malformed entries to the absolute store
        # path. Remove this when upstream supports an absolute install libdir
        # in its default RPATH calculation.
        find root/nix/store -type f \
          \( -path '*-opencolorio-*' -o -path '*-appimageupdate-*' -o -path '*-zsync2-*' \) \
          -print0 | while IFS= read -r -d "" file; do
          rpath="$(patchelf --print-rpath "$file" 2>/dev/null)" || continue
          fixed="$(printf '%s' "$rpath" | sed 's|\$ORIGIN/\.\.//|/|g')"
          if test "$fixed" != "$rpath"; then
            chmod u+w "$file"
            patchelf --set-rpath "$fixed" "$file"
            chmod u-w "$file"
          fi
        done

        python3 ${auditLinuxAppImage} root
        python3 ${packageContentsCheck}/scripts/platform/check-package-contents.py package \
          --platform linux \
          --package root \
          --exclusions ${packageContentsCheck}/packaging/linux/package-exclusions.json \
          ${
            pkgs.lib.concatMapStringsSep " " (prefix: "--install-prefix ${prefix}") [
              librepaintUnwrapped
              librepaint.librepaintGmic
              (pkgs.lib.getBin librepaint.ffmpeg)
              librepaint.mlt
              pkgs.appimageupdate
              pkgs.kdePackages.breeze-icons
              pkgs.fontconfig.out
            ]
          } \
          ${
            pkgs.lib.concatMapStringsSep " " (module: "--qt-plugins ${module}/lib/qt-6/plugins") [
              qt.qtbase
              qt.qtdeclarative
              qt.qtimageformats
              qt.qtsvg
              qt.qtwayland
            ]
          } \
          --qmlimportscanner ${qt.qtdeclarative}/libexec/qmlimportscanner \
          --qml-import-path ${librepaintUnwrapped}/lib/qt-6/qml \
          --qml-import-path ${qt.qtdeclarative}/lib/qt-6/qml \
          --qml-import-path ${qt.qt5compat}/lib/qt-6/qml

        mksquashfs root "$out" -noappend -all-root -comp zstd -Xcompression-level 19 \
          -processors "$NIX_BUILD_CORES" -offset $(stat -L -c%s ${appImageRuntime})
        dd if=${appImageRuntime} of="$out" conv=notrunc status=none

        # The runtime reserves the .upd_info section for the update source;
        # a longer string overwrites the sections behind it.
        read -r length offset < <(objdump -h "$out" | awk '$2 == ".upd_info" { print $3, $6 }')
        test "${toString (builtins.stringLength updateInformation)}" -le "$((16#$length))"
        printf '%s' '${updateInformation}' \
          | dd of="$out" bs=1 seek="$((16#$offset))" conv=notrunc status=none
        chmod 755 "$out"
      '';
  # The release publishes this file next to the image. Signing changes the
  # image, so scripts/platform/sign-appimage regenerates it for a signed image.
  zsync = pkgs.runCommand "${name}.zsync" { nativeBuildInputs = [ pkgs.zsync ]; } ''
    cp ${image} ${name}
    zsyncmake -u ${name} -o "$out" ${name}
  '';
in
image
